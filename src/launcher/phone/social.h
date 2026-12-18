#pragma once
// Playing with friends (docs/phone-protocol.md section 11): the links with Steam friends (cards swapped over the game's
// Steam P2P), the invites through the relay's mailbox, and the lobby on the game side. No sockets and no windows: the
// game, the mailbox and the phone are behind SocialIo, so two of these can be driven against each other. One thread, and
// its calls may block; the helper gives it one of its own.
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "launcher/phone/brain.h"
#include "launcher/phone/crypto.h"
#include "tools/json_read.h"

namespace melange::launcher::phone {

struct LocalNews {
    uint64_t matches = 0;
    std::string match;       // "" for none
    bool ours = false;       // started by local.start
    int peopleMax = -1;      // how many phones the game takes in one match; -1: not known yet
};

// The table of a party (section 15): what the owner's phone deals, checked and with the PC's own titles, and what was started.
struct TableCard {
    std::string map, mode;             // titles; "" for a surprise map and the standard kind
    int worms = 4, opponents = 0;
};
struct TableNews {
    enum class Kind { Deal, Match } kind = Kind::Deal;
    std::vector<TableCard> cards;      // Deal: none to three. Match: the one that was started
    int pick = -1;                     // Deal: the card the owner has picked, -1 for none
    std::vector<int> out;              // Deal: the seats that sit the next match out
};

struct SocialIo {
    // lobby.*, local.*, friends.*, mod.landsraad.ai.* and mod.landsraad.presets.*. NoMentat: the game has no such method.
    std::function<GameApi::Status(const char* method, const std::string& params, json::Value* out)> game;
    std::function<bool()> gameUp;   // connected to the game
    // The relay's mailbox: the HTTP status, 0 when it cannot be reached. `method` GET, PUT, POST or DELETE.
    std::function<int(const char* method, const std::string& box, const std::string& bearer, const std::string& body, std::string* reply)> mail;
    std::function<void(const std::string&)> phone;   // one app message
    std::function<void()> startGame;                 // empty: the helper cannot start the game
    std::function<uint64_t()> clock;                 // ms, monotonic
    std::function<void(const std::string&)> log;     // never a name, an id or a secret
    std::string appUrl;                              // the phone app's address, for links to a lobby; empty: no such links
    // Several phones at this PC (section 15); all may be left out. `matches` counts the changes of the match the helper has
    // seen; `local` gets what was read with the count as it was before the read, so old news is known for what it is.
    std::function<uint64_t()> matches;
    std::function<void(const LocalNews&)> local;
    // Whether the game's Mentat knows several phones: -1 not known yet, 0 no, 1 yes.
    std::function<int()> mentat;
    // A start was accepted: its players beside the owner, and the match that was on. Or (started false) it came to nothing.
    std::function<void(bool started, const std::vector<int>& seats, const std::string& over)> players;
    // A `table.deal` that was taken, and what a start is for (just before its `players`). On the social thread, as `players` is.
    std::function<void(const TableNews&)> table;
};

// Who plays a match the owner's phone starts, as the helper found the guests it named. `code`: why it cannot be, or "".
struct Party {
    std::string code;
    std::vector<int> seats;
    std::vector<std::string> names;
};

struct SocialTimes {
    int friendsMs = 10000;       // between reads of the friend list
    int cardMs = 30000;          // between cards to a friend who has not answered
    int cardReplyMs = 5000;      // at most one reply to a friend in this long
    int lobbyMs = 1000;
    int mailMs = 2000;           // while an invite of ours is open
    int inviteTtlMs = 300000;
    int inviteGapMs = 20000;     // one invite to a friend in this long
    int invitesPerHour = 10;
    int startMs = 300000;        // for the game to start and the lobby to be had
    int joinMs = 30000;          // for the game to be in the lobby once asked
    int linkGapMs = 5000;        // one join by a link in this long
    int linksPerWindow = 6;      // ... and so many in linkWindowMs
    int linkWindowMs = 600000;
    int emptyMs = 60000;         // an empty friend list is believed once it has stayed empty this long; nor does a link's lobby wait longer for one
    int aiMs = 1000;             // between reads of Landsraad's AI tab while this player hosts (section 13)
    int aiNoneMs = 5000;         // ... where the game has none
    int aiAskGapMs = 5000;       // one request to the AI in this long
    int aiAsksPerHour = 12;
    int presetsMs = 2000;        // between reads of the host's saved matches (section 13, "Saved matches")
    int presetGapMs = 1000;      // one saved match put in use in this long
    int localOptionsMs = 20000;  // between reads of what a local match can be made of, at the menus (section 14)
};

class Social {
public:
    Social(SocialIo io, std::wstring dataDir, const SocialTimes& times = {});
    static bool Handles(const std::string& type);   // the app messages that are this class's (sync is shared)
    void OnPhone(const std::string& message, const Party& party = {});
    // Guests wait to hear which match is on: local.status is read with the owner's phone away too.
    void SetGuestsPlay(bool on) { guestsPlay_ = on; }
    void MatchChanged() { localAt_ = 0; }
    void OnFriendMessage(const json::Value& d);      // the `friends.msg` channel
    void SetPhoneHere(bool here) { phoneHere_ = here; }
    // The game a local match was waiting for could not be started: why, in words (section 14).
    void StartFailed(const std::string& words) { LocalFailed(words); }
    void Tick();
    void Forget();                                   // the mailbox and every link
    // Only the boxes a Forget could not delete at the relay yet: what a helper with no phone paired still does.
    void TickDrops();
    bool DropsPending() const { return !drops_.empty(); }

private:
    struct Friend {
        std::string sid;                    // the game's id of them
        int id = 0;                         // the phone's
        std::string name;
        std::string pub, box, send;         // theirs; no pub: not linked
        std::string token;                  // made for them alone, for our mailbox
        bool mute = false, blocked = false;
        bool Linked() const { return !blocked && !pub.empty() && !box.empty(); }
    };
    struct Presence {
        std::string name;
        bool online = false, inGame = false;
    };
    struct Sent {                           // an invite of ours
        std::string sid, inv, state;
        uint64_t at = 0;
        bool seen = false;                  // they were in the lobby since they joined
    };
    struct Member {
        std::string name;
        bool ready = false, self = false, host = false;
        std::string sid;                    // the game's id of them; never sent to the phone
    };
    struct ChatItem {                       // Table talk: one line or text at this table
        uint64_t n = 0;
        int from = 0, seat = -1;            // the friend's number, 0 for this player
        std::string name, k, l, x;
    };
    struct Goal {
        enum class Kind { None, Host, Join } kind = Kind::None;
        uint64_t deadline = 0, asked = 0, tried = 0;
        double seq = -1;                     // of the game's operation that was started
        int max = 4;
        std::string lobby, sid, inv;
        bool link = false;                   // Join: by a link to the lobby, so there is nobody to reply to
    };
    // The lobby a link led to, for as long as its host is not known to be a Steam friend. A link may name anybody's.
    struct Link {
        std::string lobby;
        bool leave = false;                  // left as soon as the game is found in it
        double seq = -1;                     // the game's operation that joins it
        uint64_t until = 0;                  // given up: how long the game may still turn up in it; 0: not given up
        uint64_t askedAt = 0;                // in it, and Steam has not said who this player's friends are since then
        bool unknown = false;                // ... and never did: why it is left
    };

