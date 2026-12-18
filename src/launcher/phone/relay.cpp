#include "launcher/phone/relay.h"

#include <windows.h>

#include <algorithm>
#include <chrono>

#include "launcher/phone/crypto.h"
#include "launcher/phone/log.h"
#include "launcher/util.h"
#include "tools/json_mini.h"
#include "tools/json_read.h"

namespace melange::launcher::phone {
namespace {
constexpr uint64_t kPingMs = 25000;
constexpr int kSilenceMs = 70000;   // no pong for this long: the line is dead
}

bool ParseRelayUrl(const std::string& base, const std::string& room, oasislink::WsUrl* out) {
    std::string u = base;
    oasislink::WsUrl w;
    if (u.rfind("wss://", 0) == 0) {
        u.erase(0, 6);
        w.secure = w.proxy = true;
        w.port = 443;
    } else if (u.rfind("ws://", 0) == 0) {
        u.erase(0, 5);
        w.port = 80;
    } else {
        return false;
    }
    while (!u.empty() && u.back() == '/') u.pop_back();
    const size_t slash = u.find('/');
    std::string host = u.substr(0, slash), path = slash == std::string::npos ? std::string() : u.substr(slash);
    if (const size_t colon = host.rfind(':'); colon != std::string::npos) {
        w.port = atoi(host.c_str() + colon + 1);
        host.resize(colon);
    }
    if (host.empty() || w.port <= 0 || w.port > 65535) return false;
    if (!w.secure && host != "127.0.0.1" && host != "localhost") return false;
    w.host = Widen(host);
    w.target = Widen(path + "/r/" + crypto::B64(room));
    *out = std::move(w);
    return true;
}

bool Relay::Start(const std::string& baseUrl, const std::string& room, const std::string& hostToken, const std::string& joinToken, Sink sink) {
    Stop();
    if (!ParseRelayUrl(baseUrl, room, &url_)) return false;
    join_ = jsonmini::Obj()
                .Str("t", "join")
                .Int("v", 1)
                .Str("role", "host")
                .Str("token", crypto::B64(hostToken))
                .Str("joinHash", crypto::B64(crypto::Sha256(joinToken)))
                .End();
    sink_ = std::move(sink);
    stop_ = false;
    thread_ = std::thread([this] { Loop(); });
    return true;
}

void Relay::Halt() {
    std::shared_ptr<oasislink::WsClient> ws;
    {
        std::lock_guard lk(mx_);
        stop_ = true;
        ws = ws_;
    }
    cv_.notify_all();
    if (ws) ws->Close();
}

void Relay::Stop() {
    if (!thread_.joinable()) return;
    Halt();
    thread_.join();
}

bool Relay::Wait(int ms) {
    std::unique_lock lk(mx_);
    return !cv_.wait_for(lk, std::chrono::milliseconds(ms), [this] { return stop_; });
}

bool Relay::SendFrame(const std::string& frame) {
    std::shared_ptr<oasislink::WsClient> ws;
    {
        std::lock_guard lk(mx_);
        if (joined_) ws = ws_;
    }
    return ws && ws->SendBinary(frame);
}

bool Relay::SendControl(const std::string& json) {
    std::shared_ptr<oasislink::WsClient> ws;
    {
        std::lock_guard lk(mx_);
        if (joined_) ws = ws_;
    }
    return ws && ws->Send(json);
}

void Relay::Tick(uint64_t now) {
    std::shared_ptr<oasislink::WsClient> ws;
    {
        std::lock_guard lk(mx_);
        if (!joined_ || now - pingAt_ < kPingMs) return;
        pingAt_ = now;
        ws = ws_;
    }
    if (ws) ws->Send("ping");
}

void Relay::Loop() {
    int backoff = 1000;
    std::string lastError;
    for (;;) {
        {
            std::lock_guard lk(mx_);
            if (stop_) return;
        }
        auto ws = std::make_shared<oasislink::WsClient>();
        std::string err;
        int atLeast = 0;
        bool wasJoined = false;
        if (ws->Open(url_, 10000, &err)) {
            {
                std::lock_guard lk(mx_);
                if (stop_) return;
                ws_ = ws;
                pingAt_ = GetTickCount64();
            }
            ws->SetReceiveTimeout(kSilenceMs);
            std::string msg;
            bool binary = false;
            if (ws->Send(join_)) {
                while (ws->Receive(&msg, &err, &binary)) {
                    if (binary) {
                        if (wasJoined && msg.size() <= kMaxFrame) sink_({Event::Kind::Frame, false, msg});
                        continue;
                    }
                    if (msg == "pong") continue;
                    json::Value v;
                    json::Error e;
                    if (!json::Parse(msg, &v, &e) || !v.IsObject()) continue;
                    const json::Value* t = v.Get("t");
                    const std::string type = t && t->IsString() ? t->string : std::string();
                    if (type == "joined") {
                        const json::Value* p = v.Get("peer");
                        wasJoined = true;
                        backoff = 1000;
                        lastError.clear();
                        {
                            std::lock_guard lk(mx_);
                            joined_ = true;
                        }
                        Log("on the relay");
                        sink_({Event::Kind::Joined, p && p->boolean, {}});
                    } else if (type == "peer") {
                        const json::Value* on = v.Get("online");
                        sink_({Event::Kind::Peer, on && on->boolean, {}});
                    } else if (type == "error") {
                        const json::Value* c = v.Get("code");
                        const std::string code = c && c->IsString() ? c->string.substr(0, 24) : std::string();
                        Log("the relay refused: " + code);
                        // Trying at once again would only be refused again.
                        atLeast = code == "replaced" || code == "rate" || code == "version" || code == "bad_token" ? 30000 : 0;
                        sink_({Event::Kind::Error, false, code});
                        break;
                    }
                }
            }
        }
        bool stopping;
        {
            std::lock_guard lk(mx_);
            joined_ = false;
            ws_.reset();
            stopping = stop_;
        }
        if (stopping) return;
        if (!err.empty() && err != lastError) {
            lastError = err;
            Log("relay: " + err);
        }
        sink_({Event::Kind::Down, false, {}});
        if (!Wait(std::max(backoff, atLeast))) return;
        backoff = std::min(backoff * 2, 30000);
    }
}
}  // namespace melange::launcher::phone
