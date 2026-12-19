#include "launcher/phone/helper.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

#include "launcher/phone/brain.h"
#include "launcher/phone/game.h"
#include "launcher/phone/game_thread.h"
#include "launcher/phone/log.h"
#include "launcher/phone/names.h"
#include "launcher/phone/party_chat.h"
#include "launcher/phone/phone_link.h"
#include "launcher/phone/puzzles.h"
#include "launcher/phone/relay.h"
#include "launcher/phone/social.h"
#include "launcher/phone/store.h"
#include "launcher/phone/third_party/qrcodegen.hpp"
#include "launcher/phone/video_share.h"
#include "launcher/util.h"
#include "oasis/standalone/ini_edit.h"
#include "tools/json_mini.h"
#include "tools/json_read.h"

namespace melange::launcher::phone {
namespace jm = melange::jsonmini;
namespace ini = melange::oasis::standalone::ini;
namespace {

uint64_t Now() { return GetTickCount64(); }
// How long a helper with no phone stays to delete a forgotten mailbox at the relay.
constexpr uint64_t kDropsMs = 10 * 60 * 1000;
constexpr size_t kMaxGuests = 3, kNameChars = 16, kMaxCards = 3;
// What guests do costs the others so much at most: a new name, a full answer to `sync`, and what is told and written of them.
constexpr uint64_t kNameGapMs = 2000, kSyncGapMs = 1000, kSeatsGapMs = 400, kGuestsLineMs = 1000, kSaveLaterMs = 2000, kTableGapMs = 500;
// A device the door has had may come back so often; then it counts as a new one, since each time costs a room at the relay.
constexpr int kDoorReturns = 5;
// A turn of somebody who is gone is answered for them, with Mentat's own level for no answer, at most so many times.
constexpr int kGoneTries = 4, kGoneLevel = 1;

struct Event {
    enum class Kind { Relay, Game, GameClosed, Direct, Video, Done, Social, StartGame, Local, Players, Table, Lobby } kind;
    Relay::Event relay{};
    DirectPeer::Event direct{};
    VideoSource::Event video{};
    uint64_t gen = 0;
    uint64_t link = 0;      // the phone it is about, 0: none
    std::string channel;
    json::Value data;
    LocalNews local{};
    bool started = false;   // Players; Lobby: in one
    std::vector<int> seats{};
    TableNews table{};
};

// Each phone's events are counted by themselves: one that floods the helper loses its own oldest, never another's.
class Queue {
public:
    void Push(Event e) {
        {
            std::lock_guard lk(mx_);
            size_t& n = waiting_[e.link];
            if (n >= 1024) {
                const auto old = std::find_if(q_.begin(), q_.end(), [&](const Event& x) { return x.link == e.link; });
                if (old != q_.end()) q_.erase(old), --n;
            }
            ++n;
            q_.push_back(std::move(e));
        }
        cv_.notify_one();
    }
    bool Pop(Event* out, int ms) {
        std::unique_lock lk(mx_);
        if (!cv_.wait_for(lk, std::chrono::milliseconds(ms), [this] { return !q_.empty(); })) return false;
        *out = std::move(q_.front());
        q_.pop_front();
        if (const auto it = waiting_.find(out->link); it != waiting_.end() && !--it->second) waiting_.erase(it);
        return true;
    }

private:
    std::mutex mx_;
    std::condition_variable cv_;
    std::deque<Event> q_;
    std::map<uint64_t, size_t> waiting_;
};

std::string QrJson(const std::string& text) {
    try {
        const qrcodegen::QrCode qr = qrcodegen::QrCode::encodeText(text.c_str(), qrcodegen::QrCode::Ecc::MEDIUM);
        jm::Arr rows;
        for (int y = 0; y < qr.getSize(); ++y) {
            std::string row;
            for (int x = 0; x < qr.getSize(); ++x) row += qr.getModule(x, y) ? '1' : '0';
            rows.Str(row);
        }
        return rows.End();
    } catch (const std::exception&) {
        return "[]";
    }
}

// Friends and lobbies (section 11) on a thread of their own: their calls to the game and the relay may block.
class SocialThread {
public:
    SocialThread(SocialIo io, std::wstring dataDir, const SocialTimes& times, int tickMs)
        : thread_([this, io = std::move(io), dataDir = std::move(dataDir), times, tickMs] { Loop(io, dataDir, times, tickMs); }) {}
    ~SocialThread() { Stop(); }
    void Post(std::function<void(Social&)> f) {
        {
            std::lock_guard lk(mx_);
            if (q_.size() < 256) q_.push_back(std::move(f));
        }
        cv_.notify_one();
    }
    void SetActive(bool on) { active_ = on; }   // a phone is paired
    // Mailboxes a Forget could not delete at the relay yet (friends.bin keeps them): they are tried with no phone too.
    bool DropsPending() const { return drops_; }
    void Stop() {
        {
            std::lock_guard lk(mx_);
            stop_ = true;
        }
        cv_.notify_all();
        if (thread_.joinable()) thread_.join();
    }

private:
    void Loop(const SocialIo& io, const std::wstring& dataDir, const SocialTimes& times, int tickMs) {
        Social social(io, dataDir, times);
        drops_ = social.DropsPending();
        for (;;) {
            std::deque<std::function<void(Social&)>> work;
            bool stop;
            {
                std::unique_lock lk(mx_);
                cv_.wait_for(lk, std::chrono::milliseconds(tickMs), [this] { return stop_ || !q_.empty(); });
                work.swap(q_);
                stop = stop_;
            }
            for (auto& f : work) f(social);   // what was posted before Stop still runs (Forget)
            drops_ = social.DropsPending();
            if (stop) return;
            if (active_) social.Tick();
            else social.TickDrops();
            drops_ = social.DropsPending();
        }
    }
    std::mutex mx_;
    std::condition_variable cv_;
    std::deque<std::function<void(Social&)>> q_;
    bool stop_ = false;
    std::atomic<bool> active_{false}, drops_{false};
    std::thread thread_;   // last: it uses the rest
};

class Helper {
    // One phone: the owner's, a guest's, or the one an open invite waits for (section 15).
    struct Phone {
        uint64_t id = 0;         // of this run; names its events
        bool guest = false;
        bool waiting = false;    // at the door: holds no seat, and hears nothing but `guest`, `ack` and `pong`
        bool gone = false;       // removed: nothing it says counts any more
        bool fed = false;        // a guest that came in knows how the game stands
        int seat = 0;            // a guest's number, 0 until it is in
        int number = 0;          // "Player <number>" while it has no name: the same for as long as it is in
        std::string name, told;  // told: the last `guest` message
        std::string label;       // what it is called everywhere, like nobody else (Label)
        std::unique_ptr<Brain> brain;
        std::unique_ptr<PhoneLink> link;
        uint64_t until = 0;      // being revoked: given up then, 0: never
        uint64_t namedAt = 0, syncedAt = 0;   // a guest's last new name and last full answer to `sync`
        bool syncDue = false;
        uint64_t awayAt = 0;     // waiting: not connected since
        uint64_t since = 0;      // waiting: at the door since
        std::string labelled;    // the name that `label` was made for
        bool ready = false;      // what a guest said at the table (section 15): shown, and nothing else
        int wish = -1;           // the card they would like, of the deal that is on the table
        std::string tableTold;   // the last `table`
        uint64_t tableAt = 0;
        std::string chatTold;    // the last `chat` of the party
        std::shared_ptr<int> alive = std::make_shared<int>(0);   // the game thread's answers for a brain that has gone are dropped
    };

public:
    explicit Helper(const HelperConfig& c)
        : cfg_(c), video_(cfg_, [this](uint64_t gen, uint64_t link, VideoSource::Event ev) {
              Event e{Event::Kind::Video};
              e.gen = gen;
              e.link = link;
              e.video = std::move(ev);
              queue_.Push(std::move(e));
          }) {
        puzzles_.Load(c.puzzles);
        owner_ = NewPhone(Role::Owner);
        Brain& brain = *owner_->brain;
        if (c.pc) {
            uint32_t rev = 0;
            const std::string r = crypto::Random(4);
            for (char b : r) rev = rev << 8 | static_cast<unsigned char>(b);
            power_ = std::make_unique<Power>(*c.pc, c.powerTimes, &Now, rev & 0x3fffffff);
            brain.SetGameCommand([this](bool restart, double rev) {
                const std::string code = power_->Command(restart, rev);
                Log(std::string(restart ? "the phone asked to restart the game: " : "the phone asked to start the game: ") + code);
                powerNext_ = 0;   // told at the next turn of the loop
                return code;
            });
        }

        SocialIo io;
        io.game = [this](const char* method, const std::string& params, json::Value* out) { return game_.Social(method, params, out); };
        io.gameUp = [this] { return game_.Connected(); };
        io.mail = [url = c.relayUrl](const char* method, const std::string& box, const std::string& bearer, const std::string& body, std::string* reply) {
            return MailRequest(url, method, box, bearer, body, reply);
        };
        io.phone = [this](const std::string& m) {
            Event e{Event::Kind::Social};
            e.channel = m;
            queue_.Push(std::move(e));
        };
        if (c.startGame || c.pc) io.startGame = [this] { queue_.Push(Event{Event::Kind::StartGame}); };
        io.appUrl = c.appUrl;
        io.clock = &Now;
        io.log = [](const std::string& m) { Log(m); };
        io.matches = [this] { return matches_.load(); };
        io.mentat = [this] { return mentat_.load(); };
        io.local = [this](const LocalNews& n) {
            Event e{Event::Kind::Local};
            e.local = n;
            queue_.Push(std::move(e));
        };
        io.players = [this](bool started, const std::vector<int>& seats, const std::string& over) {
            Event e{Event::Kind::Players};
            e.started = started;
            e.seats = seats;
            e.channel = over;
            queue_.Push(std::move(e));
        };
        io.table = [this](const TableNews& n) {
            Event e{Event::Kind::Table};
            e.table = n;
            queue_.Push(std::move(e));
        };
        io.lobby = [this](bool in) {
            Event e{Event::Kind::Lobby};
            e.started = in;
            queue_.Push(std::move(e));
        };
        social_ = std::make_unique<SocialThread>(std::move(io), c.dataDir, c.social, c.tickMs);
    }

