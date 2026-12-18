#include "launcher/phone/game.h"

#include "launcher/phone/log.h"
#include "launcher/util.h"
#include "tools/json_mini.h"

namespace melange::launcher::phone {
namespace jm = melange::jsonmini;
namespace {
constexpr int kCallTimeoutMs = 4000;
}

bool OasisGame::Connect(const std::wstring& gameDir, const Sink& sink, std::string* why) {
    Disconnect();
    for (const wchar_t* sub : {L"", L"\\scripts", L"\\plugins"}) {
        std::string url;
        if (!ReadAll(gameDir + sub + L"\\Melange\\oasis_url.txt", &url, 8192)) continue;
        oasislink::WsUrl u;
        if (!oasislink::ParseWsUrl(oasislink::TrimUrl(url), &u, why)) continue;
        if (u.host != L"127.0.0.1" && u.host != L"localhost") {
            *why = "the address in oasis_url.txt is not this PC";
            continue;
        }
        auto s = std::make_shared<oasislink::Session>();
        json::Value welcome;
        if (!s->Open(u, "phone", "melange-phone", 1500, &welcome, why)) continue;
        const json::Value* server = welcome.Get("server");
        if (!server || server->string != "game") {
            *why = "that is not the running game";
            continue;
        }
        const uint64_t gen = ++gen_;
        s->Start(
            [sink, gen](const std::string& ch, const json::Value& d) { sink.event(gen, ch, d); },
            [sink, gen](const std::string& reason) {
                Log("the game connection ended (" + reason + ")");
                sink.closed(gen);
            });
        s->Subscribe("state", R"({"hz":5})");   // worms walk smoothly on the phone; only changes go on to it
        s->Subscribe("mod.mentat.remote");
        s->Subscribe("entities", R"({"hz":5,"kinds":["Projectile","Crate"]})");   // what flies and lies about on the map
        s->Subscribe("explosions");
        s->Subscribe("friends.msg");   // the cards friends swap (section 11)
        std::lock_guard lk(mx_);
        session_ = std::move(s);
        return true;
    }
    if (why->empty()) *why = "no oasis_url.txt";
    return false;
}

void OasisGame::Disconnect() {
    ++gen_;
    std::shared_ptr<oasislink::Session> s;
    {
        std::lock_guard lk(mx_);
        s.swap(session_);
    }
    if (s) s->Close();   // wakes a call that is waiting on it
}

GameApi::Status OasisGame::Call(const char* method, const std::string& params, json::Value* out) {
    const auto s = Current();
    if (!s) return Status::Unreachable;
    oasislink::Reply r;
    if (s->Call(method, params, kCallTimeoutMs, nullptr, &r) != oasislink::CallStatus::Answered) return Status::Unreachable;
    if (!r.ok) return r.code == -32601 ? Status::NoMentat : Status::Unreachable;
    json::Error e;
    return json::Parse(r.raw, out, &e) && out->IsObject() ? Status::Ok : Status::Unreachable;
}

GameApi::Status OasisGame::State(json::Value* out) {
    const Status s = Call("mod.mentat.state", "{}", out);
    // Mentat's channel appears with the mod: ask again for it now that the mod answers.
    if (const auto c = Current(); s == Status::Ok && c) c->Subscribe("mod.mentat.remote");
    return s;
}

GameApi::Status OasisGame::Options(const std::string& turn, json::Value* out) {
    return Call("mod.mentat.options", jm::Obj().Str("turn", turn).End(), out);
}

GameApi::Status OasisGame::Terrain(const std::string& map, long long have, json::Value* out) {
    return Call("mod.mentat.terrain", jm::Obj().Str("map", map).Int("have", have).End(), out);
}

GameApi::Status OasisGame::Weapons(const std::string& params, json::Value* out) { return Call("weapons.icons", params, out); }

GameApi::Status OasisGame::Social(const std::string& method, const std::string& params, json::Value* out) {
    for (const char* allowed : {"lobby.status", "lobby.host", "lobby.join", "lobby.leave", "lobby.ready", "lobby.start", "friends.list", "friends.send",
                                "local.options", "local.status", "local.start", "local.end", "mod.landsraad.ai.state", "mod.landsraad.ai.ask", "mod.landsraad.ai.stop", "mod.landsraad.ai.decide",
                                "mod.landsraad.presets.state", "mod.landsraad.presets.use", "mod.landsraad.presets.undo"}) {
        if (method != allowed) continue;
        const auto s = Current();
        if (!s) return Status::Unreachable;
        oasislink::Reply r;
        if (s->Call(allowed, params, kCallTimeoutMs, nullptr, &r) != oasislink::CallStatus::Answered) return Status::Unreachable;
        json::Error e;
        if (!r.ok) {
            if (r.code == -32601) return Status::NoMentat;
            // The game refused: -32002 while another lobby operation is running, -32003 when Oasis is read-only,
            // -32000 when [AI] Phone is off. A refused local.* says why in a code of its own.
            const std::string why = r.code == -32002 ? "busy" : !r.why.empty() && method.rfind("local.", 0) == 0 ? r.why : "refused";
            return json::Parse(jm::Obj().Bool("ok", false).Str("code", why).End(), out, &e) ? Status::Ok : Status::Unreachable;
        }
        return json::Parse(r.raw, out, &e, 1u << 20) ? Status::Ok : Status::Unreachable;
    }
    return Status::Unreachable;
}

GameApi::Command OasisGame::Run(const char* method, const std::string& params) {
    Command c;
    json::Value v;
    c.status = Call(method, params, &v);
    if (c.status != Status::Ok) return c;
    const json::Value* ok = v.Get("ok");
    const json::Value* code = v.Get("code");
    c.ok = ok && ok->IsBool() && ok->boolean;
    if (code && code->IsString()) c.code = code->string.substr(0, 32);
    return c;
}

GameApi::Command OasisGame::Order(const std::string& turn, const std::string& destJson, const std::string& weaponJson, const std::string& targetJson,
                                  const std::string& stopsJson, bool fire, const std::string& hideJson, const std::string& teamJson) {
    jm::Obj o;
    o.Str("turn", turn).Raw("dest", destJson).Raw("weapon", weaponJson).Raw("target", targetJson);
    if (!stopsJson.empty()) o.Raw("stops", stopsJson);
    if (!fire) o.Bool("fire", false);
    if (!hideJson.empty()) o.Raw("hide", hideJson);
    if (!teamJson.empty()) o.Raw("team", teamJson);
    return Run("mod.mentat.order", o.End());
}

GameApi::Command OasisGame::Answer(const std::string& turn, int level) {
    return Run("mod.mentat.answer", jm::Obj().Str("turn", turn).Int("level", level).End());
}

GameApi::Status SharedGame::Read(Kept* k, const std::string& key, json::Value* out, const std::function<Status(json::Value*)>& call) {
    if (k->at <= asked_ || k->key != key) {
        k->at = ++clock_;
        k->key = key;
        k->value = {};
        k->status = call(&k->value);
    }
    *out = k->value;
    return k->status;
}

GameApi::Status SharedGame::State(json::Value* out) {
    return Read(&state_, {}, out, [this](json::Value* v) { return game_.State(v); });
}
GameApi::Status SharedGame::Terrain(const std::string& map, long long have, json::Value* out) {
    return Read(&terrain_, map + "|" + std::to_string(have), out, [&](json::Value* v) { return game_.Terrain(map, have, v); });
}
GameApi::Status SharedGame::Weapons(const std::string& params, json::Value* out) {
    return Read(&weapons_, params, out, [&](json::Value* v) { return game_.Weapons(params, v); });
}
}  // namespace melange::launcher::phone
