#include "launcher/oasislink/link.h"

#include <chrono>

#include "oasis/standalone/json_write.h"
#include "tools/json_mini.h"

namespace melange::launcher::oasislink {
namespace jm = melange::jsonmini;

namespace {
std::string GetStr(const json::Value& o, const char* k) {
    const json::Value* v = o.Get(k);
    return v && v->IsString() ? v->string : std::string();
}
}  // namespace

std::string TrimUrl(std::string s) {
    while (s.size() >= 3 && static_cast<unsigned char>(s[0]) == 0xEF && static_cast<unsigned char>(s[1]) == 0xBB && static_cast<unsigned char>(s[2]) == 0xBF) s.erase(0, 3);
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ' || s.back() == '\t' || s.back() == '\0')) s.pop_back();
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) ++i;
    s.erase(0, i);
    // The file holds one URL; take the first line.
    if (const size_t nl = s.find_first_of("\r\n"); nl != std::string::npos) s.resize(nl);
    return s;
}

std::vector<Candidate> Candidates(const DiscoverIn& in, const std::function<std::string(const std::wstring&)>& readFile) {
    std::vector<Candidate> out;
    const bool explicitSrc = !in.url.empty() || !in.envUrl.empty() || !in.urlFile.empty();
    if (!in.url.empty()) out.push_back({"--url", TrimUrl(in.url), {}});
    if (!in.envUrl.empty()) out.push_back({"MELANGE_OASIS_URL", TrimUrl(in.envUrl), {}});
    if (!in.urlFile.empty()) out.push_back({"--url-file", TrimUrl(readFile(in.urlFile)), in.urlFile});
    if (explicitSrc) return out;
    const std::wstring& game = in.gameDir.empty() ? in.exeDir : in.gameDir;
    if (!game.empty()) {
        const std::wstring f = game + L"\\Melange\\oasis_url.txt";
        out.push_back({"game folder", TrimUrl(readFile(f)), f});
    }
    if (in.gameDir.empty() && !in.docsDir.empty()) {
        const std::wstring f = in.docsDir + L"\\Melange\\oasis_url.txt";
        out.push_back({"Documents", TrimUrl(readFile(f)), f});
    }
    return out;
}

bool Session::Open(const WsUrl& url, const std::string& build, const std::string& client, int timeoutMs, json::Value* welcome, std::string* err) {
    if (!ws_.Open(url, timeoutMs, err)) return false;
    ws_.SetReceiveTimeout(timeoutMs);
    const std::string hello = jm::Obj().Str("t", "hello").Int("proto", 1).Str("build", build).Str("client", client).End();
    std::string msg, e = "could not send";
    if (ws_.Send(hello)) {
        while (ws_.Receive(&msg, &e)) {
            json::Error je;
            if (json::Parse(msg, welcome, &je) && GetStr(*welcome, "t") == "welcome") {
                ws_.SetReceiveTimeout(0);
                connected_ = true;
                return true;
            }
        }
    }
    *err = "no welcome (" + e + ")";
    ws_.Close();
    return false;
}

void Session::Start(EventFn onEvent, ClosedFn onClosed) {
    onEvent_ = std::move(onEvent);
    onClosed_ = std::move(onClosed);
    if (connected_) rx_ = std::thread([this] { RecvLoop(); });
}

bool Session::Subscribe(const char* channel, const std::string& filterJson) {
    jm::Obj o;
    o.Str("t", "sub").Str("ch", channel);
    if (!filterJson.empty()) o.Raw("filter", filterJson);
    return connected_ && ws_.Send(o.End());
}

void Session::RecvLoop() {
    std::string text, err;
    while (ws_.Receive(&text, &err)) {
        json::Value v;
        json::Error je;
        if (!json::Parse(text, &v, &je)) continue;
        const std::string t = GetStr(v, "t");
        if (t == "res" || t == "err") {
            const json::Value* idv = v.Get("id");
            if (!idv || !idv->IsInteger()) continue;
            std::lock_guard lk(mx_);
            auto it = pending_.find(static_cast<int>(idv->number));
            if (it == pending_.end()) continue;
            Slot& s = it->second;
            s.done = true;
            if (t == "res") {
                s.reply.ok = true;
                // {"t":"res","id":N,"r":<json>}: the result verbatim, not re-written.
                const size_t p = text.find(",\"r\":");
                if (p != std::string::npos && text.size() > p + 6) s.reply.raw = text.substr(p + 5, text.size() - (p + 5) - 1);
                else if (const json::Value* r = v.Get("r")) s.reply.raw = oasis::standalone::WriteJson(*r);
            } else {
                const json::Value* c = v.Get("code");
                s.reply.code = c && c->IsNumber() ? static_cast<int>(c->number) : -32000;
                s.reply.msg = GetStr(v, "msg");
                if (const json::Value* d = v.Get("data"); d && d->IsObject()) s.reply.why = GetStr(*d, "code").substr(0, 32);
            }
            cv_.notify_all();
        } else if (t == "ev") {
            const json::Value* d = v.Get("d");
            if (!d) {
                if (const json::Value* b = v.Get("b"); b && b->IsArray() && !b->items.empty()) d = &b->items.back();
            }
            if (onEvent_ && !closing_) onEvent_(GetStr(v, "ch"), d ? *d : json::Value{});
        }
    }
    connected_ = false;
    {
        std::lock_guard lk(mx_);
        for (auto& [id, s] : pending_)
            if (!s.done) s.done = s.lost = true;
    }
    cv_.notify_all();
    if (onClosed_ && !closing_) onClosed_(err);
}

CallStatus Session::Call(const char* method, const std::string& paramsJson, int timeoutMs, const std::function<bool()>& cancelled, Reply* out) {
    int id;
    {
        std::lock_guard lk(mx_);
        if (!connected_) return CallStatus::Lost;
        id = nextId_++;
        pending_[id] = Slot{};
    }
    const std::string frame = jm::Obj().Str("t", "call").Int("id", id).Str("m", method).Raw("p", paramsJson).End();
    if (!ws_.Send(frame)) {
        std::lock_guard lk(mx_);
        pending_.erase(id);
        return CallStatus::SendFailed;
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    std::unique_lock lk(mx_);
    for (;;) {
        auto it = pending_.find(id);
        if (it->second.done) break;
        if (cancelled && cancelled()) {
            pending_.erase(it);
            return CallStatus::Cancelled;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            pending_.erase(it);
            return CallStatus::TimedOut;
        }
        cv_.wait_for(lk, std::chrono::milliseconds(100));
    }
    auto it = pending_.find(id);
    const bool lost = it->second.lost;
    *out = std::move(it->second.reply);
    pending_.erase(it);
    return lost ? CallStatus::Lost : CallStatus::Answered;
}

void Session::Close() {
    closing_ = true;
    connected_ = false;
    ws_.Close();
    if (rx_.joinable()) rx_.join();
    cv_.notify_all();
}
}  // namespace melange::launcher::oasislink