    int Run(const std::atomic<bool>& stop, HANDLE quit) {
        MakeDirs(cfg_.dataDir);
        SetLogDir(cfg_.dataDir);
        Log("phone helper starting for " + Narrow(cfg_.gameDir) + ", " + std::to_string(puzzles_.Size()) + " puzzle(s)");
        have_ = LoadKeys(cfg_.dataDir, &Own().keys);
        if (Paired()) {
            cfg_.autostart(true);
            Own().OwnJoin();   // a phone paired by an older helper still has the link's
            Own().Start();
            StartGuests();
        } else {
            DeleteGuests(cfg_.dataDir);   // nobody's
        }
        const uint64_t started = Now();
        uint64_t slow = 0;
        while (!stop && WaitForSingleObject(quit, 0) != WAIT_OBJECT_0) {
            Event e;
            for (int n = 0; n < 256 && queue_.Pop(&e, n ? 0 : cfg_.tickMs); ++n) Handle(e);
            gameThread_.Drain();
            const std::string cmd = TakeRequest(cfg_.dataDir);
            if (cmd == "forget") return Forget();
            if (cmd == "pair") StartPairing();
            const uint64_t now = Now();
            if (Own().CodeOpen() && now >= Own().CodeExpires()) {
                EndPairing();
                GiveBackJoin(true);
            }
            if (invite_ && now >= invite_->link->CodeExpires()) {
                Log("a guest's code ran out");
                EndInvite();
            }
            Each([now](Phone& p) { p.link->Tick(now); });
            TendDoor(now);
            video_.Tend(now);
            Reap(now);
            TendPower(now);
            TendSocial();
            // A mailbox still to delete keeps a helper with no phone for a while; autostart tries again at the next login.
            const bool dropping = social_->DropsPending() && now - started < kDropsMs;
            if (!Paired() && !Own().CodeOpen() && now - started > 3000 && !justPaired_ && !dropping) break;   // nothing to do
            const bool due = now >= slow;
            if (due) {
                slow = now + 1000;
                TendGame(now);
            }
            Each([due](Phone& p) {
                if (due || p.brain->PollWanted()) p.brain->Poll();
                p.brain->PumpIcons();
            });
            UpdateProblem(now);
            if (const int knows = owner_->brain->Several(); knows != mentat_) {
                mentat_ = knows;
                ApplySeats();
            }
            TendSeats(now);
            TendGone(now);
            if (saveAt_ && now >= saveAt_ && !StoreGuests()) Log("could not save the guests");
            WriteStatus(false);
        }
        if (saveAt_ && !StoreGuests()) Log("could not save the guests");
        EndInvite();
        Settle(1500);   // a guest who has just left, or a code nobody used
        StopLinks();
        game_.Disconnect();   // first: it wakes a call the social thread is in
        social_->Stop();
        EndPairing();   // a code that was on the screen is not left in status.json
        GiveBackJoin(false);   // the next start lets the phone paired before in again
        // No phone ever paired (the code ran out, or was closed): nothing to keep Oasis on for, and no button to forget.
        if (!Paired()) RestoreOasis(cfg_.dataDir);
        if (!Paired() && dropsSeen_) cfg_.autostart(social_->DropsPending());
        running_ = false;
        WriteStatus(true);
        Log("phone helper exits");
        return 0;
    }

private:
    PhoneLink& Own() const { return *owner_->link; }
    bool Paired() const { return have_ && !Own().keys.device.empty(); }

    // ---------------------------------------------------------------- the phones

    std::unique_ptr<Phone> NewPhone(Role role) {
        const bool guest = role != Role::Owner;
        auto made = std::make_unique<Phone>();
        Phone* p = made.get();
        p->id = ++lastPhone_;
        p->guest = guest;
        p->waiting = role == Role::Waiting;
        p->since = Now();
        p->brain = std::make_unique<Brain>(shared_, puzzles_, [this, p](const std::string& m) {
            if (p->waiting && m.rfind(R"({"type":"ack")", 0) != 0 && m.rfind(R"({"type":"pong")", 0) != 0) return;
            if (p->seat && p->told.empty()) SendGuest(*p, true);   // a guest hears first that it is one
            p->link->Send(m);
        }, &Now, guest);
        p->brain->SetAtDoor(role == Role::Waiting || role == Role::Door);
        p->brain->SetDirectOffered(static_cast<bool>(cfg_.direct));
        p->brain->SetVideoOffered(cfg_.direct && cfg_.video);
        p->brain->SetExecutor([this, alive = std::weak_ptr<int>(p->alive)](Brain::Work w, bool command) {
            gameThread_.Submit([this, alive, w = std::move(w), asked = shared_.Ask()]() -> std::function<void()> {
                shared_.For(asked);
                return [alive, done = w()] {
                    if (done && !alive.expired()) done();
                };
            }, command);
        });
        // The relay tells a phone that is not looking (protocol section 1).
        p->brain->SetNotify([p] { return p->link->Notify(); });
        p->brain->SetSeatCommand([this, p](const std::string& type, const json::Value& m) {
            return p->guest ? GuestCommand(*p, type, m) : OwnerCommand(type, m);
        });
        p->brain->SetChatCommand([this, p](const json::Value& m) { return ChatCommand(*p, m); });
        PhoneLink::Hooks h;
        h.relayEvent = [this, id = p->id](uint64_t gen, Relay::Event ev) {
            Event e{Event::Kind::Relay};
            e.gen = gen;
            e.link = id;
            e.relay = std::move(ev);
            queue_.Push(std::move(e));
        };
        h.directEvent = [this, id = p->id](uint64_t gen, DirectPeer::Event ev) {
            Event e{Event::Kind::Direct};
            e.gen = gen;
            e.link = id;
            e.direct = std::move(ev);
            queue_.Push(std::move(e));
        };
        h.hello = [p] { p->told.clear(), p->chatTold.clear(); };   // `guest` comes first again
        h.app = [this, p](const std::string& m) { OnApp(*p, m); };
        h.video = [this, p](bool on) {
            if (!p->gone && !p->waiting) video_.Want(p->id, *p->link, p->guest, on);
        };
        h.keyframe = [this, p] { video_.Keyframe(p->id); };
        h.bitrate = [this, p](int kbps) { video_.Bitrate(p->id, kbps); };
        h.dropping = [this, p] { video_.Leave(p->id); };
        h.paired = [this, p](const std::string& was) {
            if (p->guest) GuestPaired(*p);
            else OwnerPaired(was);
        };
        h.knock = [this](const std::string& device, uint64_t gen) { OnKnock(device, gen); };
        h.save = [this, p] {
            const bool kept = !p->guest ? SaveKeys(cfg_.dataDir, Own().keys) : !p->seat || p->gone || StoreGuests();
            if (!kept) Log("could not save the phone's join token");
        };
        p->link = std::make_unique<PhoneLink>(cfg_, role, std::move(h));
        return made;
    }

    // The phones that are in, the owner's first, and the one a code waits for. Nobody at the door.
    template <class F>
    void Each(F f) {
        f(*owner_);
        for (size_t i = 0; i < guests_.size(); ++i)
            if (!guests_[i]->gone) f(*guests_[i]);
        if (invite_) f(*invite_);
    }
    // ... and the door, whoever waits at it, and whoever is on the way out.
    std::vector<Phone*> All() const {
        std::vector<Phone*> out{owner_.get()};
        for (const auto* list : {&guests_, &waiting_, &leaving_})
            for (const auto& p : *list) out.push_back(p.get());
        if (invite_) out.push_back(invite_.get());
        if (door_) out.push_back(door_.get());
        return out;
    }
    Phone* FindPhone(uint64_t id) const {
        for (Phone* p : All())
            if (p->id == id) return p;
        return nullptr;
    }
    Phone* FindSeat(int seat) const {
        for (const auto& p : guests_)
            if (!p->gone && p->seat == seat) return p.get();
        return nullptr;
    }
    Phone* FindWaiting(int seat) const {
        for (const auto& p : waiting_)
            if (!p->gone && p->seat == seat) return p.get();
        return nullptr;
    }
    size_t GuestCount() const {
        return static_cast<size_t>(std::count_if(guests_.begin(), guests_.end(), [](const auto& p) { return !p->gone; }));
    }
    void StopLinks() {
        for (Phone* p : All()) {
            p->link->DropDirect(false);
            p->link->Halt();   // all of them first: with no internet each may take its while
        }
        for (Phone* p : All()) p->link->Stop();
    }

    // ---------------------------------------------------------------- guests (protocol section 15)

    void StartGuests() {
        if (!LoadGuests(cfg_.dataDir, Own().keys, &kept_)) {
            kept_ = {};
            DeleteGuests(cfg_.dataDir);
            return;
        }
        for (const Guest& g : kept_.list) {
            auto p = NewPhone(Role::Guest);
            p->seat = g.seat;
            p->number = g.number;
            TakeName(*p, g);
            p->link->keys = g.keys;
            guests_.push_back(std::move(p));
        }
        for (const Guest& g : kept_.door.waiting) {
            auto p = NewPhone(Role::Waiting);
            p->seat = g.seat;
            TakeName(*p, g);
            p->link->keys = g.keys;
            waiting_.push_back(std::move(p));
        }
        Label();
        if (kept_.door.Open()) StartDoor();
        for (const auto* list : {&guests_, &waiting_})   // of the devices it has had, those it still knows
            for (const auto& p : *list) doorHad_[crypto::Sha256(p->link->keys.device)] = 1;
        for (const auto& p : waiting_) p->link->Start();
        for (const Revoked& r : kept_.revoked) {   // the relay was out of reach when they went
            auto p = NewPhone(Role::Guest);
            p->gone = true;
            p->link->keys.room = r.room;
            p->link->keys.host = r.host;
            Revoke(std::move(p), true);
        }
        for (const auto& p : guests_) {
            p->link->OwnJoin();
            p->link->Start();
        }
    }