    void Load();
    void Save();
    void MakeBox();
    Friend* Find(const std::string& sid);
    Friend* FindId(int id);
    Friend& Add(const std::string& sid);
    // The game's friend list as it is now; false when it cannot be read.
    bool FetchFriends(std::map<std::string, Presence>* out);
    bool ReadFriends();
    void SendCard(const Friend& f, bool want);
    std::string PairKey(const Friend& f) const;
    std::string Seal(const Friend& f, const std::string& payload) const;
    bool Unseal(const Friend& f, const std::string& data, json::Value* out) const;
    int Post(const Friend& f, const std::string& payload, bool ring);
    void Reply(const std::string& sid, const std::string& inv, const char* r);
    void PutGrants();
    void ReadReplies();
    void CancelInvites();
    void DropBox();      // the relay is asked to delete this box; asked again later if it could not be reached
    void RetryDrops();
    void ReadLobby();
    // "ok", or why not. The game answers at once and works on: *seq names the operation in lobby.status.
    std::string LobbyCall(const char* method, const std::string& params, double* seq = nullptr);
    void Advance();
    void Ready();
    void EndGoal(const char* reply, const std::string& note);
    void FailJoin(const std::string& note);
    bool TakenBack(const std::string& sid, const std::string& inv);
    std::string Command(const std::string& type, const json::Value& m, const Party& party);
    std::string Host(int max);
    std::string Invite(int friendId);
    std::string Accept(const std::string& item);
    std::string JoinByLink(const json::Value& m);
    bool TendLink();                         // true: the goal waits
    int HostIsFriend();                      // 1 yes, 0 no, -1 not known yet
    std::string LobbyLink();                 // `link` of the message `lobby`, "" while there is none
    void Publish(bool force);
    // Table talk (social_chat.cpp)
    bool AtTable() const { return (InLobby() || state_ == "ingame") && !lobbyId_.empty(); }
    // The table as the phone knows it: "" when there is none, or until Table talk has started this one.
    std::string TableName() const { return on_ && AtTable() && chatLobby_ == lobbyId_ ? chatTable_ : std::string(); }
    int Seat(const std::string& sid) const;           // the member's place in the lobby's list, -1 when not there
    bool ChatPeer(const Friend& f) const;
    void OnChat(const std::string& from, const json::Value& card);
    std::string ChatSend(const json::Value& m);
    bool SendChat(const Friend& f, const char* k, const std::string& l, const std::string& x, bool ack);
    bool ChatRate(const std::string& who);            // false: over the limit; else counted
    void ChatAdd(int from, int seat, const std::string& name, const std::string& k, const std::string& l, const std::string& x);
    void ChatClear();
    void ChatTick();
    void PublishChat(bool force);
    // Setting up the lobby with AI (social_ai.cpp)
    void AiTick();
    void ReadAi();
    std::string AiCommand(const std::string& type, const json::Value& m);
    void PublishAi(bool force);
    // The host's saved matches from Landsraad (social_ai.cpp)
    void ReadPresets();
    std::string PresetsCommand(const std::string& type, const json::Value& m);
    void PublishPresets(bool force);
    // A local match (social_local.cpp)
    void LocalTick();
    void ForgetEnd();
    void ReadLocal();
    void ReadLocalOptions();
    std::string LocalCall(const char* method, const std::string& params, double* seq);
    void ReadPeople();   // how many phones the game takes, and what it offers when it says
    // What a local match can be made of, from the game's answer or the kept one: cleaned, for the phone and for `offer_`.
    void TakeOptions(const json::Value& v);
    void LoadOptions();
    void KeepOptions();
    std::string Deal(const json::Value& m);
    void TellLocal(uint64_t matches);
    std::string LocalStart(const json::Value& m, const Party& party);
    std::string LocalEnd(const json::Value& m);
    void LocalAdvance();
    void LocalFailed(const std::string& words);
    void PublishLocal(bool force);
    bool InLobby() const { return state_ == "hosting" || state_ == "joined"; }
    uint64_t Now() const { return io_.clock(); }

