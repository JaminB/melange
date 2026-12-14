// lobby.* and friends.*: programmatic lobby control for the phone companion (net/lobby_control.h) and the messages
// friends' PCs swap (net/friend_msg.h). Main thread.
#include <string>

#include "core/events.h"
#include "net/friend_msg.h"
#include "net/lobby_control.h"
#include "oasis/providers.h"
#include "oasis/rpc/params.h"
#include "tools/json_mini.h"

namespace melange::oasis::providers {
namespace {
namespace lc = net::lobbyctl;
using rpc::Fail;

std::string Id(uint64_t v) { return std::to_string(v); }

std::string StatusJson() {
    const lc::Status s = lc::Read();
    jsonmini::Arr members;
    for (const lc::Member& m : s.members)
        members.Raw(jsonmini::Obj().Str("id", Id(m.id)).Str("name", m.name).Bool("ready", m.ready).Bool("self", m.self)
                        .Bool("host", m.host).End());
    jsonmini::Obj o;
    o.Str("state", lc::StateName(s.state));
    if (s.lobby) o.Str("lobbyId", Id(s.lobby));
    else o.Raw("lobbyId", "null");
    o.Bool("isHost", s.isHost).Raw("members", members.End()).Str("menu", s.menu);
    if (s.op.name.empty()) {
        o.Raw("op", "null");
    } else {
        jsonmini::Obj op;
        op.Str("name", s.op.name).UInt("seq", s.op.seq).Bool("pending", s.op.pending);
        if (s.op.error.empty()) op.Raw("error", "null");
        else op.Str("error", s.op.error);
        op.Str("detail", s.op.detail);
        o.Raw("op", op.End());
    }
    return o.End();
}

void Refused(Result& r, const std::string& code, const std::string& why) {
    Fail(r, code == "busy" ? rpc::kBusy : rpc::kRefused, why);
    r.data = jsonmini::Obj().Str("code", code).End();
}

void Reply(Result& r, const std::string& code, const std::string& why) {
    if (!code.empty()) Refused(r, code, why);
    else r.json = StatusJson();
}

void Status(const Call&, Result& r, void*) { r.json = StatusJson(); }

void Host(const Call& c, Result& r, void*) {
    json::Value p;
    if (!rpc::ParseParams(c, &p, r)) return;
    int maxPlayers = 4;
    if (const json::Value* v = p.Get("maxPlayers"); v && !v->IsNull()) {
        if (!v->IsNumber() || (v->number != 2 && v->number != 3 && v->number != 4)) {
            Fail(r, rpc::kBadParams, "maxPlayers must be 2, 3 or 4");
            return;
        }
        maxPlayers = static_cast<int>(v->number);
    }
    bool friendsOnly = false;
    if (const json::Value* v = p.Get("friendsOnly"); v && !v->IsNull() && !rpc::Flag(p, "friendsOnly", &friendsOnly, r)) return;
    bool phone = false;
    if (const json::Value* v = p.Get("phone"); v && !v->IsNull() && !rpc::Flag(p, "phone", &phone, r)) return;
    std::string why;
    const std::string code = lc::Host(maxPlayers, friendsOnly, &why, phone);
    Reply(r, code, why);
}

void Join(const Call& c, Result& r, void*) {
    json::Value p;
    std::string text;
    if (!rpc::ParseParams(c, &p, r) || !rpc::Str(p, "lobbyId", &text, r)) return;
    uint64_t id = 0;
    bool ok = !text.empty() && text.size() <= 20;
    for (char ch : text) {
        ok = ok && ch >= '0' && ch <= '9';
        if (ok) id = id * 10 + static_cast<uint64_t>(ch - '0');
    }
    // a lobby's SteamID: account type chat (8) with the lobby instance flag
    if (!ok || ((id >> 52) & 0xf) != 8 || !(id & (0x40000ull << 32))) {
        Fail(r, rpc::kBadParams, "lobbyId must be a Steam lobby id, as a string");
        return;
    }
    bool phone = false;
    if (const json::Value* v = p.Get("phone"); v && !v->IsNull() && !rpc::Flag(p, "phone", &phone, r)) return;
    std::string why;
    const std::string code = lc::Join(id, &why, phone);
    Reply(r, code, why);
}

void Leave(const Call&, Result& r, void*) {
    std::string why;
    const std::string code = lc::Leave(&why);
    Reply(r, code, why);
}

void Ready(const Call& c, Result& r, void*) {
    json::Value p;
    bool on = true;
    if (!rpc::ParseParams(c, &p, r) || !rpc::Flag(p, "ready", &on, r)) return;
    std::string why;
    const std::string code = lc::Ready(on, &why);
    Reply(r, code, why);
}

void Start(const Call&, Result& r, void*) {
    std::string why;
    const std::string code = lc::Start(&why);
    Reply(r, code, why);
}

void Friends(const Call&, Result& r, void*) {
    jsonmini::Arr out;
    for (const lc::Friend& f : lc::Friends()) {
        jsonmini::Obj o;
        o.Str("id", Id(f.id)).Str("name", f.name).Bool("online", f.online).Bool("inGame", f.inGame).Bool("inThisGame", f.inThisGame);
        if (f.lobby) o.Str("lobbyId", Id(f.lobby));
        else o.Raw("lobbyId", "null");
        out.Raw(o.End());
    }
    r.json = out.End();
}
// {"id","data"}: a Steam friend and at most 1000 bytes of text.
void FriendsSend(const Call& c, Result& r, void*) {
    json::Value p;
    std::string text, data;
    if (!rpc::ParseParams(c, &p, r) || !rpc::Str(p, "id", &text, r) || !rpc::Str(p, "data", &data, r)) return;
    uint64_t id = 0;
    bool ok = !text.empty() && text.size() <= 20;
    for (char ch : text) {
        ok = ok && ch >= '0' && ch <= '9';
        if (ok) id = id * 10 + static_cast<uint64_t>(ch - '0');
    }
    if (!ok) {
        Fail(r, rpc::kBadParams, "id must be a Steam id, as a string");
        return;
    }
    const std::string code = net::friendmsg::Send(id, data);
    if (!code.empty()) Refused(r, code, "not sent: " + code);
    else r.json = "{}";
}

ChannelId g_friendMsg;
void OnFriendFrame() {
    net::friendmsg::Poll(HasSubscribers(g_friendMsg), [](uint64_t from, std::string_view data, void*) {
        Publish(g_friendMsg, jsonmini::Obj().Str("from", Id(from)).Str("data", std::string(data)).End());
    }, nullptr);
}
}  // namespace

void InstallLobbyControl() {
    lc::Install();
    AddMethod("lobby.status", &Status, nullptr, kRpcGameOnly);
    AddMethod("lobby.host", &Host, nullptr, kRpcMutating | kRpcGameOnly);
    AddMethod("lobby.join", &Join, nullptr, kRpcMutating | kRpcGameOnly);
    AddMethod("lobby.leave", &Leave, nullptr, kRpcMutating | kRpcGameOnly);
    AddMethod("lobby.ready", &Ready, nullptr, kRpcMutating | kRpcGameOnly);
    AddMethod("lobby.start", &Start, nullptr, kRpcMutating | kRpcGameOnly);
    AddMethod("friends.list", &Friends, nullptr, kRpcGameOnly);
    AddMethod("friends.send", &FriendsSend, nullptr, kRpcMutating | kRpcGameOnly);
    g_friendMsg = AddChannel("friends.msg");
    events::Subscribe(events::Event::Frame, &OnFriendFrame);
}
}  // namespace melange::oasis::providers