    bool StoreGuests() {
        saveAt_ = 0;
        kept_.list.clear();
        for (const auto& p : guests_)
            if (!p->gone) kept_.list.push_back({p->seat, p->number, p->name, p->link->keys, p->label});
        kept_.door.waiting.clear();
        for (const auto& p : waiting_)
            if (!p->gone) kept_.door.waiting.push_back({p->seat, 0, p->name, p->link->keys, p->label});
        return SaveGuests(cfg_.dataDir, Own().keys, kept_);
    }

    std::string OwnerCommand(const std::string& type, const json::Value& m) {
        seatsNow_ = true;   // what it changes is told at once
        if (type == "seat.invite") {
            if (GuestCount() >= kMaxGuests) return "full";
            if (!CanSeat()) return "old_game";
            EndInvite();
            auto p = NewPhone(Role::Guest);
            if (!RoomKeys(&p->link->keys)) return "failed";
            p->link->keys.helper = Own().keys.helper;   // one PC, one key
            p->link->OpenCode(cfg_.inviteMs);
            inviteUnix_ = UnixMs() + static_cast<uint64_t>(cfg_.inviteMs);
            p->link->Start();
            inviteQr_ = QrJson(p->link->Code());
            invite_ = std::move(p);
            Log("a code for a guest was made");
            return "ok";
        }
        if (type == "seat.cancel") {
            EndInvite();
            return "ok";
        }
        if (type == "seat.remove") {
            const int seat = SeatOf(m.Get("seat"));
            if (Phone* at = FindWaiting(seat)) {
                Log("the owner's phone sent somebody away from the door");
                kept_.door.no.push_back(crypto::Sha256(at->link->keys.device));
                SendAway(*at, "no");
                return "ok";
            }
            Phone* p = FindSeat(seat);
            if (!p) return "bad_seat";
            Log("the owner's phone removed a guest");
            Remove(*p);
            return "ok";
        }
        if (type == "seat.door") {
            const json::Value* open = m.Get("open");
            return !open || !open->IsBool() ? "bad_request" : open->boolean ? OpenDoor() : CloseDoor("");
        }
        if (type == "seat.admit") return Admit(m);
        return "bad_request";
    }
    bool RoomKeys(Keys* out) const { return cfg_.newKeys ? cfg_.newKeys(out) : NewKeys(out); }
    static int SeatOf(const json::Value* s) { return s && s->IsInteger() && s->number >= 1 && s->number <= kMaxSeat ? static_cast<int>(s->number) : 0; }

    std::string GuestCommand(Phone& p, const std::string& type, const json::Value& m) {
        if (type == "seat.name") {
            const json::Value* n = m.Get("name");
            const std::string name = n && n->IsString() ? names::Clean(n->string, kNameChars) : std::string();
            if (name.empty()) return "bad_request";
            if (name != p.name) {
                const uint64_t now = Now();
                if (p.namedAt && now - p.namedAt < kNameGapMs) return "too_soon";
                p.namedAt = now;
                p.name = name;
                Label();
                ApplySeats();
                if (!saveAt_) saveAt_ = now + kSaveLaterMs;
            }
            return "ok";
        }
        if (type == "seat.leave") {
            Log("a guest left");
            Remove(p);
            return "ok";   // sent before the link goes (Reap)
        }
        // At the table: kept to be shown. The owner starts what the owner picks.
        if (type == "seat.wish") {
            const json::Value *card = m.Get("card"), *n = m.Get("n");
            if (!card || !card->IsInteger() || card->number < -1 || card->number >= static_cast<double>(kMaxCards) || !n || !n->IsInteger()) return "bad_request";
            if (n->number != static_cast<double>(dealN_)) return "changed";
            if (card->number >= static_cast<double>(deal_.cards.size())) return "bad_request";
            p.wish = static_cast<int>(card->number);
            return "ok";
        }
        if (type == "seat.ready") {
            const json::Value* ready = m.Get("ready");
            if (!ready || !ready->IsBool()) return "bad_request";
            p.ready = ready->boolean;
            return "ok";
        }
        return "not_allowed";
    }

    // At once nobody to the game, the disk and the other phones; the room is revoked at the next turn of the loop (Reap).
    void Remove(Phone& p, bool store = true) {
        if (p.gone) return;
        p.link->DropDirect(true);
        p.gone = true;
        for (auto* seats : {&kept_.players, &kept_.waiting}) std::replace(seats->begin(), seats->end(), p.seat, 0);   // the others keep their places
        if (kept_.revoked.size() >= kMaxRevoked) kept_.revoked.erase(kept_.revoked.begin());
        kept_.revoked.push_back({p.link->keys.room, p.link->keys.host});   // until the relay has been told (Reap)
        Label();
        ApplySeats();
        if (store && !StoreGuests()) Log("could not save that a guest has gone");
    }

    // An invite that was not used, or may not be any more: nothing of it is kept, and its link opens nothing.
    void EndInvite() {
        inviteQr_.clear();
        if (!invite_) return;
        invite_->link->CloseCode();
        invite_->gone = true;
        Revoke(std::move(invite_), false);
    }

    // ---------------------------------------------------------------- a party's door (protocol section 15)

    // Puts the door of kept_.door up.
    void StartDoor() {
        const Door& d = kept_.door;
        const uint64_t unixNow = UnixMs();
        doorRest_ = d.rest > unixNow ? Now() + std::min<uint64_t>(d.rest - unixNow, cfg_.doorRestMs) : 0;
        doorUntil_ = Now() + (d.until > unixNow ? std::min<uint64_t>(d.until - unixNow, kDoorMs) : 0);
        doorHad_.clear();
        knock_ = {};
        door_ = NewPhone(Role::Door);
        door_->link->keys = d.keys;
        door_->link->OpenDoor(d.secret, doorUntil_);
        doorQr_ = QrJson(door_->link->Code());
        door_->link->Start();
    }

    std::string OpenDoor() {
        doorClosed_.clear();
        if (door_) return "ok";
        if (!CanSeat()) return "old_game";
        Door d;
        d.secret = crypto::Random(16);
        if (d.secret.empty() || !RoomKeys(&d.keys)) return "failed";
        d.keys.helper = Own().keys.helper;   // one PC, one key
        d.until = UnixMs() + cfg_.doorMs;
        kept_.door = std::move(d);
        StartDoor();
        if (!StoreGuests()) Log("could not save a party's door");
        Log("a party's door was opened");
        return "ok";
    }

    // `why`: "tries" or "time" when it closes by itself.
    std::string CloseDoor(const std::string& why) {
        doorClosed_ = why;
        if (!door_) return "ok";
        Log("a party's door was closed" + (why.empty() ? why : ": " + why));
        for (const auto& p : waiting_) SendAway(*p, "closed", false);
        door_->link->CloseCode();
        Remove(*door_, false);
        Revoke(std::move(door_), true);
        kept_.door = {};
        doorQr_.clear();
        doorHad_.clear();
        knock_ = {};
        if (!StoreGuests()) Log("could not save that a party's door is closed");
        return "ok";
    }

    // One who waits hears why it is over, if they are there to hear it.
    void SendAway(Phone& p, const char* over, bool store = true) {
        if (p.gone) return;
        SendGuest(p, true, over);
        Remove(p, store);
    }

    // In the match that is on or being started. While it is not known who plays it, whoever played the last one.
    bool Plays(const Phone& p) const {
        auto in = [&](const std::vector<int>& seats) { return std::find(seats.begin(), seats.end(), p.seat) != seats.end(); };
        return PlaceOf(p) > 0 || (kept_.starting && in(kept_.waiting)) || (owner_->brain->InMatch() && !NewsFresh() && in(kept_.players));
    }
    bool MakesRoom(const Phone& p) const { return !p.gone && !p.link->Here() && !Plays(p); }

    // A phone has said hello at the door. Where it is to go is told once that room is there (TendDoor).
    void OnKnock(const std::string& device, uint64_t gen) {
        knock_ = {};
        if (!door_) return;
        auto refuse = [&](const char* code, uint64_t rest = 0) {
            jm::Obj o;
            o.Str("type", "door").Bool("ok", false).Str("code", code);
            if (rest) o.UInt("rest", rest);
            door_->link->Answer(gen, o.End());
        };
        auto answerFor = [&](const Phone& p) { knock_ = {gen, p.id, Now() + static_cast<uint64_t>(cfg_.doorClaimMs)}; };
        const std::string hash = crypto::Sha256(device);
        if (std::find(kept_.door.no.begin(), kept_.door.no.end(), hash) != kept_.door.no.end()) return refuse("no");
        for (const auto* list : {&guests_, &waiting_})
            for (const auto& p : *list)
                if (!p->gone && p->link->keys.device == device) return answerFor(*p);
        if (GuestCount() >= kMaxGuests && std::none_of(guests_.begin(), guests_.end(), [this](const auto& p) { return MakesRoom(*p); }))
            return refuse("full");
        // Three at the door: who has waited longest goes, if that is long enough to have been seen and not let in.
        Phone* longest = nullptr;
        size_t waits = 0;
        for (const auto& p : waiting_)
            if (!p->gone && (++waits, !longest || p->since < longest->since)) longest = p.get();
        if (waits < kMaxAtDoor) longest = nullptr;
        else if (Now() - longest->since < static_cast<uint64_t>(cfg_.doorWaitMs)) return refuse("full");

        // One visitor with ever new keys must not shut the door for the others: it rests in between, and closes late.
        const auto had = doorHad_.find(hash);
        const bool fresh = had == doorHad_.end() || had->second > kDoorReturns;
        if (fresh && kept_.door.knocks >= cfg_.doorKnocksMax) {
            CloseDoor("tries");
            return;
        }
        if (fresh && Resting()) return refuse("full", RestLeft());
        Keys keys;
        const std::string join = PairedJoin(Own().keys.helper, device);
        if (join.empty() || !RoomKeys(&keys)) return;   // no answer: it asks again
        ++doorHad_[hash];
        if (fresh) {
            const int n = ++kept_.door.knocks;
            if (n >= cfg_.doorKnocks && n < cfg_.doorKnocksMax && (n - cfg_.doorKnocks) % cfg_.doorKnocksMore == 0) {
                kept_.door.rest = UnixMs() + cfg_.doorRestMs;
                doorRest_ = Now() + cfg_.doorRestMs;
                Log("many phones at a party's door: nobody new for a while");
            }
        }
        if (longest) {
            Log("somebody who waited long at the door makes room");
            SendAway(*longest, "later", false);
        }
        keys.helper = Own().keys.helper;
        keys.device = device;
        keys.join = join;   // its own from the start: no link was ever made for this room
        auto p = NewPhone(Role::Waiting);
        p->link->keys = std::move(keys);
        p->seat = NextSeat();
        p->link->Start();
        waiting_.push_back(std::move(p));
        Label();
        if (!StoreGuests()) Log("could not save who is at the door");
        Log("somebody is at the door");
        answerFor(*waiting_.back());
    }

