#include "launcher/phone/social.h"

#include <windows.h>

#include <algorithm>

#include "launcher/phone/third_party/qrcodegen.hpp"
#include "launcher/util.h"
#include "tools/decimal.h"
#include "tools/json_mini.h"

namespace melange::launcher::phone {
namespace jm = melange::jsonmini;
namespace {
constexpr size_t kMaxFriends = 100;   // the relay's grant limit
constexpr size_t kMaxCard = 1000;     // friends.send
const std::string kAad = "melange-invite-v1|";
// The game cannot say whether a lobby is full, closed or a stranger's.
const char kLinkNote[] = "Couldn't join. This works between Steam friends, and only while the lobby is open.";
const char kNoFriendsNote[] = "Steam didn't say who your friends are, so Melange left that lobby. Check that Steam is online on your PC, then try again.";

std::string Str(const json::Value& o, const char* k, size_t max = 512) {
    const json::Value* v = o.Get(k);
    return v && v->IsString() && v->string.size() <= max ? v->string : std::string();
}
bool Flag(const json::Value& o, const char* k) {
    const json::Value* v = o.Get(k);
    return v && v->IsBool() && v->boolean;
}
double Num(const json::Value& o, const char* k, double d = 0) {
    const json::Value* v = o.Get(k);
    return v && v->IsNumber() && v->number > -1e15 && v->number < 1e15 ? v->number : d;
}
bool Token(const std::string& s) {
    std::string raw;
    return s.size() >= 16 && s.size() <= 64 && crypto::UnB64(s, &raw);
}
std::string HashOf(const std::string& token) { return crypto::B64(crypto::Sha256(token)); }
// Still open: answered "not now" (busy, in_match) included, since the friend's card stays and they may join once free.
bool Waiting(const std::string& s) { return s == "sent" || s == "pc_off" || s == "busy" || s == "in_match" || s == "starting" || s == "accepted"; }
// Not taken up yet: these run out with the invite.
bool Unanswered(const std::string& s) { return s == "sent" || s == "pc_off" || s == "busy" || s == "in_match"; }
// A lobby id as the game writes it, from one that a link carries; "" when it is none.
std::string LobbyId(const std::string& s) {
    uint64_t id = 0;
    return ParseU64(s, &id) && id ? std::to_string(id) : std::string();
}
std::string QrRows(const std::string& text) {
    jm::Arr rows;
    try {
        const qrcodegen::QrCode qr = qrcodegen::QrCode::encodeText(text.c_str(), qrcodegen::QrCode::Ecc::MEDIUM);
        for (int y = 0; y < qr.getSize(); ++y) {
            std::string row;
            for (int x = 0; x < qr.getSize(); ++x) row += qr.getModule(x, y) ? '1' : '0';
            rows.Str(row);
        }
    } catch (const std::exception&) {
        return "[]";
    }
    return rows.End();
}
}  // namespace

Social::Social(SocialIo io, std::wstring dataDir, const SocialTimes& times) : io_(std::move(io)), dir_(std::move(dataDir)), t_(times) {
    Load();
    LoadOptions();
    chatSid_ = crypto::B64(crypto::Random(16));
}

bool Social::Handles(const std::string& type) {
    return type.rfind("lobby.", 0) == 0 || type.rfind("invite.", 0) == 0 || type == "invites.set" || type == "friend.set" || type == "chat.send" ||
           type == "local.start" || type == "local.end" || type == "table.deal" || type == "ai.ask" || type == "ai.stop" || type == "ai.decide" ||
           type == "presets.use" || type == "presets.undo";
}

// ---------------------------------------------------------------- what is kept
void Social::Load() {
    std::string blob, text;
    json::Value v;
    json::Error e;
    if (!ReadAll(dir_ + L"\\friends.bin", &blob, 1u << 20) || !crypto::Unprotect(blob, &text) || !json::Parse(text, &v, &e) || !v.IsObject()) return;
    on_ = Flag(v, "on");
    box_ = Str(v, "box");
    owner_ = Str(v, "owner");
    crypto::UnB64(Str(v, "priv"), &key_.priv);
    crypto::UnB64(Str(v, "pub"), &key_.pub);
    nextId_ = static_cast<int>(Num(v, "next", 1));
    if (const json::Value* list = v.Get("friends"); list && list->IsArray())
        for (const json::Value& f : list->items) {
            Friend p;
            p.sid = Str(f, "sid");
            p.id = static_cast<int>(Num(f, "id"));
            p.name = Str(f, "name");
            crypto::UnB64(Str(f, "pub"), &p.pub);
            p.box = Str(f, "box");
            p.send = Str(f, "send");
            p.token = Str(f, "token");
            p.mute = Flag(f, "mute");
            p.blocked = Flag(f, "blocked");
            if (!p.sid.empty()) friends_.push_back(std::move(p));
        }
    if (const json::Value* list = v.Get("done"); list && list->IsArray())
        for (const json::Value& d : list->items)
            if (d.IsString()) done_.push_back(d.string);
    if (const json::Value* list = v.Get("drops"); list && list->IsArray())
        for (const json::Value& d : list->items)
            if (!Str(d, "box").empty() && drops_.size() < 8) drops_.emplace_back(Str(d, "box"), Str(d, "owner"));
    grantsDirty_ = on_;   // the relay may have lost the box
}

void Social::Save() {
    jm::Arr friends;
    for (const Friend& f : friends_)
        friends.Raw(jm::Obj().Str("sid", f.sid).Int("id", f.id).Str("name", f.name).Str("pub", crypto::B64(f.pub)).Str("box", f.box)
                        .Str("send", f.send).Str("token", f.token).Bool("mute", f.mute).Bool("blocked", f.blocked).End());
    jm::Arr done, drops;
    for (const std::string& d : done_) done.Str(d);
    for (const auto& [box, owner] : drops_) drops.Raw(jm::Obj().Str("box", box).Str("owner", owner).End());
    const std::string text = jm::Obj().Bool("on", on_).Str("box", box_).Str("owner", owner_).Str("priv", crypto::B64(key_.priv))
                                 .Str("pub", crypto::B64(key_.pub)).Int("next", nextId_).Raw("friends", friends.End()).Raw("done", done.End())
                                 .Raw("drops", drops.End()).End();
    std::string blob;
    MakeDirs(dir_);
    if (!crypto::Protect(text, &blob) || WriteAtomic(dir_ + L"\\friends.bin", blob) != 0) io_.log("could not save the friend links");
}

void Social::MakeBox() {
    if (!box_.empty() && !key_.priv.empty()) return;
    box_ = crypto::B64(crypto::Random(16));
    owner_ = crypto::B64(crypto::Random(32));
    crypto::Generate(&key_);
}

namespace {
// Deleted, or not there to delete.
bool Gone(int status) { return (status >= 200 && status < 300) || status == 404; }
}  // namespace

void Social::DropBox() {
    std::string reply;
    if (box_.empty()) return;
    // Until the relay has deleted it, friends' posts are still taken and still ring this phone.
    if (!Gone(io_.mail("DELETE", box_, owner_, {}, &reply)) && drops_.size() < 8) drops_.emplace_back(box_, owner_);
}

void Social::RetryDrops() {
    const size_t had = drops_.size();
    std::string reply;
    drops_.erase(std::remove_if(drops_.begin(), drops_.end(), [&](const auto& d) { return Gone(io_.mail("DELETE", d.first, d.second, {}, &reply)); }),
                 drops_.end());
    if (drops_.size() != had) Save();
}

void Social::TickDrops() {
    const uint64_t now = Now();
    if (!drops_.empty() && now >= dropAt_) {
        dropAt_ = now + static_cast<uint64_t>(t_.mailMs);
        RetryDrops();
    }
}

bool ForgetFriendsOffline(const std::wstring& dataDir) {
    SocialIo io;
    io.mail = [](const char*, const std::string&, const std::string&, const std::string&, std::string*) { return 0; };
    io.clock = [] { return static_cast<uint64_t>(GetTickCount64()); };
    io.log = [](const std::string&) {};
    Social s(std::move(io), dataDir);
    s.Forget();
    return s.DropsPending();
}

void Social::Forget() {
    DropBox();
    on_ = grantsDirty_ = false;
    box_.clear();
    owner_.clear();
    key_ = {};
    friends_.clear();
    done_.clear();
    sent_.clear();
    ChatClear();
    if (drops_.empty()) DeleteFileW((dir_ + L"\\friends.bin").c_str());
    else Save();   // only what is still to be deleted, for the next start
    DeleteFileW((dir_ + L"\\options.json").c_str());
    optionsKept_.clear();   // written again with the next read, for the next phone
}

Social::Friend* Social::Find(const std::string& sid) {
    for (Friend& f : friends_)
        if (f.sid == sid) return &f;
    return nullptr;
}
Social::Friend* Social::FindId(int id) {
    for (Friend& f : friends_)
        if (f.id == id) return &f;
    return nullptr;
}
Social::Friend& Social::Add(const std::string& sid) {
    if (Friend* f = Find(sid)) return *f;
    Friend f;
    f.sid = sid;
    f.id = nextId_++;
    f.token = crypto::B64(crypto::Random(16));
    if (const auto it = roster_.find(sid); it != roster_.end()) f.name = it->second.name;
    friends_.push_back(std::move(f));
    return friends_.back();
}

// ---------------------------------------------------------------- friends and cards
bool Social::FetchFriends(std::map<std::string, Presence>* out) {
    json::Value v;
    if (io_.game("friends.list", "{}", &v) != GameApi::Status::Ok) return false;
    const json::Value* list = v.IsArray() ? &v : v.Get("friends");
    // Lua has one empty table for both: {"friends":{}} is an empty list.
    if (!list || (!list->IsArray() && !(list->IsObject() && list->members.empty()))) return false;
    out->clear();
    for (const json::Value& f : list->items) {
        const std::string sid = Str(f, "id", 32);
        // "inGame" is any game at all where the game also says "inThisGame".
        const char* playing = f.Get("inThisGame") ? "inThisGame" : "inGame";
        if (!sid.empty() && out->size() < 2000) (*out)[sid] = {Str(f, "name", 128), Flag(f, "online"), Flag(f, playing)};
    }
    return true;
}

bool Social::ReadFriends() {
    if (!FetchFriends(&roster_)) return false;   // unknown: the links stay
    // Steam that is not ready yet lists nobody: that must not drop every link at once.
    if (!roster_.empty()) emptySince_ = 0;
    else if (!emptySince_) emptySince_ = Now();
    if (roster_.empty() && Now() - emptySince_ < static_cast<uint64_t>(t_.emptyMs)) return false;
    bool changed = false;
    const auto gone = std::remove_if(friends_.begin(), friends_.end(), [&](const Friend& f) { return !roster_.count(f.sid); });
    if (gone != friends_.end()) {
        friends_.erase(gone, friends_.end());
        changed = grantsDirty_ = true;
        grantsAt_ = 0;
        io_.log("friends: dropped the link of someone who is no longer a friend");
    }
    for (Friend& f : friends_)
        if (const std::string& n = roster_[f.sid].name; !n.empty() && n != f.name) {
            f.name = n;
            changed = true;
        }
    if (changed) Save();
    return true;
}

void Social::SendCard(const Friend& f, bool want) {
    const std::string card = jm::Obj().Str("m", "melange-invite").Int("v", 1).Str("pub", crypto::B64(key_.pub)).Str("box", box_)
                                 .Str("token", f.token).Bool("want", want).End();
    json::Value r;
    io_.game("friends.send", jm::Obj().Str("id", f.sid).Str("data", card).End(), &r);
}

void Social::OnFriendMessage(const json::Value& d) {
    const std::string from = Str(d, "from", 32), data = Str(d, "data", kMaxCard);
    if (!on_ || from.empty() || data.empty()) return;
    json::Value c;
    json::Error e;
    if (!json::Parse(data, &c, &e) || !c.IsObject() || Num(c, "v") != 1) return;
    if (Str(c, "m") == "melange-chat") return OnChat(from, c);
    if (Str(c, "m") != "melange-invite") return;
    std::string pub, shared, raw;
    const std::string box = Str(c, "box"), token = Str(c, "token");
    if (!crypto::UnB64(Str(c, "pub"), &pub) || pub.size() != 65 || box.size() != 22 || !crypto::UnB64(box, &raw) || !Token(token) ||
        !crypto::Ecdh(key_, pub, &shared))
        return;
    // Only a friend: the game says so, and the friend list is asked too.
    if (!roster_.count(from) && (!ReadFriends() || !roster_.count(from))) return;
    Friend* known = Find(from);
    if (known && known->blocked) return;
    if (!known && friends_.size() >= kMaxFriends) return;
    Friend& f = Add(from);
    const bool fresh = !f.Linked();
    const bool changed = f.pub != pub || f.box != box || f.send != token;
    f.pub = pub;
    f.box = box;
    f.send = token;
    if (changed) {
        grantsDirty_ = true;
        grantsAt_ = 0;
        Save();
        if (fresh) io_.log("friends: linked with a friend");
    }
    const uint64_t now = Now();
    if (Flag(c, "want") && (!repliedAt_.count(from) || now - repliedAt_[from] >= static_cast<uint64_t>(t_.cardReplyMs))) {
        repliedAt_[from] = now;
        // The relay has to know their token before they may use it.
        if (grantsDirty_) PutGrants();
        SendCard(f, false);
    }
}

// ---------------------------------------------------------------- the mailbox
std::string Social::PairKey(const Friend& f) const {
    std::string shared;
    if (!crypto::Ecdh(key_, f.pub, &shared)) return {};
    return crypto::Hkdf(shared, "melange-invite-salt", "melange-invite-v1", 32);
}

std::string Social::Seal(const Friend& f, const std::string& payload) const {
    const std::string key = PairKey(f), iv = crypto::Random(12);
    std::string sealed;
    if (key.empty() || !crypto::Seal(key, iv, kAad + box_ + "|" + f.box, payload, &sealed)) return {};
    return crypto::B64(iv + sealed);
}

bool Social::Unseal(const Friend& f, const std::string& data, json::Value* out) const {
    std::string bytes, plain;
    if (!crypto::UnB64(data, &bytes) || bytes.size() < 29) return false;
    const std::string key = PairKey(f);
    if (key.empty() || !crypto::Open(key, bytes.substr(0, 12), kAad + f.box + "|" + box_, std::string_view(bytes).substr(12), &plain)) return false;
    json::Error e;
    return json::Parse(plain, out, &e) && out->IsObject();
}

int Social::Post(const Friend& f, const std::string& payload, bool ring) {
    const std::string data = Seal(f, payload);
    if (data.empty()) return 0;
    std::string reply;
    const int ttl = std::max(10, t_.inviteTtlMs / 1000);
    return io_.mail("POST", f.box, f.send, jm::Obj().Str("data", data).Int("ttl", ttl).Bool("ring", ring).End(), &reply);
}

void Social::Reply(const std::string& sid, const std::string& inv, const char* r) {
    if (const Friend* f = Find(sid); f && f->Linked()) Post(*f, jm::Obj().Str("t", "reply").Str("inv", inv).Str("r", r).End(), false);
}

void Social::PutGrants() {
    jm::Arr grants;
    for (const Friend& f : friends_)
        if (!f.blocked) grants.Raw(jm::Obj().Str("h", HashOf(f.token)).Bool("mute", f.mute).End());
    std::string reply;
    if (io_.mail("PUT", box_, owner_, jm::Obj().Raw("grants", grants.End()).End(), &reply) == 200) grantsDirty_ = false;
    else grantsAt_ = Now() + 5000;
}

void Social::ReadReplies() {
    std::string text;
    json::Value v;
    json::Error e;
    if (io_.mail("GET", box_, owner_, {}, &text) != 200 || !json::Parse(text, &v, &e, 1u << 20)) return;
    const json::Value* items = v.Get("items");
    if (!items || !items->IsArray()) return;
    for (const json::Value& item : items->items) {
        const std::string from = Str(item, "from");
        for (Sent& s : sent_) {
            const Friend* f = Find(s.sid);
            json::Value m;
            if (!Waiting(s.state) || !f || !f->Linked() || HashOf(f->token) != from || !Unseal(*f, Str(item, "data", 4096), &m)) continue;
            if (Str(m, "t") != "reply" || Str(m, "inv") != s.inv) continue;
            const std::string r = Str(m, "r");
            for (const char* known : {"accepted", "declined", "starting", "pc_off", "in_match", "busy", "full", "gone", "failed", "joined"})
                // Items come oldest first and stay until they expire: an earlier word does not take back a later one.
                if (r == known && !(r == "pc_off" && s.state != "sent") && !(r == "starting" && s.state == "accepted"))
                    // The game only says that a join failed; why is plain from here.
                    s.state = r == "failed" && static_cast<int>(members_.size()) >= max_ ? "full" : r;
        }
    }
}

void Social::CancelInvites() {
    for (Sent& s : sent_) {
        if (!Waiting(s.state)) continue;
        if (const Friend* f = Find(s.sid); f && f->Linked()) Post(*f, jm::Obj().Str("t", "cancel").Str("inv", s.inv).End(), true);
        s.state = "cancelled";
    }
}

// ---------------------------------------------------------------- the lobby
void Social::ReadLobby() {
    json::Value v;
    const GameApi::Status st = io_.game("lobby.status", "{}", &v);
    if (st == GameApi::Status::NoMentat) {
        available_ = false;
        return;
    }
    if (st != GameApi::Status::Ok) return;
    if (!v.Get("state")) return;   // refused
    available_ = lobbyKnown_ = true;
    const std::string was = state_, before = lobbyId_;
    const std::string s = Str(v, "state");
    state_ = s == "hosting" || s == "joined" || s == "ingame" ? s : "none";
    lobbyId_ = Str(v, "lobbyId", 64);
    isHost_ = Flag(v, "isHost");
    members_.clear();
    if (const json::Value* list = v.Get("members"); list && list->IsArray())
        for (const json::Value& m : list->items) {
            if (members_.size() >= 16) break;
            members_.push_back({Str(m, "name", 128), Flag(m, "ready"), Flag(m, "self"), Flag(m, "host"), Str(m, "id", 32)});
            if (Flag(m, "self")) ready_ = Flag(m, "ready");
        }
    if (!InLobby()) ready_ = false;
    // A friend who joined and has left again can be invited again.
    sent_.erase(std::remove_if(sent_.begin(), sent_.end(), [&](Sent& s) {
        const Friend* f = s.state == "joined" ? Find(s.sid) : nullptr;
        if (!f) return false;
        const bool in = std::any_of(members_.begin(), members_.end(), [&](const Member& m) { return m.name == f->name; });
        if (in) s.seen = true;
        return s.seen && !in;
    }), sent_.end());
    op_ = {};
    if (const json::Value* op = v.Get("op"); op && op->IsObject()) op_ = {Num(*op, "seq", -1), Flag(*op, "pending"), Str(*op, "error", 32)};
    if (was == "hosting" && state_ != "hosting") CancelInvites();
    if (!before.empty() && lobbyId_ != before) {   // invites belong to one lobby; the next one starts with none
        CancelInvites();
        sent_.clear();
    }
}

std::string Social::LobbyCall(const char* method, const std::string& params, double* seq) {
    json::Value v;
    const GameApi::Status st = io_.game(method, params, &v);
    if (st == GameApi::Status::NoMentat) return "no_lobby";
    if (st != GameApi::Status::Ok) return "no_game";
    if (const json::Value* ok = v.Get("ok"); ok && ok->IsBool() && !ok->boolean) return Str(v, "code", 32) == "busy" ? "busy" : "no_game";
    if (const json::Value* op = v.Get("op"); seq && op && op->IsObject()) *seq = Num(*op, "seq", -1);
    return "ok";
}

void Social::EndGoal(const char* reply, const std::string& note) {
    const std::string how = reply ? reply : "";
    if (goal_.kind == Goal::Kind::Join && goal_.link) {
        // Given up, but the game may still be on its way in: it is not left there, its host unseen.
        if (how != "joined") {
            if (goal_.tried) link_.leave = true, link_.until = Now() + static_cast<uint64_t>(t_.joinMs);
            else link_ = {};
        }
        goal_ = {};
        note_ = how == "failed" ? kLinkNote : note;
        return;
    }
    if (goal_.kind == Goal::Kind::Join && reply) Reply(goal_.sid, goal_.inv, reply);
    goal_ = {};
    note_ = note;
}

// The host takes its invites back when its lobby closes (or its match starts): a join that fails after that found the
// lobby gone. The game cannot say which (full, closed and gone are one failure to it), so the mailbox is asked.
bool Social::TakenBack(const std::string& sid, const std::string& inv) {
    const Friend* f = Find(sid);
    std::string text;
    json::Value v;
    json::Error e;
    if (!f || !f->Linked() || box_.empty() || io_.mail("GET", box_, owner_, {}, &text) != 200 || !json::Parse(text, &v, &e, 1u << 20)) return false;
    const json::Value* items = v.Get("items");
    if (!items || !items->IsArray()) return false;
    for (const json::Value& i : items->items) {
        json::Value m;
        if (Str(i, "from") == HashOf(f->token) && Unseal(*f, Str(i, "data", 4096), &m) && Str(m, "t") == "cancel" && Str(m, "inv") == inv) return true;
    }
    return false;
}

void Social::FailJoin(const std::string& note) {
    if (TakenBack(goal_.sid, goal_.inv)) return EndGoal("gone", "That lobby has closed.");
    EndGoal("failed", note);
}

// The game takes one lobby request at a time, and can still be finishing the join when the player taps Ready.
void Social::Ready() {
    if (!readyUntil_) return;
    readyError_ = "ok";
    if (!InLobby() || Now() >= readyUntil_) {
        readyUntil_ = 0;
        return;
    }
    const std::string code = LobbyCall("lobby.ready", jm::Obj().Bool("ready", readyWant_).End());
    lobbyAt_ = 0;
    if (code == "busy") return;
    readyUntil_ = 0;
    readyError_ = code;
    if (code == "ok") ready_ = readyWant_;
}

int Social::HostIsFriend() {
    const auto host = std::find_if(members_.begin(), members_.end(), [](const Member& m) { return m.host && !m.sid.empty(); });
    if (host == members_.end()) return -1;
    std::map<std::string, Presence> friends;
    if (!FetchFriends(&friends) || friends.empty()) return -1;   // Steam that is not ready lists nobody
    return friends.count(host->sid) ? 1 : 0;
}

bool Social::TendLink() {
    if (link_.lobby.empty()) return false;
    const bool up = io_.gameUp() && lobbyKnown_, pending = up && op_.pending && link_.seq >= 0 && op_.seq == link_.seq;
    if (link_.until && pending) link_.until = Now() + static_cast<uint64_t>(t_.joinMs);
    else if (link_.until && Now() >= link_.until) link_ = {};   // it never turned up there
    if (!up || link_.lobby.empty()) return false;
    const bool goal = goal_.kind == Goal::Kind::Join && goal_.link;
    // Where the link's own join has led is the link's lobby, whatever the game calls it.
    if (InLobby() && !lobbyId_.empty() && link_.seq >= 0 && op_.seq == link_.seq && op_.error.empty()) {
        link_.lobby = lobbyId_;
        if (goal) goal_.lobby = lobbyId_;
    }
    if (!InLobby() || lobbyId_ != link_.lobby) {
        if (!goal && !pending && !link_.until && state_ != "ingame") link_ = {};   // left
        return false;
    }
    if (!link_.leave) {
        if (pending) return false;
        const int is = HostIsFriend();
        if (is > 0) {
            link_ = {};
            return false;
        }
        if (!link_.askedAt) link_.askedAt = Now();
        link_.unknown = is < 0;
        if (is < 0 && Now() - link_.askedAt < static_cast<uint64_t>(t_.emptyMs)) return false;   // looked up again each time round
        link_.leave = true;
        io_.log(is < 0 ? "a link led to a lobby, and Steam does not say who is a friend: leaving it" : "a link led to the lobby of someone who is no Steam friend: leaving it");
    }
    // Refused while the game is still busy with the join: asked again.
    LobbyCall("lobby.leave", "{}");
    ReadLobby();
    lobbyAt_ = 0;
    if (link_.until) link_.until = Now() + static_cast<uint64_t>(t_.joinMs);
    else note_ = link_.unknown ? kNoFriendsNote : kLinkNote;
    if (InLobby() && lobbyId_ == link_.lobby) return true;
    if (goal) goal_ = {};
    link_ = {};
    return true;
}

void Social::Advance() {
    if (TendLink()) return;
    if (goal_.kind == Goal::Kind::None) return;
    const uint64_t now = Now();
    const bool join = goal_.kind == Goal::Kind::Join;
    if (now >= goal_.deadline) {
        const std::string late = "Your game didn't get ready in time. Look at your PC, then try again.";
        return join ? FailJoin(late) : EndGoal("failed", late);
    }
    if (!io_.gameUp() || !lobbyKnown_) return;
    // A lobby is there before the game's own operation is done: it may still be making it friends-only, or finishing
    // the join, and either can still fail.
    const bool ours = goal_.asked && goal_.seq >= 0 && op_.seq == goal_.seq;
    if (join) {
        if (InLobby() && lobbyId_ == goal_.lobby) {
            if (ours && op_.pending) return;
            return EndGoal("joined", "");
        }
        if (state_ == "ingame") return EndGoal("in_match", "You're already in a match.");
        if (InLobby()) return EndGoal("busy", "You're already in another lobby.");
    } else {
        if (InLobby()) {
            if (ours && op_.pending) return;
            if (ours && op_.error == "friends_only_failed") {
                // Anyone could join it: it is left at once, not kept as the phone's table.
                LobbyCall("lobby.leave", "{}");
                lobbyAt_ = 0;
                return EndGoal(nullptr, "Steam didn't make your lobby friends-only, so Melange closed it. Try again.");
            }
            return EndGoal(nullptr, "");
        }
        if (state_ == "ingame") return EndGoal(nullptr, "You're already in a match.");
    }
    if (goal_.asked) {
        if (op_.seq == goal_.seq && goal_.seq >= 0) {   // the game is working on it, or says how it went
            if (op_.pending) return;
            if (op_.error == "wrong_menu") return EndGoal("failed", "Go to the main menu on your PC, then try again.");
            if (!op_.error.empty()) return join ? FailJoin("Couldn't join: that lobby is full or has closed.") : EndGoal("failed", "Couldn't open a lobby. Look at your PC.");
        }
        if (now - goal_.asked < static_cast<uint64_t>(t_.joinMs)) return;
        return join ? FailJoin("Couldn't join that lobby.") : EndGoal("failed", "Couldn't open a lobby. Look at your PC.");
    }
    if (goal_.tried && now - goal_.tried >= static_cast<uint64_t>(t_.joinMs))
        return join ? FailJoin("Couldn't join that lobby.") : EndGoal("failed", "Couldn't open a lobby. Look at your PC.");
    // Asked again each time round while the game is still on its way to its menus.
    if (!goal_.tried) goal_.tried = now;
    goal_.seq = -1;
    // "phone": the game gives this player's team to the phone (docs/phone-protocol.md section 11)
    const std::string code =
        join ? LobbyCall("lobby.join", jm::Obj().Str("lobbyId", goal_.lobby).Bool("phone", true).End(), &goal_.seq)
             : LobbyCall("lobby.host", jm::Obj().Int("maxPlayers", goal_.max).Bool("friendsOnly", true).Bool("phone", true).End(), &goal_.seq);
    if (code == "ok") {
        goal_.asked = now;
        if (goal_.link) link_.seq = goal_.seq;
        lobbyAt_ = 0;
    } else if (code == "no_lobby") {
        EndGoal("failed", "Update Melange on your PC to play with friends.");
    }
}

// ---------------------------------------------------------------- the phone's commands
std::string Social::Host(int max) {
    if (!available_) return "no_lobby";
    if (io_.gameUp()) ReadLobby();
    else lobbyKnown_ = false, state_ = "none";
    if (state_ == "ingame") return "in_match";
    if (state_ == "hosting") return "ok";
    if (state_ == "joined" || goal_.kind != Goal::Kind::None || localGoal_.on) return "busy";
    goal_.kind = Goal::Kind::Host;
    goal_.max = max_ = max;
    goal_.deadline = Now() + static_cast<uint64_t>(t_.startMs);
    if (!io_.gameUp()) {
        if (io_.startGame) io_.startGame();
        else note_ = "Start Worms Ultimate Mayhem on your PC. Your lobby opens as soon as it is up.";
    }
    return "ok";
}

std::string Social::Invite(int friendId) {
    if (!on_) return "off";
    Friend* f = FindId(friendId);
    if (!f || !f->Linked()) return "no_friend";
    if (io_.gameUp()) ReadLobby();
    if (state_ != "hosting" || lobbyId_.empty()) return "not_hosting";
    if (static_cast<int>(members_.size()) >= max_) return "full";
    const uint64_t now = Now();
    auto& times = invitedAt_[f->sid];
    while (!times.empty() && now - times.front() >= 3600000) times.pop_front();
    if (static_cast<int>(times.size()) >= t_.invitesPerHour || (!times.empty() && now - times.back() < static_cast<uint64_t>(t_.inviteGapMs))) return "rate";
    const std::string inv = crypto::B64(crypto::Random(12));
    const int status = Post(*f, jm::Obj().Str("t", "invite").Str("inv", inv).Str("lobby", lobbyId_).Int("players", static_cast<int>(members_.size()))
                                    .Int("max", max_).End(), true);
    if (status == 403) {   // they forgot or blocked us: the link is over until their card comes again
        f->pub.clear();
        f->box.clear();
        f->send.clear();
        Save();
        return "no_friend";
    }
    if (status == 429) return "rate";
    if (status != 200) return "failed";
    times.push_back(now);
    sent_.erase(std::remove_if(sent_.begin(), sent_.end(), [&](const Sent& s) { return s.sid == f->sid; }), sent_.end());
    sent_.push_back({f->sid, inv, "sent", now});
    mailAt_ = now + static_cast<uint64_t>(t_.mailMs);
    return "ok";
}

// The PC reads its own mailbox: the phone's word is only which item.
std::string Social::Accept(const std::string& item) {
    if (!on_) return "off";
    std::string text;
    json::Value v;
    json::Error e;
    if (io_.mail("GET", box_, owner_, {}, &text) != 200 || !json::Parse(text, &v, &e, 1u << 20)) return "failed";
    const json::Value* items = v.Get("items");
    if (!items || !items->IsArray()) return "failed";
    const Friend* from = nullptr;
    json::Value inv;
    const double serverNow = Num(v, "now");
    for (const json::Value& i : items->items) {
        if (Str(i, "id") != item || !(Num(i, "exp") > serverNow)) continue;
        for (const Friend& f : friends_) {
            json::Value m;
            if (f.Linked() && HashOf(f.token) == Str(i, "from") && Unseal(f, Str(i, "data", 4096), &m) && Str(m, "t") == "invite") {
                from = &f;
                inv = std::move(m);
                break;
            }
        }
        break;
    }
    if (!from) return "expired";
    const std::string id = Str(inv, "inv", 64), lobby = LobbyId(Str(inv, "lobby", 64)), sid = from->sid;
    if (id.empty() || lobby.empty()) return "expired";
    for (const json::Value& i : items->items) {
        json::Value m;
        if (Str(i, "from") == HashOf(from->token) && Unseal(*from, Str(i, "data", 4096), &m) && Str(m, "t") == "cancel" && Str(m, "inv") == id)
            return "cancelled";
    }
    const std::string key = sid + " " + id;
    if (std::find(done_.begin(), done_.end(), key) != done_.end()) return "duplicate";
    if (!available_) return "no_lobby";
    if (io_.gameUp()) ReadLobby();
    else lobbyKnown_ = false, state_ = "none";
    if (state_ == "ingame") {
        Reply(sid, id, "in_match");
        return "in_match";
    }
    if (InLobby() && lobbyId_ == lobby) return "duplicate";
    if (InLobby() || goal_.kind != Goal::Kind::None || localGoal_.on) {
        Reply(sid, id, "busy");
        return "busy";
    }
    done_.push_back(key);
    while (done_.size() > 50) done_.pop_front();
    Save();
    goal_ = {};
    goal_.kind = Goal::Kind::Join;
    goal_.lobby = lobby;
    if (link_.lobby == lobby) link_ = {};   // a friend's word, not a link's
    goal_.sid = sid;
    goal_.inv = id;
    goal_.deadline = Now() + static_cast<uint64_t>(t_.startMs);
    max_ = std::clamp(static_cast<int>(Num(inv, "max", 4)), 2, 4);
    Reply(sid, id, io_.gameUp() ? "accepted" : "starting");
    if (!io_.gameUp()) {
        if (io_.startGame) io_.startGame();
        else note_ = "Start Worms Ultimate Mayhem on your PC. You'll join as soon as it is up.";
    }
    return "ok";
}

// As an accepted invite, but the id came in a link: from anybody, perhaps for the lobby of a stranger (TendLink).
std::string Social::JoinByLink(const json::Value& m) {
    const std::string lobby = LobbyId(Str(m, "lobby", 20));
    if (lobby.empty()) return "bad_request";
    if (!available_) return "no_lobby";
    const bool up = io_.gameUp();
    if (up) {
        ReadLobby();
        if (local_.available) ReadLocal();
    } else {
        lobbyKnown_ = false, state_ = "none";
    }
    if (!available_) return "no_lobby";
    if (state_ == "ingame" || (up && local_.state == "match")) return "in_match";
    if ((InLobby() && lobbyId_ == lobby) || (goal_.kind == Goal::Kind::Join && goal_.lobby == lobby)) return "duplicate";
    if (InLobby() || goal_.kind != Goal::Kind::None || localGoal_.on) return "busy";
    // Another link was given up, but the game is still on its way there: that one is seen to first.
    if (up && link_.until && link_.lobby != lobby && op_.pending && op_.seq == link_.seq) return "busy";
    const uint64_t now = Now();
    while (!linksAt_.empty() && now - linksAt_.front() >= static_cast<uint64_t>(t_.linkWindowMs)) linksAt_.pop_front();
    if (static_cast<int>(linksAt_.size()) >= t_.linksPerWindow || (!linksAt_.empty() && now - linksAt_.back() < static_cast<uint64_t>(t_.linkGapMs))) return "rate";
    linksAt_.push_back(now);
    goal_ = {};
    goal_.kind = Goal::Kind::Join;
    goal_.link = true;
    goal_.lobby = lobby;
    goal_.deadline = now + static_cast<uint64_t>(t_.startMs);
    link_ = {};
    link_.lobby = lobby;
    max_ = 4;   // the link does not say
    if (!up) {
        if (io_.startGame) io_.startGame();
        else note_ = "Start Worms Ultimate Mayhem on your PC. You'll join as soon as it is up.";
    }
    return "ok";
}

std::string Social::LobbyLink() {
    if (io_.appUrl.empty() || goal_.kind != Goal::Kind::None || state_ != "hosting" || LobbyId(lobbyId_) != lobbyId_ || lobbyId_.empty()) return {};
    if (linkFor_ != lobbyId_) {
        linkFor_ = lobbyId_;
        const std::string link = io_.appUrl + (io_.appUrl.back() == '/' ? "" : "/") + "#p=4&l=" + lobbyId_;
        linkJson_ = jm::Obj().Str("link", link).Raw("qr", QrRows(link)).End();
    }
    return linkJson_;
}

std::string Social::Command(const std::string& type, const json::Value& m, const Party& party) {
    if (type == "chat.send") return ChatSend(m);   // says nothing about the lobby
    if (type.rfind("ai.", 0) == 0) return AiCommand(type, m);
    if (type.rfind("presets.", 0) == 0) return PresetsCommand(type, m);
    if (type.rfind("local.", 0) == 0) {
        localNote_.clear();
        return type == "local.start" ? LocalStart(m, party) : type == "local.end" ? LocalEnd(m) : "bad_request";
    }
    if (type == "table.deal") return Deal(m);
    note_.clear();
    if (type == "invites.set") {
        if (Flag(m, "on")) {
            MakeBox();
            on_ = true;
            grantsDirty_ = true;
            grantsAt_ = friendsAt_ = 0;
        } else {
            CancelInvites();
            DropBox();
            on_ = false;
            box_.clear();
            owner_.clear();
            key_ = {};
            grantsDirty_ = false;
            // Blocks stay; the links go.
            friends_.erase(std::remove_if(friends_.begin(), friends_.end(), [](const Friend& f) { return !f.blocked; }), friends_.end());
            cardAt_.clear();
            ChatClear();
        }
        Save();
        return "ok";
    }
    if (type == "friend.set") {
        Friend* f = FindId(static_cast<int>(Num(m, "friend", -1)));
        if (!f) return "no_friend";
        if (m.Get("block")) {
            if (Flag(m, "block")) {
                f->blocked = true;
                f->pub.clear();
                f->box.clear();
                f->send.clear();
                const std::string sid = f->sid;
                sent_.erase(std::remove_if(sent_.begin(), sent_.end(), [&](const Sent& s) { return s.sid == sid; }), sent_.end());
                // What they said at this table goes too.
                const int id = f->id;
                chatItems_.erase(std::remove_if(chatItems_.begin(), chatItems_.end(), [&](const ChatItem& i) { return i.from == id; }), chatItems_.end());
                chatPeers_.erase(sid);
            } else {
                cardAt_.erase(f->sid);
                friends_.erase(friends_.begin() + (f - friends_.data()));
                f = nullptr;
                friendsAt_ = 0;
            }
        }
        if (f && m.Get("mute")) f->mute = Flag(m, "mute");
        grantsDirty_ = on_;
        grantsAt_ = 0;
        Save();
        return "ok";
    }
    if (type == "lobby.host") return Host(static_cast<int>(std::clamp(Num(m, "max", 4), 2.0, 4.0)));
    if (type == "lobby.invite") return Invite(static_cast<int>(Num(m, "friend", -1)));
    if (type == "invite.accept") return Accept(Str(m, "item", 64));
    if (type == "lobby.join") return JoinByLink(m);
    if (type == "lobby.leave") {
        if (goal_.kind != Goal::Kind::None) EndGoal("declined", "");
        CancelInvites();
        if (io_.gameUp()) ReadLobby();
        if (!InLobby()) return "ok";
        const std::string code = LobbyCall("lobby.leave", "{}");
        lobbyAt_ = 0;
        return code;
    }
    if (io_.gameUp()) ReadLobby();
    if (!InLobby()) return "not_hosting";
    if (type == "lobby.ready") {
        // The game has no start button: readying the host starts the match, so only lobby.start may do that.
        if (state_ == "hosting") return "ok";
        readyWant_ = Flag(m, "ready");
        readyUntil_ = Now() + static_cast<uint64_t>(t_.joinMs);
        Ready();
        return readyError_;
    }
    if (type == "lobby.start") {
        if (state_ != "hosting") return "not_hosting";
        if (members_.size() < 2 || !std::all_of(members_.begin(), members_.end(), [](const Member& x) { return x.self || x.ready; }))
            return "not_ready";
        CancelInvites();
        const std::string code = LobbyCall("lobby.start", "{}");
        lobbyAt_ = 0;
        return code;
    }
    return "bad_request";
}

void Social::OnPhone(const std::string& message, const Party& party) {
    json::Value m;
    json::Error e;
    if (message.size() > 4096 || !json::Parse(message, &m, &e) || !m.IsObject()) return;
    const std::string type = Str(m, "type", 32);
    if (type == "sync") {
        Publish(true);
        PublishAi(true);
        PublishPresets(true);
        PublishLocal(true);
        return PublishChat(true);
    }
    if (!Handles(type)) return;
    const std::string id = Str(m, "id", 64);
    if (id.empty()) return;
    if (const auto it = acks_.find(id); it != acks_.end()) return io_.phone(it->second);
    const std::string code = Command(type, m, party);
    const std::string ack = jm::Obj().Str("type", "ack").Str("re", id).Bool("ok", code == "ok" || code == "duplicate").Str("code", code).Str("message", "").End();
    acks_[id] = ack;
    ackOrder_.push_back(id);
    if (ackOrder_.size() > 128) {
        acks_.erase(ackOrder_.front());
        ackOrder_.pop_front();
    }
    Advance();
    if (on_ && grantsDirty_ && Now() >= grantsAt_) PutGrants();
    io_.phone(ack);
    Publish(false);
    PublishAi(false);
    PublishPresets(false);
    PublishLocal(false);
    PublishChat(false);
}

// ---------------------------------------------------------------- the loop
void Social::Tick() {
    const uint64_t now = Now();
    const bool up = io_.gameUp();
    if (up != wasUp_) {
        wasUp_ = up;
        friendsAt_ = lobbyAt_ = 0;
        available_ = true;
        if (!up) {
            lobbyKnown_ = false;
            roster_.clear();
            members_.clear();
            if (state_ == "hosting") CancelInvites();
            state_ = "none";
            if (!goal_.link) link_ = {};
            emptySince_ = 0;   // an empty list from this run of the game says nothing about the next
        }
    }
    TickDrops();
    if (up && on_ && now >= friendsAt_) {
        friendsAt_ = now + static_cast<uint64_t>(t_.friendsMs);
        if (ReadFriends()) {
            std::vector<std::string> due;
            for (const auto& [sid, p] : roster_) {
                if (!p.inGame) continue;
                const Friend* known = Find(sid);
                if (known && (known->blocked || known->Linked())) continue;
                if (cardAt_.count(sid) && now - cardAt_[sid] < static_cast<uint64_t>(t_.cardMs)) continue;
                if (!known && friends_.size() + due.size() >= kMaxFriends) continue;
                due.push_back(sid);
            }
            for (const std::string& sid : due)
                if (!Find(sid)) {
                    Add(sid);
                    grantsDirty_ = true;
                    grantsAt_ = 0;
                    Save();
                }
            if (grantsDirty_ && now >= grantsAt_) PutGrants();
            for (const std::string& sid : due) {
                cardAt_[sid] = now;
                SendCard(*Find(sid), true);
            }
        }
    }
    const bool wanted = phoneHere_ || guestsIn_ || goal_.kind != Goal::Kind::None || InLobby() || !link_.lobby.empty();
    if (up && wanted && available_ && now >= lobbyAt_) {
        lobbyAt_ = now + static_cast<uint64_t>(t_.lobbyMs);
        ReadLobby();
        Advance();
        Ready();
    } else if (!up) {
        Advance();   // only its deadline
    }
    bool open = false;
    for (Sent& s : sent_) {
        const uint64_t age = now - s.at;
        if (Unanswered(s.state) && age >= static_cast<uint64_t>(t_.inviteTtlMs)) s.state = "expired";
        else if (Waiting(s.state) && age >= static_cast<uint64_t>(t_.inviteTtlMs) + static_cast<uint64_t>(t_.startMs)) s.state = "failed";
        open = open || Waiting(s.state);
    }
    if (on_ && open && now >= mailAt_) {
        mailAt_ = now + static_cast<uint64_t>(t_.mailMs);
        ReadReplies();
    }
    if (on_ && grantsDirty_ && now >= grantsAt_) PutGrants();
    ChatTick();
    AiTick();
    LocalTick();
    Publish(false);
    PublishAi(false);
    PublishPresets(false);
    PublishLocal(false);
}

void Social::Publish(bool force) {
    jm::Arr friends, blocked;
    for (const Friend& f : friends_) {
        if (f.blocked) {
            blocked.Raw(jm::Obj().Int("id", f.id).Str("name", f.name).End());
        } else if (f.Linked()) {
            const auto it = roster_.find(f.sid);
            const bool known = it != roster_.end();
            friends.Raw(jm::Obj().Int("id", f.id).Str("name", f.name).Bool("online", known && it->second.online)
                            .Bool("inGame", known && it->second.inGame).Bool("mute", f.mute).Str("hash", HashOf(f.token)).Str("box", f.box)
                            .Str("send", f.send).Str("key", crypto::B64(PairKey(f))).End());
        }
    }
    jm::Obj s;
    s.Str("type", "social").Bool("on", on_);
    if (on_) s.Raw("mail", jm::Obj().Str("box", box_).Str("owner", owner_).End());
    const std::string social = s.Raw("friends", friends.End()).Raw("blocked", blocked.End()).End();
    // The phone may only read the mailbox once the relay knows who may post to it.
    if (force || (social != socialMsg_ && !grantsDirty_)) {
        socialMsg_ = social;
        io_.phone(social);
    }

    jm::Arr members, invites;
    for (const Member& m : members_) members.Raw(jm::Obj().Str("name", m.name).Bool("ready", m.ready).Bool("you", m.self)
                                                     .Bool("host", m.host).End());
    for (const Sent& x : sent_)
        if (const Friend* f = Find(x.sid)) invites.Raw(jm::Obj().Int("friend", f->id).Str("state", x.state).End());
    const std::string state = goal_.kind != Goal::Kind::None ? std::string("starting") : state_;
    jm::Obj l;
    l.Str("type", "lobby").Bool("available", available_).Str("state", state)
        .Bool("host", state_ == "hosting" || (state_ == "joined" && isHost_)).Int("max", max_).Bool("ready", ready_)
        .Raw("members", members.End()).Raw("invites", invites.End()).Str("note", note_).Bool("links", !io_.appUrl.empty());
    if (const std::string link = LobbyLink(); !link.empty()) l.Raw("link", link);
    const std::string lobby = l.End();
    if (force || lobby != lobbyMsg_) {
        lobbyMsg_ = lobby;
        io_.phone(lobby);
    }
}
}  // namespace melange::launcher::phone
