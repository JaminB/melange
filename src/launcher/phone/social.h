#pragma once
// Playing with friends (docs/phone-protocol.md section 11): the links with Steam friends (cards swapped over the game's
// Steam P2P), the invites through the relay's mailbox, and the lobby on the game side. No sockets and no windows: the
// game, the mailbox and the phone are behind SocialIo, so two of these can be driven against each other. One thread, and
// its calls may block; the helper gives it one of its own.
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "launcher/phone/brain.h"
#include "launcher/phone/crypto.h"
#include "tools/json_read.h"

namespace melange::launcher::phone {

struct SocialIo {
    // lobby.* and friends.*. NoMentat: the game has no such method.
    std::function<GameApi::Status(const char* method, const std::string& params, json::Value* out)> game;
    std::function<bool()> gameUp;   // connected to the game
    // The relay's mailbox: the HTTP status, 0 when it cannot be reached. `method` GET, PUT, POST or DELETE.
    std::function<int(const char* method, const std::string& box, const std::string& bearer, const std::string& body, std::string* reply)> mail;
    std::function<void(const std::string&)> phone;   // one app message
    std::function<void()> startGame;                 // empty: the helper cannot start the game
    std::function<uint64_t()> clock;                 // ms, monotonic
    std::function<void(const std::string&)> log;     // never a name, an id or a secret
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
    int emptyMs = 60000;         // an empty friend list is believed once it has stayed empty this long
};

class Social {
public:
    Social(SocialIo io, std::wstring dataDir, const SocialTimes& times = {});
    static bool Handles(const std::string& type);   // the app messages that are this class's (sync is shared)
    void OnPhone(const std::string& message);
    void OnFriendMessage(const json::Value& d);      // the `friends.msg` channel
    void SetPhoneHere(bool here) { phoneHere_ = here; }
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
    };
    struct Goal {
        enum class Kind { None, Host, Join } kind = Kind::None;
        uint64_t deadline = 0, asked = 0, tried = 0;
        double seq = -1;                     // of the game's operation that was started
        int max = 4;
        std::string lobby, sid, inv;
    };

    void Load();
    void Save();
    void MakeBox();
    Friend* Find(const std::string& sid);
    Friend* FindId(int id);
    Friend& Add(const std::string& sid);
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
    std::string Command(const std::string& type, const json::Value& m);
    std::string Host(int max);
    std::string Invite(int friendId);
    std::string Accept(const std::string& item);
    void Publish(bool force);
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
    bool phoneHere_ = false, wasUp_ = false, grantsDirty_ = false;
    uint64_t friendsAt_ = 0, lobbyAt_ = 0, mailAt_ = 0, grantsAt_ = 0, dropAt_ = 0;
    std::vector<std::pair<std::string, std::string>> drops_;   // boxes (and their owner tokens) still to be deleted at the relay
    std::string socialMsg_, lobbyMsg_;
    std::map<std::string, std::string> acks_;
    std::deque<std::string> ackOrder_;
};

// Forgetting the phone where no helper runs (the launcher): every link goes from friends.bin at once, and the mailbox is
// kept there for the next helper to delete at the relay (nothing is sent from here). True: a box is left to delete.
bool ForgetFriendsOffline(const std::wstring& dataDir);

// The relay's mailbox over WinHTTP. `relayUrl`: wss://host (ws:// on this PC only).
int MailRequest(const std::string& relayUrl, const char* method, const std::string& box, const std::string& bearer,
                const std::string& body, std::string* reply);
}  // namespace melange::launcher::phone