    bool Resting() const { return door_ && Now() < doorRest_; }
    uint64_t RestLeft() const { return Resting() ? (doorRest_ - Now() + 999) / 1000 : 0; }   // s

    void TendDoor(uint64_t now) {
        // By the PC's clock, and by the time that has really gone by.
        if (door_ && (UnixMs() >= kept_.door.until || now >= doorUntil_)) CloseDoor("time");
        if (door_) door_->link->Tick(now);
        if (door_ && knock_.phone) {
            const Phone* p = FindPhone(knock_.phone);
            const bool here = p && !p->gone;
            if (!here || p->link->RelayUp() || now >= knock_.until) {
                if (here)
                    door_->link->Answer(knock_.gen, jm::Obj().Str("type", "door").Bool("ok", true).Str("r", crypto::B64(p->link->keys.room)).Bool("wait", p->waiting).End());
                knock_ = {};
            }
        }
        for (const auto& p : waiting_) {
            if (p->gone) continue;
            p->link->Tick(now);
            if (p->link->Here()) {
                p->awayAt = 0;
                if (p->syncDue && now - p->syncedAt >= kSyncGapMs) SyncGuest(*p, now);
                SendGuest(*p, false);
            } else if (!p->awayAt) {
                p->awayAt = now;
            } else if (now - p->awayAt >= static_cast<uint64_t>(cfg_.doorAwayMs)) {
                Log("somebody at the door has been away for long");
                Remove(*p);
            }
        }
    }

    // Everything is checked first: one makes room and one comes in, or nothing happens.
    std::string Admit(const json::Value& m) {
        const json::Value* s = m.Get("seat");
        const json::Value* i = m.Get("instead");
        const json::Value* label = m.Get("label");
        if (!s || !s->IsInteger() || (i && !i->IsNull() && !i->IsInteger()) || (label && !label->IsString())) return "bad_request";
        Phone* p = FindWaiting(SeatOf(s));
        if (!p) return "bad_seat";
        if (label && label->string != p->label) return "changed";   // not who the owner saw
        if (GuestCount() >= kMaxGuests) {
            Phone* makesRoom = FindSeat(SeatOf(i));
            if (!makesRoom || !MakesRoom(*makesRoom)) return "full";
            Remove(*makesRoom, false);
        }
        const auto at = std::find_if(waiting_.begin(), waiting_.end(), [p](const auto& x) { return x.get() == p; });
        guests_.push_back(std::move(*at));
        waiting_.erase(at);
        p->waiting = p->syncDue = false;
        p->link->SetRole(Role::Guest);
        p->brain->SetAtDoor(false);
        p->told.clear();   // `guest` comes first, then all that a guest is told (TendSeats)
        Label();
        ApplySeats();
        if (GuestCount() >= kMaxGuests) EndInvite();
        if (!StoreGuests()) Log("could not save a guest");
        Log("a guest was let in");
        return "ok";
    }

    void RemoveGuests() {
        EndInvite();
        CloseDoor("");
        ClearTable();
        for (const auto& p : guests_) Remove(*p);
        Guests none;
        none.revoked = std::move(kept_.revoked);
        none.match = std::move(kept_.match), none.players = std::move(kept_.players);   // nobody's now, for as long as it is on (TendGone)
        kept_ = std::move(none);
        if (!StoreGuests()) Log("could not save that the guests have gone");
    }

    // The relay is told first, as for a forgotten phone: whoever held the token hears bad_token. `wasIn`: a phone knows its way
    // in, so this is tried until it is done, by the next helper too. An unused code has shown its token to nobody for long.
    void Revoke(std::unique_ptr<Phone> p, bool wasIn) {
        p->link->DropDirect(false);
        p->until = wasIn ? 0 : Now() + 10000;
        p->link->NewJoin(false);
        leaving_.push_back(std::move(p));
    }

    void Reap(uint64_t now) {
        for (auto* list : {&guests_, &waiting_})
            for (size_t i = 0; i < list->size();) {
                if (!(*list)[i]->gone) {
                    ++i;
                    continue;
                }
                std::unique_ptr<Phone> p = std::move((*list)[i]);
                list->erase(list->begin() + static_cast<std::ptrdiff_t>(i));
                Revoke(std::move(p), true);
            }
        bool told = false;
        std::erase_if(leaving_, [&](const auto& p) {
            const std::string& error = p->link->RelayError();
            const bool done = p->link->RelayUp() || error == "bad_token" || error == "no_room";   // (the room is not this PC's any more)
            if (done) told |= std::erase_if(kept_.revoked, [&](const Revoked& r) { return r.room == p->link->keys.room; }) > 0;
            return done || (p->until && now >= p->until);
        });
        if (told && !StoreGuests()) Log("could not save that a guest's room is closed");
    }

    // Waits for what is being revoked, for so long at most: an unreachable relay is not waited for.
    void Settle(int ms) {
        const uint64_t until = Now() + static_cast<uint64_t>(ms);
        Reap(Now());
        Event e;
        while (!leaving_.empty() && Now() < until) {
            if (queue_.Pop(&e, 50)) Handle(e);
            Reap(Now());
        }
    }

    // (The answer to its hello goes out after this: nothing is sent to it from here.)
    void GuestPaired(Phone& p) {
        if (&p != invite_.get() || GuestCount() >= kMaxGuests) {
            p.gone = true;
            return;
        }
        for (const auto& w : waiting_)   // who was at the door and scans the code comes in this way
            if (w->link->keys.device == p.link->keys.device) Remove(*w, false);
        p.seat = NextSeat();
        guests_.push_back(std::move(invite_));
        Label();
        ApplySeats();
        inviteQr_.clear();
        if (!StoreGuests()) Log("could not save a guest");
        Log("a guest came in");
    }

    int NextSeat() {   // a number comes round again only after all the others
        while (FindSeat(kept_.next) || FindWaiting(kept_.next)) kept_.next = kept_.next % kMaxSeat + 1;
        return std::exchange(kept_.next, kept_.next % kMaxSeat + 1);
    }

    // False with a game that is up and too old.
    bool CanSeat() const { return !game_.Connected() || (news_.peopleMax != 1 && !owner_->brain->MentatTooOld()); }

    // local.status is known to be about the match that is on once it was read after the last change that was seen.
    bool NewsFresh() const { return news_.matches == matches_ && owner_->brain->InMatch(); }
    bool PlanOn() const { return NewsFresh() && !kept_.match.empty() && news_.match == kept_.match; }
    int PlaceOf(const Phone& p) const {   // among the phone teams; -1: not playing
        if (!p.guest) return 0;
        if (!PlanOn() || !p.seat || p.gone || owner_->brain->MentatTooOld()) return -1;
        const auto it = std::find(kept_.players.begin(), kept_.players.end(), p.seat);
        return it == kept_.players.end() ? -1 : 1 + static_cast<int>(it - kept_.players.begin());
    }
    // Everybody's label: the name they gave, or "Player N", and no two that look alike. Whoever has one keeps it: another who
    // takes the same name later, at the door or in, gets a number after it.
    void Label() {
        for (const auto& p : guests_)
            if (!p->gone) NumberOf(*p);
        for (const auto* list : {&guests_, &waiting_})
            for (const auto& p : *list) {
                if (p->gone || (!p->name.empty() && !p->label.empty() && p->labelled == p->name)) continue;
                p->labelled = p->name;
                if (p->name.empty()) {
                    p->label = p->waiting ? std::string() : "Player " + std::to_string(p->number);   // nobody may ask for that one
                    continue;
                }
                std::vector<std::string> taken;
                for (const auto* others : {&guests_, &waiting_})
                    for (const auto& x : *others)
                        if (!x->gone && x != p && !x->label.empty()) taken.push_back(x->label);
                p->label = names::Distinct(p->name, kNameChars, taken);
            }
        // Whoever comes, goes or is called otherwise passes here.
        std::vector<PartyChat::Person> people{{owner_->id, Own().keys.device, {}}};
        for (const auto& p : guests_)
            if (!p->gone) people.push_back({p->id, p->link->keys.device, p->label});
        chat_.People(people);
    }
    static void TakeName(Phone& p, const Guest& g) {
        p.name = names::Clean(g.name, kNameChars);
        if (p.name.empty() || p.name != g.name) return;
        p.label = names::Clean(g.label, kNameChars);
        p.labelled = p.name;
    }
    int NumberOf(Phone& p) {
        for (int n = 2; !p.number; ++n)
            if (std::none_of(guests_.begin(), guests_.end(), [n](const auto& x) { return !x->gone && x->number == n; })) p.number = n;
        return p.number;
    }
    // What the phones are told the teams of the match are called. The owner's phone gives no name of its own, and a team nobody
    // plays any more has the game's.
    std::vector<std::string> Names() const {
        std::vector<std::string> out;
        if (!PlanOn() || kept_.players.empty()) return out;
        out.emplace_back();
        for (const int seat : kept_.players) {
            const Phone* p = seat ? FindSeat(seat) : nullptr;
            out.push_back(p ? p->label : std::string());
        }
        return out;
    }
    void ApplySeats() {
        const std::vector<std::string> names = Names();
        owner_->brain->SetNames(names);
        for (const auto& p : guests_) p->brain->SetNames(names);
        for (const auto& p : guests_) {
            const int place = owner_->brain->InMatch() && !NewsFresh() ? Brain::kUnknown : PlaceOf(*p);
            p->brain->SetSeat(place, place < 0 ? 1 : 1 + static_cast<int>(kept_.players.size()), kept_.match);
        }
    }