    SocialIo io_;
    std::wstring dir_;
    SocialTimes t_;

    // Kept in <dir>\friends.bin.
    bool on_ = false;
    std::string box_, owner_;
    crypto::KeyPair key_;
    int nextId_ = 1;
    std::vector<Friend> friends_;
    std::deque<std::string> done_;          // accepted invites, "<sid> <inv>"

    std::map<std::string, Presence> roster_;   // the game's last friend list; not kept
    std::map<std::string, uint64_t> cardAt_, repliedAt_;
    std::map<std::string, std::deque<uint64_t>> invitedAt_;
    std::vector<Sent> sent_;
    std::vector<Member> members_;
    std::string state_ = "none", lobbyId_, note_;
    bool isHost_ = false, ready_ = false, lobbyKnown_ = false, available_ = true;
    bool readyWant_ = false;
    std::string readyError_ = "ok";
    uint64_t readyUntil_ = 0;   // a Ready tap the game was too busy for, asked again until then
    int max_ = 4;
    struct Op {                                // the game's last lobby operation
        double seq = -1;
        bool pending = false;
        std::string error;
    } op_;
    uint64_t emptySince_ = 0;
    Goal goal_;
    Link link_;
    std::deque<uint64_t> linksAt_;             // joins by link that were taken
    std::string linkFor_, linkJson_;           // the lobby that the last link was made for
    bool phoneHere_ = false, wasUp_ = false, grantsDirty_ = false;
    uint64_t friendsAt_ = 0, lobbyAt_ = 0, mailAt_ = 0, grantsAt_ = 0, dropAt_ = 0;
    std::vector<std::pair<std::string, std::string>> drops_;   // boxes (and their owner tokens) still to be deleted at the relay
    std::string socialMsg_, lobbyMsg_;
    std::map<std::string, std::string> acks_;
    std::deque<std::string> ackOrder_;

    // Table talk: memory only, for the life of one lobby id.
    std::string chatSid_;                                         // this run's, in every packet
    std::string chatLobby_;                                       // the table the items belong to
    std::string chatTable_;                                       // its name to the phone: new for each table, random
    std::deque<ChatItem> chatItems_;
    uint64_t chatN_ = 0;                                          // items, through the run
    std::map<std::string, uint64_t> chatOut_;                    // friend -> last packet number sent
    std::map<std::string, std::map<std::string, uint64_t>> chatIn_;   // friend -> their sid -> last number taken
    std::map<std::string, uint64_t> chatHi_;                      // friend -> when our hi was last sent (this table)
    std::map<std::string, int> chatHiTries_;                      // friend -> how many his (this table)
    std::set<std::string> chatPeers_;                             // friends whose packet was taken (this table)
    std::map<std::string, uint64_t> chatAnswered_;                // friend -> when their hi was last answered
    std::map<std::string, std::deque<uint64_t>> chatRate_;       // sender ("" for this player) -> times taken
    std::string chatMsg_;

