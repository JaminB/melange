// Table talk (docs/phone-protocol.md section 11): quick lines and short text between linked friends at the same table,
// PC to PC over friends.send, sealed with the link's pair key. Kept in memory for the life of one lobby id; the log
// says kinds and counts, never words or names.
#include <algorithm>

#include "launcher/phone/social.h"
#include "tools/json_mini.h"

namespace melange::launcher::phone {
namespace jm = melange::jsonmini;
namespace {
const std::string kChatAad = "melange-chat-v1|";
constexpr size_t kMaxCard = 1000;          // friends.send
constexpr uint64_t kRateMs = 10000;        // at most kRateCount messages from one sender in this long
constexpr size_t kRateCount = 5;
constexpr uint64_t kAnswerGapMs = 5000;    // one answer to a friend's hi in this long
constexpr uint64_t kHiAgainMs = 15000;     // a hi not answered is sent again this much later
constexpr int kHiTries = 4;                // this many times in all (a friend whose Melange has no Table talk)

std::string Str(const json::Value& o, const char* k, size_t max = 512) {
    const json::Value* v = o.Get(k);
    return v && v->IsString() && v->string.size() <= max ? v->string : std::string();
}
bool Flag(const json::Value& o, const char* k) {
    const json::Value* v = o.Get(k);
    return v && v->IsBool() && v->boolean;
}
// A line's id: [a-z0-9-], 1 to 24 characters.
bool LineId(const std::string& l) {
    return !l.empty() && l.size() <= 24 &&
           std::all_of(l.begin(), l.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'; });
}
// One code point of strict UTF-8 at s[*i]; false for anything malformed, overlong, a surrogate or past U+10FFFF.
bool NextCodePoint(const std::string& s, size_t* i, uint32_t* cp) {
    const auto b = [&](size_t k) { return static_cast<unsigned char>(s[k]); };
    const unsigned char c = b(*i);
    size_t len;
    uint32_t v, min;
    if (c < 0x80) len = 1, v = c, min = 0;
    else if ((c & 0xE0) == 0xC0) len = 2, v = c & 0x1F, min = 0x80;
    else if ((c & 0xF0) == 0xE0) len = 3, v = c & 0x0F, min = 0x800;
    else if ((c & 0xF8) == 0xF0) len = 4, v = c & 0x07, min = 0x10000;
    else return false;
    if (*i + len > s.size()) return false;
    for (size_t k = 1; k < len; ++k) {
        if ((b(*i + k) & 0xC0) != 0x80) return false;
        v = (v << 6) | (b(*i + k) & 0x3F);
    }
    if (v < min || v > 0x10FFFF || (v >= 0xD800 && v <= 0xDFFF)) return false;
    *i += len;
    *cp = v;
    return true;
}
}  // namespace

std::string SealChat(std::string_view key, std::string_view iv, const std::string& fromBox, const std::string& toBox, const std::string& json) {
    std::string sealed;
    if (key.size() != 32 || iv.size() != 12 || !crypto::Seal(key, iv, kChatAad + fromBox + "|" + toBox, json, &sealed)) return {};
    return crypto::B64(std::string(iv) + sealed);
}

bool OpenChat(std::string_view key, const std::string& fromBox, const std::string& toBox, const std::string& data, std::string* json) {
    std::string bytes;
    if (key.size() != 32 || !crypto::UnB64(data, &bytes) || bytes.size() < 29) return false;
    return crypto::Open(key, std::string_view(bytes).substr(0, 12), kChatAad + fromBox + "|" + toBox, std::string_view(bytes).substr(12), json);
}

ChatTextIs CleanChatText(const std::string& in, std::string* out) {
    out->clear();
    if (in.size() > 4 * kChatBytes) return ChatTextIs::TooLong;
    size_t chars = 0;
    for (size_t i = 0; i < in.size();) {
        const size_t at = i;
        uint32_t cp;
        if (!NextCodePoint(in, &i, &cp)) return ChatTextIs::Bad;
        if (cp < 0x20 || (cp >= 0x7F && cp <= 0x9F) || (cp >= 0x202A && cp <= 0x202E) || (cp >= 0x2066 && cp <= 0x2069)) continue;
        out->append(in, at, i - at);
    }
    const size_t first = out->find_first_not_of(' ');
    if (first == std::string::npos) {
        out->clear();
        return ChatTextIs::Empty;
    }
    *out = out->substr(first, out->find_last_not_of(' ') - first + 1);
    for (size_t i = 0; i < out->size(); ++chars) {
        uint32_t cp;
        NextCodePoint(*out, &i, &cp);
    }
    if (chars > kChatChars || out->size() > kChatBytes) {
        out->clear();
        return ChatTextIs::TooLong;
    }
    return ChatTextIs::Ok;
}

// The same on every PC at the table, as each lists its own player first: the host 0, then the others in the order of
// their ids.
int Social::Seat(const std::string& sid) const {
    const auto it = std::find_if(members_.begin(), members_.end(), [&](const Member& m) { return m.sid == sid; });
    if (sid.empty() || it == members_.end()) return -1;
    if (it->host) return 0;
    const auto before = [](const std::string& a, const std::string& b) { return a.size() != b.size() ? a.size() < b.size() : a < b; };
    const bool hosted = std::any_of(members_.begin(), members_.end(), [](const Member& m) { return m.host; });
    int seat = hosted ? 1 : 0;
    for (const Member& m : members_)
        if (!m.host && !m.sid.empty() && before(m.sid, sid)) ++seat;
    return seat;
}

// A friend who can hear and be heard here: linked, at this table, and has said hi to it.
bool Social::ChatPeer(const Friend& f) const { return f.Linked() && chatPeers_.count(f.sid) && Seat(f.sid) >= 0; }

bool Social::ChatRate(const std::string& who) {
    const uint64_t now = Now();
    auto& times = chatRate_[who];
    while (!times.empty() && now - times.front() >= kRateMs) times.pop_front();
    // Received ones get one more: packets sent just over 10 s apart can arrive just under.
    if (times.size() >= kRateCount + (who.empty() ? 0 : 1)) return false;
    times.push_back(now);
    return true;
}

void Social::ChatAdd(int from, int seat, const std::string& name, const std::string& k, const std::string& l, const std::string& x) {
    chatItems_.push_back({++chatN_, from, seat, name, k, l, x});
    while (chatItems_.size() > kChatItems) chatItems_.pop_front();
}

void Social::ChatClear() {
    chatLobby_.clear();
    chatTable_.clear();
    chatItems_.clear();
    chatHi_.clear();
    chatHiTries_.clear();
    chatPeers_.clear();
    chatAnswered_.clear();
    chatRate_.clear();
}

bool Social::SendChat(const Friend& f, const char* k, const std::string& l, const std::string& x, bool ack) {
    if (chatSid_.empty()) chatSid_ = crypto::B64(crypto::Random(16));
    jm::Obj p;
    p.Str("sid", chatSid_).UInt("n", ++chatOut_[f.sid]).Str("lobby", lobbyId_).Str("k", k);
    if (!l.empty()) p.Str("l", l);
    if (!x.empty()) p.Str("x", x);
    if (ack) p.Bool("ack", true);
    const std::string d = SealChat(PairKey(f), crypto::Random(12), box_, f.box, p.End());
    const std::string card = jm::Obj().Str("m", "melange-chat").Int("v", 1).Str("box", box_).Str("d", d).End();
    if (d.empty() || card.size() > kMaxCard) return false;
    json::Value r;
    if (io_.game("friends.send", jm::Obj().Str("id", f.sid).Str("data", card).End(), &r) != GameApi::Status::Ok) return false;
    // The game's own refusal (its per-friend rate, not a friend, Steam could not send) comes as a reply too.
    const json::Value* ok = r.IsObject() ? r.Get("ok") : nullptr;
    return !(ok && ok->IsBool() && !ok->boolean);
}

void Social::OnChat(const std::string& from, const json::Value& c) {
    Friend* f = Find(from);
    if (!f || !f->Linked() || Str(c, "box") != f->box || !AtTable() || Seat(from) < 0) return;
    std::string text;
    json::Value m;
    json::Error e;
    if (!OpenChat(PairKey(*f), f->box, box_, Str(c, "d", kMaxCard), &text) || !json::Parse(text, &m, &e) || !m.IsObject()) return;
    const std::string sid = Str(m, "sid", 32), k = Str(m, "k", 8);
    const json::Value* nv = m.Get("n");
    if (Str(m, "lobby", 64) != lobbyId_ || sid.empty() || !nv || !nv->IsNumber() || nv->number < 1 || nv->number > 9e15) return;
    const uint64_t n = static_cast<uint64_t>(nv->number);
    auto& seen = chatIn_[from];
    if (seen.count(sid) && n <= seen[sid]) return;   // a replay
    std::string l, x;
    if (k == "line") {
        l = Str(m, "l", 24);
        if (!LineId(l)) return;
    } else if (k == "text") {
        if (CleanChatText(Str(m, "x", 4 * kChatBytes), &x) != ChatTextIs::Ok) return;
    } else if (k != "hi") {
        return;
    }
    if (k != "hi" && !ChatRate(from)) return;
    if (!seen.count(sid) && seen.size() >= 16)   // the helper restarted many times: forget its oldest run
        seen.erase(std::min_element(seen.begin(), seen.end(), [](const auto& a, const auto& b) { return a.second < b.second; }));
    seen[sid] = n;
    if (!chatPeers_.count(from)) io_.log("chat: a friend at the table has Table talk");
    chatPeers_.insert(from);
    if (k == "hi") {
        const uint64_t now = Now();
        if (!Flag(m, "ack") && (!chatAnswered_.count(from) || now - chatAnswered_[from] >= kAnswerGapMs)) {
            chatAnswered_[from] = now;
            chatHi_[from] = now;
            SendChat(*f, "hi", {}, {}, true);
        }
    } else {
        ChatAdd(f->id, Seat(from), f->name, k, l, x);
    }
    PublishChat(false);
}

std::string Social::ChatSend(const json::Value& m) {
    const std::string k = Str(m, "k", 8);
    std::string l, x;
    if (k == "line") {
        l = Str(m, "l", 24);
        if (!LineId(l)) return "bad_request";
    } else if (k == "text") {
        const ChatTextIs is = CleanChatText(Str(m, "x", 4096), &x);
        if (is == ChatTextIs::TooLong) return "too_long";
        if (is != ChatTextIs::Ok) return "bad_request";
    } else {
        return "bad_request";
    }
    // Said at another table (the phone was away while the player moved on): not said at this one.
    if (const std::string table = Str(m, "table", 64); !table.empty() && table != TableName()) return "moved";
    std::vector<const Friend*> to;
    if (AtTable())
        for (const Friend& f : friends_)
            if (ChatPeer(f)) to.push_back(&f);
    if (to.empty()) return "nobody";
    if (!ChatRate("")) return "rate";
    int sent = 0;
    for (const Friend* f : to) sent += SendChat(*f, k.c_str(), l, x, false);
    if (!sent) return "rate";   // Steam's own limit (4 at once, then one in 2 s), or it could not send
    int self = -1;
    for (const Member& mb : members_)
        if (mb.self) self = Seat(mb.sid);
    ChatAdd(0, self, {}, k, l, x);
    return "ok";
}

// Each time round: a new table starts empty, and each linked friend at it gets one hi.
void Social::ChatTick() {
    if (!on_ || !AtTable()) {
        if (!chatLobby_.empty() || !chatItems_.empty()) ChatClear();
        PublishChat(false);
        return;
    }
    if (chatLobby_ != lobbyId_) {
        ChatClear();
        chatLobby_ = lobbyId_;
        chatTable_ = crypto::B64(crypto::Random(9));
    }
    const uint64_t now = Now();
    for (const Member& mb : members_) {
        if (mb.self || mb.sid.empty() || chatPeers_.count(mb.sid)) continue;
        if (const auto it = chatHi_.find(mb.sid); it != chatHi_.end() && now - it->second < kHiAgainMs) continue;
        if (chatHiTries_[mb.sid] >= kHiTries) continue;
        const Friend* f = Find(mb.sid);
        if (!f || !f->Linked()) continue;
        chatHi_[mb.sid] = now;
        ++chatHiTries_[mb.sid];
        SendChat(*f, "hi", {}, {}, false);
    }
    PublishChat(false);
}

void Social::PublishChat(bool force) {
    int peers = 0;
    if (on_ && AtTable())
        for (const Friend& f : friends_) peers += ChatPeer(f);
    jm::Arr items;
    for (const ChatItem& i : chatItems_) {
        jm::Obj o;
        o.UInt("n", i.n).Int("from", i.from).Int("seat", i.seat).Str("name", i.name).Str("k", i.k);
        if (i.k == "line") o.Str("l", i.l);
        else o.Str("x", i.x);
        items.Raw(o.End());
    }
    const std::string table = TableName();
    const std::string chat = jm::Obj().Str("type", "chat").Str("table", table).Int("peers", peers).Raw("items", items.End()).End();
    if (force || chat != chatMsg_) {
        chatMsg_ = chat;
        io_.phone(chat);
    }
}
}  // namespace melange::launcher::phone