    void OnNews(const LocalNews& n) {
        news_ = n;
        // Another match is on: what was said about the next one is done with.
        if (NewsFresh() && !n.match.empty() && n.match != tableMatch_) {
            tableMatch_ = n.match;
            for (const auto& p : guests_) p->ready = false, p->wish = -1;
        }
        // The match that was asked for is on.
        if (kept_.starting && NewsFresh() && n.ours && !n.match.empty() && n.match != kept_.over) {
            kept_.starting = false;
            startUntil_ = 0;
            kept_.match = n.match;
            kept_.players = std::move(kept_.waiting);
            kept_.waiting.clear();
            kept_.over.clear();
            if (!StoreGuests()) Log("could not save who plays");
        }
        ApplySeats();
    }

    void OnPlayers(bool started, const std::vector<int>& seats, const std::string& over) {
        // The table says "starting" for as long as the start may take, and no longer if nothing is ever heard of its match.
        startUntil_ = started ? Now() + static_cast<uint64_t>(cfg_.social.startMs) + static_cast<uint64_t>(cfg_.social.joinMs) : 0;
        if (!started && !kept_.starting) return;
        kept_.starting = started;
        kept_.waiting = seats;
        kept_.over = over;
        for (int& s : kept_.waiting)
            if (!FindSeat(s)) s = 0;   // gone in the meantime
        if (!StoreGuests()) Log("could not save who plays");
    }

    // The guests a local.start names, as they are now.
    Party PartyOf(const json::Value& m) const {
        Party out;
        const json::Value* list = m.Get("guests");
        if (!list || list->IsNull()) return out;
        if (!list->IsArray() || list->items.size() > kMaxGuests) {
            out.code = "bad_request";
            return out;
        }
        for (const json::Value& s : list->items) {
            const int seat = s.IsInteger() && s.number >= 1 && s.number <= kMaxSeat ? static_cast<int>(s.number) : 0;
            const Phone* p = seat ? FindSeat(seat) : nullptr;
            if (!seat || std::find(out.seats.begin(), out.seats.end(), seat) != out.seats.end()) out.code = "bad_request";
            else if ((!p || !p->link->Here()) && out.code.empty()) out.code = "bad_seat";
            out.seats.push_back(seat);
            out.names.push_back(p ? p->name : std::string());
        }
        if (out.code.empty() && !out.seats.empty() && !CanSeat()) out.code = "old_game";
        return out;
    }

    void SendSeats(bool force) {
        if (!Paired()) return;
        jm::Arr list;
        for (const auto& p : guests_)
            if (!p->gone)
                list.Raw(jm::Obj().Int("seat", p->seat).Str("name", p->name).Str("label", p->label).Bool("online", p->link->Here()).Bool("playing", PlaceOf(*p) > 0)
                             .Bool("ready", p->ready).Int("wish", p->wish).End());
        std::string msg = jm::Obj().Str("type", "seats").Bool("doors", true).Bool("can", CanSeat()).Int("max", static_cast<long long>(kMaxGuests)).Raw("list", list.End()).End();
        jm::Arr knocks;
        for (const auto& p : waiting_)
            if (!p->gone) knocks.Raw(jm::Obj().Int("seat", p->seat).Str("name", p->name).Str("label", p->label).Bool("online", p->link->Here()).End());
        const std::string atDoor = knocks.End();
        // (The time left is not news.)
        const std::string key = msg + (invite_ ? invite_->link->Code() : std::string()) + "\n" + (door_ ? door_->link->Code() + atDoor + (Resting() ? "rest" : "") : doorClosed_);
        if (!force && key == seatsTold_) return;
        seatsTold_ = key;
        seatsAt_ = Now();
        if (invite_) {
            const uint64_t now = Now(), end = invite_->link->CodeExpires();
            msg.pop_back();
            msg += ",\"code\":" + jm::Obj().Str("link", invite_->link->Code()).Raw("qr", inviteQr_).UInt("msLeft", end > now ? end - now : 0).End() + "}";
        }
        if (door_ || !doorClosed_.empty()) {
            const uint64_t now = Now();
            jm::Obj party;
            if (door_) {
                party.Str("link", door_->link->Code()).Raw("qr", doorQr_).UInt("msLeft", doorUntil_ > now ? doorUntil_ - now : 0);
                if (Resting()) party.UInt("rest", RestLeft());
                party.Raw("knocks", atDoor);
            } else {
                party.Str("closed", doorClosed_);
            }
            msg.pop_back();
            msg += ",\"party\":" + party.End() + "}";
        }
        Own().Send(msg);
    }

    // `over`: the last word to one who waits.
    void SendGuest(Phone& p, bool force, const std::string& over = {}) {
        std::string msg = jm::Obj().Str("type", "guest").Int("seat", p.seat).Str("name", p.name).Str("label", p.label).Bool("playing", PlaceOf(p) > 0)
                                    .Bool("match", !p.waiting && owner_->brain->InMatch()).End();
        if (p.waiting) {
            msg.pop_back();
            msg += ",\"waiting\":true" + (over.empty() ? over : ",\"over\":\"" + over + "\"") + "}";
        }
        if (!force && msg == p.told) return;
        p.told = msg;
        p.link->Send(msg);
    }

    // ---------------------------------------------------------------- the table (protocol section 15)

    // What the owner's phone has dealt, or what a start is for: checked by the social thread, with the PC's titles.
    void OnTable(const TableNews& n) {
        if (n.kind == TableNews::Kind::Match) {
            starting_ = n.cards.empty() ? TableCard{} : n.cards.front();
            return;
        }
        // The computer's teams follow from who is there: another number of them makes no other cards, and the wishes stay.
        const bool same = std::equal(n.cards.begin(), n.cards.end(), deal_.cards.begin(), deal_.cards.end(), [](const TableCard& a, const TableCard& b) {
            return a.map == b.map && a.mode == b.mode && a.worms == b.worms;
        });
        deal_ = n;
        if (same) return;
        ++dealN_;
        for (const auto& p : guests_) p->wish = -1;
    }
    void ClearTable() {
        deal_ = {};
        ++dealN_;
        startUntil_ = 0;
    }
    bool Starting() const { return startUntil_ && Now() < startUntil_; }

    // In the match that is being started or on, else in the next one if it were started now.
    bool AtTable(const Phone& p) const {
        if (Starting()) return std::find(kept_.waiting.begin(), kept_.waiting.end(), p.seat) != kept_.waiting.end();
        if (owner_->brain->InMatch()) return Plays(p);
        return p.link->Here() && std::find(deal_.out.begin(), deal_.out.end(), p.seat) == deal_.out.end();
    }

    // Built of these fields alone, for a guest who is in: nothing else of the owner's may ever be in it.
    void SendTable(Phone& p, uint64_t now) {
        if (p.gone || p.waiting || !p.link->Here() || (p.tableAt && now - p.tableAt < kTableGapMs)) return;
        auto card = [](const TableCard& c) { return jm::Obj().Str("map", c.map).Str("mode", c.mode).Int("worms", c.worms).Int("opponents", c.opponents).End(); };
        auto person = [](const std::string& label, bool host, bool you, bool online, bool ready, bool plays, int wish) {
            return jm::Obj().Str("label", label).Bool("host", host).Bool("you", you).Bool("online", online).Bool("ready", ready).Bool("plays", plays).Int("wish", wish).End();
        };
        jm::Arr people, deal;
        people.Raw(person("", true, false, Own().Here(), false, true, -1));
        for (const auto& g : guests_)
            if (!g->gone) people.Raw(person(g->label, false, g.get() == &p, g->link->Here(), g->ready, AtTable(*g), g->wish));
        for (const TableCard& c : deal_.cards) deal.Raw(card(c));
        jm::Obj o;
        o.Str("type", "table").Raw("people", people.End()).Int("max", static_cast<long long>(kMaxGuests) + 1).Int("n", dealN_).Raw("deal", deal.End()).Int("pick", deal_.pick)
            .Str("state", Starting() ? "starting" : "open");
        if (Starting()) o.Raw("match", card(starting_));
        if (door_) o.Raw("party", jm::Obj().Str("link", door_->link->Code()).Raw("qr", doorQr_).End());
        std::string msg = o.End();
        if (msg == p.tableTold) return;
        p.tableAt = now;
        p.link->Send(msg);
        p.tableTold = std::move(msg);
    }

    // ---------------------------------------------------------------- the party's chat (protocol section 15)

    // One chat at a time: with the game in a lobby the owner has that one, and the party's waits.
    bool ChatOn() const { return chat_.On() && !inLobby_; }