    // Setting up the lobby with AI: Landsraad's state as last read, ready for the phone; "" for nothing to show.
    std::string ai_, aiMsg_;
    bool aiSetup_ = false;                                        // it only says that Claude is not connected
    uint64_t aiAt_ = 0;
    std::deque<uint64_t> aiAsked_;
    bool landsraad_ = false;                                      // the game answered ai.state: Landsraad is there
    bool presetsOld_ = false;                                     // ... and not presets.state: an older Landsraad
    // The saved matches as last read, ready for the phone ("" for nothing to show); the ids that were sent, true for one
    // that can be played here; the one in use from the phone as "<id>\n<rev>".
    std::string presets_, presetsMsg_, presetUsed_;
    std::map<std::string, bool> presetIds_;
    uint64_t presetsAt_ = 0, presetLast_ = 0;

    // A local match (section 14).
    struct Local {                             // local.status as last read; back to this when the game is gone
        bool known = false, available = true, ours = false, online = false, played = false, pending = false;
        std::string state, match, op, error;
        double seq = -1;
    } local_;
    struct LocalGoal {                         // a start the phone asked for
        bool on = false;
        uint64_t deadline = 0, asked = 0, tried = 0;
        double seq = -1, was = -1;             // the game's operation for it; the last one before it
        std::string params, over;              // over: the match that was on when it was asked for
        int people = 1;
    } localGoal_;
    double localEnd_ = -1;   // the operation that ends a match, while its answer is awaited
    std::string localEndNote_, localEndMatch_;   // why a match did not end, and which: said only while it is on
    std::string localNote_, localMsg_, localOptions_, localOptionsMsg_;
    std::string optionsKept_;                  // what <dir>\options.json holds
    struct Offer {                             // the maps and modes last known, id -> title
        std::map<std::string, std::string> maps, modes;
        int wormsMax = 1;
        bool Known() const { return !maps.empty() || !modes.empty(); }
    } offer_;
    uint64_t localAt_ = 0, localOptionsAt_ = 0, peopleAt_ = 0;
    bool guestsPlay_ = false;
    int peopleMax_ = -1;
    int Seats() const { return peopleMax_ < 0 || !io_.mentat ? peopleMax_ : io_.mentat() < 0 ? -1 : io_.mentat() ? peopleMax_ : 1; }   // how many may play
};

// Forgetting the phone where no helper runs (the launcher): every link goes from friends.bin at once, and the mailbox is
// kept there for the next helper to delete at the relay (nothing is sent from here). True: a box is left to delete.
bool ForgetFriendsOffline(const std::wstring& dataDir);

// Table talk's packet between two PCs (docs/phone-protocol.md section 11): b64(iv || AES-256-GCM), AAD naming the pair.
std::string SealChat(std::string_view key, std::string_view iv, const std::string& fromBox, const std::string& toBox, const std::string& json);
bool OpenChat(std::string_view key, const std::string& fromBox, const std::string& toBox, const std::string& data, std::string* json);
// Text as Table talk carries it: control characters and bidi controls removed, spaces trimmed. Ok, or why not.
enum class ChatTextIs { Ok, Empty, TooLong, Bad };
ChatTextIs CleanChatText(const std::string& in, std::string* out);
// One code point of strict UTF-8 at s[*i]; false for anything malformed, overlong, a surrogate or past U+10FFFF.
bool NextCodePoint(const std::string& s, size_t* i, uint32_t* cp);
// Text to or from the AI as the phone may see it: control characters become spaces, bidi controls and malformed bytes go,
// trimmed and cut at `maxChars` characters. *cut says whether anything was cut off.
std::string CleanWords(const std::string& in, size_t maxChars, bool* cut = nullptr);
constexpr size_t kAiAskChars = 500;
constexpr size_t kChatChars = 120, kChatBytes = 400, kChatItems = 30;

// The relay's mailbox over WinHTTP. `relayUrl`: wss://host (ws:// on this PC only).
int MailRequest(const std::string& relayUrl, const char* method, const std::string& box, const std::string& bearer,
                const std::string& body, std::string* reply);
}  // namespace melange::launcher::phone