    std::string ChatCommand(Phone& p, const json::Value& m) {
        if (p.gone || p.waiting) return "not_allowed";
        const json::Value* table = m.Get("table");
        // The owner has another chat as well: what does not say for which it is, or is for one that is not on, is not said.
        if (!p.guest && (!ChatOn() || !table || !table->IsString() || table->string.empty())) return "moved";
        return ChatOn() ? chat_.Send(p.id, m, Now()) : "nobody";
    }
    void SendChat(Phone& p) {
        if (p.gone || p.waiting || !p.link->Here()) return;
        std::string msg = ChatOn() ? chat_.Message(p.id) : ChatMessage({}, 0, {});
        if (msg == p.chatTold) return;
        p.link->Send(msg);
        p.chatTold = std::move(msg);
    }
    // The owner's phone has the party's chat, or the one of the social thread again.
    void OwnerChat() {
        if (ChatOn()) {
            ownerHasParty_ = true;
            SendChat(*owner_);
        } else if (std::exchange(ownerHasParty_, false)) {
            owner_->chatTold.clear();
            Own().Send(lobbyChat_.empty() ? ChatMessage({}, 0, {}) : lobbyChat_);
        }
    }

    // Who plays which team of the match that is on, for the marks in the chat. The places in it are kept when somebody goes.
    void TellTeams() {
        std::optional<std::map<uint64_t, int>> out;
        if (NewsFresh()) {
            const std::vector<int> teams = owner_->brain->PhoneTeams(PlanOn() ? 1 + kept_.players.size() : 1);
            if (!teams.empty()) {
                out.emplace();
                (*out)[owner_->id] = teams[0];
                for (const auto& p : guests_)
                    if (const int place = PlaceOf(*p); place > 0 && place < static_cast<int>(teams.size())) (*out)[p->id] = teams[static_cast<size_t>(place)];
            }
        }
        chat_.Teams(std::move(out));
    }

    // Mentat waits long for the phone of a team whose person was removed or left: its turns are answered here, at once. A phone
    // that is only away keeps its time.
    void TendGone(uint64_t now) {
        if (kept_.players.empty()) return;
        Brain& brain = *owner_->brain;
        // With no guest left these places are all the file is kept for.
        if (GuestCount() == 0 && lastState_.IsObject() && (!brain.InMatch() || (NewsFresh() && !news_.match.empty() && news_.match != kept_.match))) {
            kept_.match.clear();
            kept_.players.clear();
            if (!StoreGuests()) Log("could not save that a match is over");
            return;
        }
        const Brain::Asked& asked = brain.AskedNow();
        if (asked.turn.empty() || !PlanOn() || brain.MentatTooOld()) return;
        const std::vector<int> teams = brain.PhoneTeams(1 + kept_.players.size());
        const size_t place = static_cast<size_t>(std::find(teams.begin(), teams.end(), asked.team) - teams.begin());
        if (place < 1 || place >= teams.size() || place > kept_.players.size() || kept_.players[place - 1] != 0) return;
        if (gone_.turn != asked.turn) gone_ = {asked.turn};
        if (gone_.over || gone_.out || now < gone_.next) return;
        gone_.out = true;
        const bool last = ++gone_.tries >= kGoneTries;
        gameThread_.Submit([this, turn = asked.turn, team = asked.team, last]() -> std::function<void()> {
            // Whatever they ordered, for this turn or ahead, must not be played: an order that names nothing takes its place.
            GameApi::Command c = shared_.Order(turn, "null", "null", "null", {}, true, {}, std::to_string(team));
            const bool clear = c.status == GameApi::Status::Ok && (c.ok || c.code == "duplicate");
            if (clear || last) c = shared_.Answer(turn, kGoneLevel);
            const bool done = c.status == GameApi::Status::Ok && (c.ok || c.code == "duplicate");
            return [this, turn, done, last] {
                if (gone_.turn != turn) return;
                gone_.out = false;
                gone_.over = done || last;
                gone_.next = Now() + static_cast<uint64_t>(cfg_.goneAgainMs);
                if (gone_.over) Log(done ? "a turn of somebody who is gone was passed on" : "the game did not take the turn of somebody who is gone");
            };
        }, true);
    }

    void TendSeats(uint64_t now) {
        TellTeams();
        OwnerChat();
        if (std::exchange(seatsNow_, false) || now - seatsAt_ >= kSeatsGapMs) SendSeats(false);
        for (size_t i = 0; i < guests_.size(); ++i) {
            Phone& p = *guests_[i];
            if (p.gone) continue;
            if (p.syncDue && now - p.syncedAt >= kSyncGapMs) SyncGuest(p, now);
            SendGuest(p, false);
            SendTable(p, now);
            SendChat(p);
            if (p.fed) continue;
            p.fed = true;
            p.brain->SetProblem(problem_);
            p.brain->SetConnected(game_.Connected());
            if (lastState_.IsObject()) p.brain->OnGameState(lastState_);
        }
    }

    // ---------------------------------------------------------------- the owner's phone

    int Forget() {
        Own().DropDirect(false);
        RemoveGuests();
        // The relay is told first, so the forgotten phone is turned away there (it hears bad_token) instead of
        // waiting in the room for a PC that no longer knows it. Best effort: an unreachable relay is not waited for.
        if (Paired() && Own().Running()) {
            Own().CloseCode();
            Own().NewJoin(true);
            const uint64_t until = Now() + 4000;
            Reap(Now());
            Event e;
            while ((!Own().RelayUp() || !leaving_.empty()) && Now() < until) {
                if (queue_.Pop(&e, 50)) Handle(e);
                Reap(Now());
            }
        }
        StopLinks();
        game_.Disconnect();
        social_->Post([](Social& s) { s.Forget(); });
        social_->Stop();
        const bool dropsLeft = social_->DropsPending();   // the relay out of reach: deleted by the next helper
        DeleteGuests(cfg_.dataDir);
        DeleteKeys(cfg_.dataDir);
        RestoreOasis(cfg_.dataDir);
        have_ = false;
        Own().keys = {};
        oldJoin_.clear();
        EndPairing();
        Own().ResetChannel();
        cfg_.autostart(dropsLeft);
        running_ = false;
        justPaired_ = false;
        WriteStatus(true);
        Log("the phone was forgotten");
        return 0;
    }

    void StartPairing() {
        justPaired_ = false;
        pairError_.clear();
        // The repository's placeholder addresses (.invalid never resolves): nothing to connect to, so nothing is changed.
        if (cfg_.appUrl.find(".invalid") != std::string::npos || cfg_.relayUrl.find(".invalid") != std::string::npos) {
            pairError_ = "This copy of Melange isn't set up for phones yet. Update Melange, then try again.";
            return;
        }
        bool changed = false;
        std::string why;
        if (!EnableOasis(cfg_.gameDir, cfg_.dataDir, &changed, &why)) {
            pairError_ = why;
            return;
        }
        if (changed && cfg_.gameRunning()) restartNeeded_ = true;
        if (!have_) {
            if (!NewKeys(&Own().keys) || !SaveKeys(cfg_.dataDir, Own().keys)) {
                pairError_ = "Melange couldn't save the phone's keys on this PC. Restart the PC and try again.";
                return;
            }
            have_ = true;
        }
        EndInvite();   // the phone that shows it is shut out for now
        // "Connect a different phone": the phone paired now must not keep getting into the room (and knocking the
        // new one off as the newer socket), so its join token is revoked before the code is shown. It is kept, and given
        // back if the code is not used (GiveBackJoin).
        if (Paired()) {
            Own().SettleJoin();   // what is given back is the phone's own J, not the last link's
            if (oldJoin_.empty()) oldJoin_ = Own().keys.join;
            Own().DropDirect(false);   // nor keep its direct channel: it is let back only if the code goes unused
            Own().NewJoin(true);
        } else if (!Own().Running()) {
            Own().Start();
        }
        Own().OpenCode(cfg_.pairingMs);
        expiresUnix_ = UnixMs() + static_cast<uint64_t>(cfg_.pairingMs);
        qr_ = QrJson(Own().Code());
        Log("a pairing code was made");
    }

    void EndPairing() {
        Own().CloseCode();
        qr_.clear();
    }

    // A code for a different phone ended unused (it ran out, or the helper quit): the phone paired before is still the
    // paired one, so its join token is the room's again. restart: tell the relay now.
    void GiveBackJoin(bool restart) {
        if (oldJoin_.empty() || !Paired()) return;
        Own().keys.join = std::move(oldJoin_);
        oldJoin_.clear();
        if (!SaveKeys(cfg_.dataDir, Own().keys)) Log("could not save the join token given back");
        if (restart) Own().Start();
        Log("the code was not used: the paired phone is let in again");
    }

    void OwnerPaired(const std::string& was) {
        // Another phone: the old one holds the mailbox and the friends' keys, so both start over (section 11), and its
        // guests go with it (section 15). So does a phone paired where none was: one forgotten without this helper may
        // have left them behind.
        if (was != Own().keys.device) {
            social_->Post([](Social& s) { s.Forget(); });
            RemoveGuests();
        }
        oldJoin_.clear();   // the code was used: its join token is the room's now
        if (!SaveKeys(cfg_.dataDir, Own().keys)) Log("could not save the paired phone");
        EndPairing();
        justPaired_ = true;
        pairError_.clear();
        cfg_.autostart(true);
        Log("a phone was paired");
    }

    void TendSocial() {
        social_->SetActive(Paired());
        dropsSeen_ |= social_->DropsPending();
        const bool here = Own().Here();
        if (here != socialHere_) {
            socialHere_ = here;
            social_->Post([here](Social& s) { s.SetPhoneHere(here); });
        }
        if (const bool in = GuestCount() > 0; in != guestsIn_) {
            guestsIn_ = in;
            social_->Post([in](Social& s) { s.SetGuestsIn(in); });
        }
        const bool play = (GuestCount() > 0 || !kept_.players.empty()) && owner_->brain->InMatch();
        if (play != guestsPlay_) {
            guestsPlay_ = play;
            social_->Post([play](Social& s) { s.SetGuestsPlay(play); });
        }
    }

    // ---------------------------------------------------------------- what comes in

    void SyncGuest(Phone& p, uint64_t now) {
        p.syncDue = false;
        p.syncedAt = now;
        SendGuest(p, true);   // first: it says whose screens the app shows
        p.tableTold.clear();
        SendTable(p, now);    // or a moment later (TendSeats)
        p.chatTold.clear();
        SendChat(p);
        if (!p.waiting) p.brain->OnPhone(R"({"type":"sync"})");
    }

    // An app message. A guest's goes to its own turn logic and nowhere else, which takes only what a guest may send; the
    // owner's is the turn logic's, or the friends' and the local match's (sections 11, 13 and 14). `sync` is both's.
    void OnApp(Phone& p, const std::string& message) {
        if (p.gone) return;
        json::Value m;
        json::Error e;
        const json::Value* t = json::Parse(message, &m, &e) && m.IsObject() ? m.Get("type") : nullptr;
        const std::string type = t && t->IsString() ? t->string : std::string();
        if (p.guest) {
            if (type != "sync") return p.brain->OnPhone(message);
            // All there is to show goes out once a second at most: one answer for however many asked meanwhile (TendSeats).
            const uint64_t now = Now();
            if (p.syncedAt && now - p.syncedAt < kSyncGapMs) p.syncDue = true;
            else SyncGuest(p, now);
            return;
        }
        if (type == "chat.send") {
            const json::Value* table = m.Get("table");
            const std::string name = table && table->IsString() ? table->string : std::string();
            // By its name alone: a party's never gets to the social thread, which would send it to Steam.
            if (name.empty() ? chat_.On() : chat_.Named(name)) return p.brain->OnPhone(message);
        }
        if (type == "sync") p.chatTold.clear();
        if (Social::Handles(type) || type == "sync")
            social_->Post([message, party = type == "local.start" ? PartyOf(m) : Party{}](Social& s) { s.OnPhone(message, party); });
        if (!Social::Handles(type)) p.brain->OnPhone(message);
        if (type == "sync") SendSeats(true);
    }

    void Handle(const Event& e) {
        switch (e.kind) {
            case Event::Kind::Relay:
                if (Phone* p = FindPhone(e.link)) {
                    // Of a phone on its way out only whether the relay has been told counts.
                    if (p->gone && e.relay.kind == Relay::Event::Kind::Frame) break;
                    p->link->OnRelay(e.gen, e.relay);
                }
                break;
            case Event::Kind::Direct:
                if (Phone* p = FindPhone(e.link); p && !p->gone) p->link->OnDirect(e.gen, e.direct);
                break;
            case Event::Kind::Video:
                video_.OnEvent(e.gen, e.link, e.video);
                break;
            case Event::Kind::Game:
                if (e.gen != game_.Generation()) break;
                if (e.channel == "state") OnGameState(e.data);
                else if (e.channel == "mod.mentat.remote") Each([&](Phone& p) { p.brain->OnRemoteEvent(e.data); });
                else if (e.channel == "entities") Each([&](Phone& p) { p.brain->OnEntities(e.data); });
                else if (e.channel == "explosions") Each([&](Phone& p) { p.brain->OnExplosions(e.data); });
                else if (e.channel == "friends.msg") social_->Post([d = e.data](Social& s) { s.OnFriendMessage(d); });
                break;
            case Event::Kind::GameClosed:
                if (e.gen != game_.Generation()) break;
                game_.Disconnect();
                SetConnected(false);
                break;
            case Event::Kind::Social:
                if (e.channel.rfind(R"({"type":"chat",)", 0) == 0) {
                    lobbyChat_ = e.channel;
                    if (ChatOn()) break;   // the party's is the one the phone has
                }
                Own().Send(e.channel);
                break;
            case Event::Kind::Lobby:
                inLobby_ = e.started;
                OwnerChat();   // before anything of the other one
                break;
            case Event::Kind::Local:
                OnNews(e.local);
                break;
            case Event::Kind::Players:
                OnPlayers(e.started, e.seats, e.channel);
                break;
            case Event::Kind::Table:
                OnTable(e.table);
                break;
            case Event::Kind::StartGame:
                Log("starting the game for a lobby");
                if (cfg_.startGame) cfg_.startGame();
                else if (power_) {
                    const std::string code = power_->Start();
                    Log("start for a lobby or a match: " + code);
                    powerNext_ = 0;
                    if (code == "too_soon")
                        social_->Post([](Social& s) { s.StartFailed("The game was started or closed only just now. Wait half a minute, then try again."); });
                    else startWanted_ = true;
                }
                break;
            case Event::Kind::Done:
                break;   // only to wake the loop
        }
    }

    void OnGameState(const json::Value& s) {
        lastState_ = s;
        owner_->brain->OnGameState(s);
        video_.AllowGuests(owner_->brain->LocalMatch());
        MatchSeen();   // before a guest hears of another match: whoever played the last one does not play this one yet
        for (const auto& p : guests_)
            if (!p->gone) p->brain->OnGameState(s);
    }

    void MatchSeen() {
        const long long serial = owner_->brain->MatchSerial();
        if (serial == serial_) return;
        serial_ = serial;
        ++matches_;
        gone_ = {};   // the next game's turns may have the same names
        ApplySeats();
        social_->Post([](Social& s) { s.MatchChanged(); });
    }

    void SetConnected(bool on) {
        if (!on) {
            lastState_ = {};
            news_.peopleMax = -1;   // the next game may be newer
            mentat_ = -1;
        }
        Each([on](Phone& p) { p.brain->SetConnected(on); });
        video_.AllowGuests(owner_->brain->LocalMatch());
        MatchSeen();
    }

    void TendPower(uint64_t now) {
        if (!power_ || !Paired() || now < powerNext_) return;
        powerNext_ = now + static_cast<uint64_t>(cfg_.powerTimes.probeMs);
        Brain& brain = *owner_->brain;
        power_->Tick({game_.Connected(), brain.InMatch(), brain.Online(), brain.Demo()});
        brain.SetGameMessage(power_->Message());
        if (startWanted_ && !power_->Busy()) {   // the start a lobby or a match waits for is over
            startWanted_ = false;
            if (!power_->Failure().empty()) social_->Post([w = power_->Failure()](Social& s) { s.StartFailed(w); });
        }
    }

    void TendGame(uint64_t now) {
        const bool running = cfg_.gameRunning();
        if (!running) {
            runningSince_ = 0;
            restartNeeded_ = false;
        } else if (!runningSince_) {
            runningSince_ = now;
        }
        if (game_.Connected()) {
            restartNeeded_ = false;
            return;
        }
        SetConnected(false);
        if (!Paired() && !Own().CodeOpen()) return;
        // Keep Oasis on: a repair or an update may have put a fresh Melange.ini there.
        bool changed = false;
        std::string why;
        iniError_ = EnableOasis(cfg_.gameDir, cfg_.dataDir, &changed, &why) ? std::string() : why;
        if (changed && running) restartNeeded_ = true;
        OasisGame::Sink sink;
        sink.event = [this](uint64_t gen, const std::string& ch, const json::Value& d) {
            Event e{Event::Kind::Game};
            e.gen = gen;
            e.channel = ch;
            e.data = d;
            queue_.Push(std::move(e));
        };
        sink.closed = [this](uint64_t gen) {
            Event e{Event::Kind::GameClosed};
            e.gen = gen;
            queue_.Push(std::move(e));
        };
        why.clear();
        if (running && game_.Connect(cfg_.gameDir, sink, &why)) {
            Log("connected to the game");
            SetConnected(true);
        } else if (running && why != gameError_) {
            gameError_ = why;
            Log("not connected to the game: " + why);
        }
    }

    void UpdateProblem(uint64_t now) {
        std::string p;
        if (!pairError_.empty()) p = pairError_;
        else if (!iniError_.empty()) p = iniError_;
        else if (!game_.Connected() && runningSince_ && !(power_ && power_->Starting()) && (restartNeeded_ || now - runningSince_ >= static_cast<uint64_t>(cfg_.restartHintMs)))
            p = "Close the game and start it again so your phone can connect.";
        else if (owner_->brain->MentatMissing())
            p = "Turn on the Mentat plugin in Melange on your PC, then restart the game.";
        else if (puzzles_.Empty())
            p = "This copy of Melange has no puzzles. Update Melange on your PC.";
        if (p != problem_) {
            problem_ = p;
            Each([&p](Phone& one) { one.brain->SetProblem(p); });
        }
        // What only the PC can show: the phone cannot be told about a line that is down.
        pcProblem_ = p;
        if (!Own().RelayUp() && Own().Running()) {
            const std::string& error = Own().RelayError();
            if (error == "version") pcProblem_ = "Update Melange on your PC to keep using your phone.";
            else if (error == "bad_token" || error == "no_room") pcProblem_ = "The phone link stopped working. Press \"Forget phone\", then connect again.";
            else if (now - Own().DownSince() > 15000) pcProblem_ = "Melange can't reach the internet. It keeps trying by itself.";
        }
    }

    void WriteStatus(bool force) {
        jm::Obj o;
        o.Bool("running", running_)
            .Bool("paired", Paired())
            .Bool("justPaired", justPaired_)
            .Bool("online", Own().RelayUp())
            .Bool("phoneOnline", Own().Here())
            .Bool("direct", Own().DirectActive())
            .Str("game", owner_->brain->Game())
            .Str("message", pcProblem_)
            .Str("gameDir", Narrow(cfg_.gameDir));
        // Who else is here, by their labels. Nothing more about them.
        if (const uint64_t now = Now(); force || now - guestsLineAt_ >= kGuestsLineMs) {
            jm::Arr guests;
            size_t here = 0;
            if (running_)
                for (const auto& p : guests_)
                    if (!p->gone && p->link->Here()) guests.Str(p->label), ++here;
            const std::string line = here ? guests.End() : std::string();
            if (line != guestsLine_) guestsLineAt_ = now;   // the first change at once, the next after a while
            guestsLine_ = line;
        }
        if (!guestsLine_.empty()) o.Raw("guests", guestsLine_);
        // A code for one more guest has a name of its own: `link` and `qr` are the owner's. A party's link is never here.
        if (running_ && invite_) o.Raw("guestCode", jm::Obj().Str("link", invite_->link->Code()).Raw("qr", inviteQr_).UInt("expiresAt", inviteUnix_).End());
        if (!Own().Code().empty()) o.Str("link", Own().Code()).Raw("qr", qr_).UInt("expiresAt", expiresUnix_);
        std::string s = o.End();
        if (!force && s == status_) return;
        if (WriteAtomic(cfg_.dataDir + L"\\status.json", s) == 0) status_ = std::move(s);
    }

    HelperConfig cfg_;
    Queue queue_;
    OasisGame game_;
    SharedGame shared_{game_};
    GameThread gameThread_{[this] { queue_.Push(Event{Event::Kind::Done}); }};   // after shared_, which it calls
    Puzzles puzzles_;
    VideoShare video_;
    // After queue_, which their threads push to, and video_, which they leave. Run and Forget stop them all at the end.
    std::unique_ptr<Phone> owner_, invite_;
    std::vector<std::unique_ptr<Phone>> guests_, leaving_;   // leaving_: out already, and the relay is being told
    std::unique_ptr<Phone> door_;                            // a party's
    std::vector<std::unique_ptr<Phone>> waiting_;            // at the door: in nothing that is done for the guests
    struct Knock {
        uint64_t gen = 0, phone = 0, until = 0;              // who is to hear where their room is, at the latest then
    };
    Knock knock_;
    std::map<std::string, int> doorHad_;                     // the devices this door has had, and how often they came
    uint64_t doorUntil_ = 0, doorRest_ = 0;                  // on Now()'s clock
    std::string doorQr_, doorClosed_;                        // doorClosed_: why it closed by itself
    // The table. In memory only: the owner's phone deals again when it connects.
    TableNews deal_;
    long long dealN_ = static_cast<long long>(UnixMs() / 1000 % 1000000);   // not from 0: a wish for a deal from before a restart is for none of these
    TableCard starting_;                                     // what is being started, until startUntil_ at the latest
    uint64_t startUntil_ = 0;
    std::string tableMatch_;                                 // the last match that has cleared what the guests said
    uint64_t lastPhone_ = 0;
    std::unique_ptr<Power> power_;

    Guests kept_;                        // guests.bin
    struct Gone {
        std::string turn;                // the last one of somebody who is gone
        int tries = 0;
        uint64_t next = 0;
        bool out = false, over = false;  // out: with the game now
    };
    Gone gone_;
    LocalNews news_;
    std::atomic<uint64_t> matches_{1};   // counts the changes of the match that were seen (LocalNews)
    std::atomic<int> mentat_{-1};        // Brain::Several, for the social thread
    long long serial_ = -1;
    json::Value lastState_;              // for a guest who comes in between two changes
    std::string inviteQr_, seatsTold_, guestsLine_;
    uint64_t inviteUnix_ = 0;            // when the one-phone code runs out
    uint64_t seatsAt_ = 0, guestsLineAt_ = 0, saveAt_ = 0;   // saveAt_: guests.bin is written then, 0: it is up to date
    bool seatsNow_ = false;

    bool socialHere_ = false, guestsPlay_ = false, guestsIn_ = false;
    PartyChat chat_;
    bool inLobby_ = false;         // the game is, or in its match
    bool ownerHasParty_ = false;   // the last `chat` the owner's phone was sent is the party's
    std::string lobbyChat_;        // the last one of the social thread
    bool startWanted_ = false;   // by the social thread: told when it fails
    uint64_t powerNext_ = 0;
    bool have_ = false, running_ = true, justPaired_ = false, restartNeeded_ = false;
    uint64_t expiresUnix_ = 0, runningSince_ = 0;
    std::string oldJoin_;   // the paired phone's join token while a code for a different phone is up
    bool dropsSeen_ = false;   // friends.bin had a mailbox to delete while this helper ran
    std::string qr_, status_, problem_, pcProblem_, pairError_, iniError_, gameError_;
    std::unique_ptr<SocialThread> social_;   // last: its thread uses queue_, game_ and matches_
};
}  // namespace

namespace {
// What the helper changed, so Forget and uninstall can put it back: oasis.json in the data folder,
// {"games":[{"dir":"...","Enabled":"0","AutoStart":""}]}. A key is there only if the helper switched it, with the value
// it had before ("" = it had none).
struct Changed {
    std::string dir;
    std::map<std::string, std::string> was;
};
constexpr const char* kSwitches[] = {"Enabled", "AutoStart"};

std::wstring ChangedFile(const std::wstring& dataDir) { return dataDir + L"\\oasis.json"; }

std::vector<Changed> LoadChanged(const std::wstring& dataDir) {
    std::vector<Changed> out;
    std::string text;
    json::Value v;
    json::Error e;
    if (!ReadAll(ChangedFile(dataDir), &text, 1u << 20) || !json::Parse(text, &v, &e)) return out;
    const json::Value* games = v.Get("games");
    if (!games || !games->IsArray()) return out;
    for (const json::Value& g : games->items) {
        const json::Value* d = g.Get("dir");
        if (!d || !d->IsString()) continue;
        Changed c{d->string, {}};
        for (const char* key : kSwitches)
            if (const json::Value* w = g.Get(key); w && w->IsString()) c.was[key] = w->string;
        out.push_back(std::move(c));
    }
    return out;
}

bool SaveChanged(const std::wstring& dataDir, const std::vector<Changed>& all) {
    if (all.empty()) return DeleteFileW(ChangedFile(dataDir).c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND;
    jm::Arr games;
    for (const Changed& c : all) {
        jm::Obj o;
        o.Str("dir", c.dir);
        for (const auto& [key, was] : c.was) o.Str(key.c_str(), was);
        games.Raw(o.End());
    }
    MakeDirs(dataDir);
    return WriteAtomic(ChangedFile(dataDir), jm::Obj().Raw("games", games.End()).End()) == 0;
}

// As the game reads a switch: no value means its default.
bool On(const std::string& value, bool fallback) { return value.empty() ? fallback : strtol(value.c_str(), nullptr, 0) != 0; }
}  // namespace

bool EnableOasis(const std::wstring& gameDir, const std::wstring& dataDir, bool* changed, std::string* why) {
    *changed = false;
    const std::wstring path = gameDir + L"\\Melange.ini";
    std::string text;
    if (gameDir.empty() || !ReadAll(path, &text, 4u << 20)) {
        *why = "Melange isn't installed in your game folder. Open Melange and press Install.";
        return false;
    }
    // The server has to be there and to start with the game. Nothing else: the phone's calls are plain mod methods,
    // which ReadOnly does not refuse.
    std::string next = text;
    std::map<std::string, std::string> was;
    for (const char* key : kSwitches) {
        const std::string value = ini::Get(next, "Oasis", key);
        std::string out;
        if (!On(value, std::string_view(key) == "Enabled") && ini::Set(next, "Oasis", key, "1", &out)) {
            was[key] = value;
            next = std::move(out);
        }
    }
    if (next == text) return true;
    // Noted before it is changed. The first value noted stays: a later switch back on is not the player's own setting.
    std::vector<Changed> all = LoadChanged(dataDir);
    const std::string dir = Narrow(gameDir);
    auto it = std::find_if(all.begin(), all.end(), [&](const Changed& c) { return PathKey(Widen(c.dir)) == PathKey(gameDir); });
    if (it == all.end()) it = all.insert(all.end(), Changed{dir, {}});
    it->was.insert(was.begin(), was.end());
    if (!SaveChanged(dataDir, all)) {
        *why = "Melange couldn't save the phone's settings on this PC. Restart the PC and try again.";
        return false;
    }
    if (WriteAtomic(path, next) != 0) {
        *why = "Melange couldn't change its settings in the game folder. Open Melange and press Repair.";
        return false;
    }
    *changed = true;
    return true;
}

void RestoreOasis(const std::wstring& dataDir) {
    std::vector<Changed> left;
    for (Changed& c : LoadChanged(dataDir)) {
        const std::wstring path = Widen(c.dir) + L"\\Melange.ini";
        std::string text;
        if (!ReadAll(path, &text, 4u << 20)) continue;   // gone: nothing to put back
        std::string next = text;
        for (const auto& [key, was] : c.was) {
            std::string out;
            // Only what is still as the helper left it. No value before meant off (only AutoStart can have had none).
            if (ini::Get(next, "Oasis", key) == "1" && ini::Set(next, "Oasis", key, was.empty() ? "0" : was, &out)) next = std::move(out);
        }
        if (next != text && WriteAtomic(path, next) != 0) left.push_back(std::move(c));   // try again next time
    }
    SaveChanged(dataDir, left);
}

int RunHelper(const HelperConfig& cfg, const std::atomic<bool>& stop) {
    HANDLE mutex = CreateMutexW(nullptr, FALSE, cfg.names.mutex.c_str());
    if (!mutex) return 1;
    // A helper that is on its way out may still hold it for a moment.
    const DWORD w = WaitForSingleObject(mutex, 3000);
    if (w != WAIT_OBJECT_0 && w != WAIT_ABANDONED) {
        CloseHandle(mutex);
        return 0;
    }
    HANDLE quit = CreateEventW(nullptr, TRUE, FALSE, cfg.names.quit.c_str());
    int rc = 1;
    if (quit) {
        ResetEvent(quit);
        rc = Helper(cfg).Run(stop, quit);
        CloseHandle(quit);
    }
    ReleaseMutex(mutex);
    CloseHandle(mutex);
    return rc;
}
}  // namespace melange::launcher::phone
