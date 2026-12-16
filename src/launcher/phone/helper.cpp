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
#include "launcher/phone/channel.h"
#include "launcher/phone/game.h"
#include "launcher/phone/log.h"
#include "launcher/phone/puzzles.h"
#include "launcher/phone/relay.h"
#include "launcher/phone/social.h"
#include "launcher/phone/store.h"
#include "launcher/phone/third_party/qrcodegen.hpp"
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
uint64_t UnixMs() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
}

struct Event {
    enum class Kind { Relay, Game, GameClosed, Direct, Video, Done, Social, StartGame } kind;
    Relay::Event relay{};
    DirectPeer::Event direct{};
    VideoSource::Event video{};
    uint64_t gen = 0;
    std::string channel;
    json::Value data;
};

class Queue {
public:
    void Push(Event e) {
        {
            std::lock_guard lk(mx_);
            if (q_.size() >= 1024) q_.pop_front();
            q_.push_back(std::move(e));
        }
        cv_.notify_one();
    }
    bool Pop(Event* out, int ms) {
        std::unique_lock lk(mx_);
        if (!cv_.wait_for(lk, std::chrono::milliseconds(ms), [this] { return !q_.empty(); })) return false;
        *out = std::move(q_.front());
        q_.pop_front();
        return true;
    }

private:
    std::mutex mx_;
    std::condition_variable cv_;
    std::deque<Event> q_;
};

// The game is called here, one call at a time and commands first, so that a busy game holds up nothing else.
class GameThread {
public:
    explicit GameThread(std::function<void()> wake) : wake_(std::move(wake)), thread_([this] { Loop(); }) {}
    ~GameThread() {
        {
            std::lock_guard lk(mx_);
            stop_ = true;
        }
        cv_.notify_all();
        thread_.join();
    }
    void Submit(Brain::Work work, bool command) {
        {
            std::lock_guard lk(mx_);
            (command ? commands_ : reads_).push_back(std::move(work));
        }
        cv_.notify_one();
    }
    // What the finished calls left to do, for the helper's own thread.
    void Drain() {
        std::vector<std::function<void()>> done;
        {
            std::lock_guard lk(mx_);
            done.swap(done_);
        }
        for (auto& d : done)
            if (d) d();
    }

private:
    void Loop() {
        for (;;) {
            Brain::Work work;
            {
                std::unique_lock lk(mx_);
                cv_.wait(lk, [this] { return stop_ || !commands_.empty() || !reads_.empty(); });
                if (stop_) return;
                auto& q = commands_.empty() ? reads_ : commands_;
                work = std::move(q.front());
                q.pop_front();
            }
            auto done = work();
            {
                std::lock_guard lk(mx_);
                done_.push_back(std::move(done));
            }
            wake_();
        }
    }
    std::function<void()> wake_;
    std::mutex mx_;
    std::condition_variable cv_;
    std::deque<Brain::Work> commands_, reads_;
    std::vector<std::function<void()>> done_;
    bool stop_ = false;
    std::thread thread_;   // last: it uses the rest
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
public:
    explicit Helper(const HelperConfig& c)
        : cfg_(c), brain_(game_, puzzles_, [this](const std::string& m) { SendToPhone(m); }, &Now) {
        puzzles_.Load(c.puzzles);
        brain_.SetDirectOffered(static_cast<bool>(c.direct));
        brain_.SetVideoOffered(c.direct && c.video);
        brain_.SetExecutor([this](Brain::Work w, bool command) { gameThread_.Submit(std::move(w), command); });
        if (c.pc) {
            uint32_t rev = 0;
            const std::string r = crypto::Random(4);
            for (char b : r) rev = rev << 8 | static_cast<unsigned char>(b);
            power_ = std::make_unique<Power>(*c.pc, c.powerTimes, &Now, rev & 0x3fffffff);
            brain_.SetGameCommand([this](bool restart, double rev) {
                const std::string code = power_->Command(restart, rev);
                Log(std::string(restart ? "the phone asked to restart the game: " : "the phone asked to start the game: ") + code);
                powerNext_ = 0;   // told at the next turn of the loop
                return code;
            });
        }
        // The relay tells a phone that is not looking (protocol section 1).
        brain_.SetNotify([this] { return relay_.SendControl(R"({"t":"notify"})"); });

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
        io.clock = &Now;
        io.log = [](const std::string& m) { Log(m); };
        social_ = std::make_unique<SocialThread>(std::move(io), c.dataDir, c.social, c.tickMs);
    }

    int Run(const std::atomic<bool>& stop, HANDLE quit) {
        MakeDirs(cfg_.dataDir);
        SetLogDir(cfg_.dataDir);
        Log("phone helper starting for " + Narrow(cfg_.gameDir) + ", " + std::to_string(puzzles_.Size()) + " puzzle(s)");
        have_ = LoadKeys(cfg_.dataDir, &keys_);
        if (Paired()) {
            cfg_.autostart(true);
            OwnJoin();   // a phone paired by an older helper still has the link's
            StartRelay();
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
            if (!secret_.empty() && now >= expires_) {
                EndPairing();
                GiveBackJoin(true);
            }
            if (peer_ && now - (directActive_ ? directHeard_ : directStarted_) >
                             static_cast<uint64_t>(directActive_ ? cfg_.directSilenceMs : cfg_.directSetupMs)) {
                Log(directActive_ ? "direct: the phone went quiet, back to the relay" : "direct: it did not come up");
                DropDirect(true);
            }
            TendVideo(now);
            TendPower(now);
            TendSocial();
            // A mailbox still to delete keeps a helper with no phone for a while; autostart tries again at the next login.
            const bool dropping = social_->DropsPending() && now - started < kDropsMs;
            if (!Paired() && secret_.empty() && now - started > 3000 && !justPaired_ && !dropping) break;   // nothing to do
            if (now >= slow) {
                slow = now + 1000;
                TendGame(now);
                brain_.Poll();
            } else if (brain_.PollWanted()) {
                brain_.Poll();
            }
            brain_.PumpIcons();
            relay_.Tick(now);
            UpdateProblem(now);
            WriteStatus(false);
        }
        DropDirect(false);
        relay_.Stop();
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
    bool Paired() const { return have_ && !keys_.device.empty(); }

    int Forget() {
        DropDirect(false);
        // The relay is told first, so the forgotten phone is turned away there (it hears bad_token) instead of
        // waiting in the room for a PC that no longer knows it. Best effort: an unreachable relay is not waited for.
        if (Paired() && relay_.Running()) {
            NewJoin();
            const uint64_t until = Now() + 4000;
            Event e;
            while (!relayUp_ && Now() < until)
                if (queue_.Pop(&e, 50)) Handle(e);
        }
        relay_.Stop();
        game_.Disconnect();
        social_->Post([](Social& s) { s.Forget(); });
        social_->Stop();
        const bool dropsLeft = social_->DropsPending();   // the relay out of reach: deleted by the next helper
        DeleteKeys(cfg_.dataDir);
        RestoreOasis(cfg_.dataDir);
        have_ = false;
        keys_ = {};
        oldJoin_.clear();
        secret_.clear();
        link_.clear();
        channel_.Reset();
        cfg_.autostart(dropsLeft);
        running_ = false;
        justPaired_ = false;
        WriteStatus(true);
        Log("the phone was forgotten");
        return 0;
    }

    void StartRelay() {
        relayUp_ = phoneHere_ = false;
        downSince_ = Now();
        channel_.Reset();
        if (!relay_.Start(cfg_.relayUrl, keys_.room, keys_.host, keys_.join, [this](Relay::Event ev) {
                Event e{Event::Kind::Relay};
                e.relay = std::move(ev);
                queue_.Push(std::move(e));
            }))
            Log("the relay address is not usable");
    }

    // The paired phone's own join token in place of the link's (docs/phone-protocol.md section 1). True: it changed, and
    // the relay is to be told (StartRelay); the phone, refused the link's J, comes back with its own.
    bool OwnJoin() {
        const std::string own = PairedJoin(keys_.helper, keys_.device);
        if (own.empty() || own == keys_.join) return false;
        keys_.join = own;
        if (!SaveKeys(cfg_.dataDir, keys_)) Log("could not save the phone's own join token");
        return true;
    }

    // A new join token J: the host's next join carries its hash, and the relay then refuses the old one, so a phone
    // that held it can no longer get into the room (docs/phone-protocol.md section 1).
    void NewJoin() {
        keys_.join = crypto::Random(16);
        if (!SaveKeys(cfg_.dataDir, keys_)) Log("could not save the new join token");
        StartRelay();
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
            if (!NewKeys(&keys_) || !SaveKeys(cfg_.dataDir, keys_)) {
                pairError_ = "Melange couldn't save the phone's keys on this PC. Restart the PC and try again.";
                return;
            }
            have_ = true;
        }
        secret_ = crypto::Random(16);
        expires_ = Now() + static_cast<uint64_t>(cfg_.pairingMs);
        expiresUnix_ = UnixMs() + static_cast<uint64_t>(cfg_.pairingMs);
        // "Connect a different phone": the phone paired now must not keep getting into the room (and knocking the
        // new one off as the newer socket), so its join token is revoked before the code is shown. It is kept, and given
        // back if the code is not used (GiveBackJoin).
        if (Paired()) {
            if (ownJoinDue_) {
                ownJoinDue_ = false;
                OwnJoin();   // what is given back is the phone's own J, not the last link's
            }
            if (oldJoin_.empty()) oldJoin_ = keys_.join;
            DropDirect(false);   // nor keep its direct channel: it is let back only if the code goes unused
            NewJoin();
        } else if (!relay_.Running()) StartRelay();
        link_ = cfg_.appUrl + (!cfg_.appUrl.empty() && cfg_.appUrl.back() == '/' ? "" : "/") + "#p=1&r=" + crypto::B64(keys_.room) + "&h=" + crypto::B64(keys_.helper.pub) + "&s=" + crypto::B64(secret_) +
                "&j=" + crypto::B64(keys_.join);
        qr_ = QrJson(link_);
        Log("a pairing code was made");
    }

    void EndPairing() {
        secret_.clear();
        link_.clear();
        qr_.clear();
    }

    // A code for a different phone ended unused (it ran out, or the helper quit): the phone paired before is still the
    // paired one, so its join token is the room's again. restart: tell the relay now.
    void GiveBackJoin(bool restart) {
        if (oldJoin_.empty() || !Paired()) return;
        keys_.join = std::move(oldJoin_);
        oldJoin_.clear();
        if (!SaveKeys(cfg_.dataDir, keys_)) Log("could not save the join token given back");
        if (restart) StartRelay();
        Log("the code was not used: the paired phone is let in again");
    }

    void TendSocial() {
        social_->SetActive(Paired());
        dropsSeen_ |= social_->DropsPending();
        const bool here = (phoneHere_ && channel_.Up()) || directActive_;
        if (here != socialHere_) {
            socialHere_ = here;
            social_->Post([here](Social& s) { s.SetPhoneHere(here); });
        }
    }

    // An app message: the turn logic's, or the friends' (section 11). `sync` is both's.
    void OnApp(const std::string& message) {
        json::Value m;
        json::Error e;
        const json::Value* t = json::Parse(message, &m, &e) && m.IsObject() ? m.Get("type") : nullptr;
        const std::string type = t && t->IsString() ? t->string : std::string();
        if (Social::Handles(type) || type == "sync") social_->Post([message](Social& s) { s.OnPhone(message); });
        if (!Social::Handles(type)) brain_.OnPhone(message);
    }

    // App messages go the direct way while it is up, else over the relay.
    void SendToPhone(const std::string& message) {
        if (directActive_) {
            const std::string frame = directChannel_.Seal(message);
            if (!frame.empty() && peer_->SendFrame(frame)) return;
            Log("direct: sending failed, back to the relay");
            DropDirect(true);
        }
        SendOverRelay(message);
    }

    void SendOverRelay(const std::string& message) {
        if (!channel_.Up()) return;
        const std::string frame = channel_.Seal(message);
        if (frame.empty()) {
            Log("a message was too big for the phone");
            return;
        }
        relay_.SendFrame(frame);
    }

    static std::string RtcMessage(const char* type, long long n) { return jm::Obj().Str("type", type).Int("n", n).End(); }

    // Nothing more is read from or sent on the channel after this. tell: the phone does not know yet.
    void DropDirect(bool tell) {
        if (!peer_) return;
        video_.reset();   // before the peer it sends on
        videoWanted_ = videoDead_ = false;
        videoNext_ = videoLow_ = 0;
        ++directGen_;
        peer_.reset();
        directChannel_.Reset();
        directActive_ = false;
        if (tell) SendOverRelay(RtcMessage("rtc.down", directN_));
    }

    // ---------------------------------------------------------------- live video (protocol section 9)

    void TellVideo(bool on, const char* why) {
        if (directActive_) SendToPhone(jm::Obj().Str("type", "video").Bool("on", on).Str("why", why).End());
    }

    // Pictures are going out; of a minimised game they are the last one, over and over.
    void TellVideoOn() { TellVideo(true, videoMinimised_ ? "minimised" : "ok"); }

    void OnVideoWanted(bool wanted) {
        videoWanted_ = wanted;
        if (!wanted) {
            if (video_) Log("video: the phone stopped watching");
            video_.reset();
            videoNext_ = 0;
            TellVideo(false, "off");
        } else if (!cfg_.video || !peer_ || !peer_->VideoNegotiated() || videoDead_) {
            TellVideo(false, "off");
        } else if (video_) {
            video_->Keyframe();
            if (videoLive_) TellVideoOn();
        } else {
            videoNext_ = 1;   // at the next turn of the loop
        }
    }

    void StartVideo() {
        videoNext_ = 0;
        videoLive_ = false;
        videoMinimised_ = false;
        videoLow_ = 0;
        videoKbps_ = kVideoStartKbps;
        video_ = cfg_.video();
        videoBytes_ = std::make_shared<std::atomic<uint64_t>>(0);
        const uint64_t gen = ++videoGen_;
        DirectPeer* peer = peer_.get();   // outlives the source (DropDirect)
        const bool ok = video_ && video_->Start(videoKbps_, [this, gen, peer, bytes = videoBytes_, first = true](VideoSource::Event ev) mutable {
            if (ev.kind == VideoSource::Event::Kind::Unit) {
                // The units go straight to the track; only the first is told to the helper's own thread.
                if (!peer->SendVideo(ev.data, ev.ptsUs)) return;
                *bytes += ev.data.size();
                if (!first) return;
                first = false;
                ev.data.clear();
            }
            Event e{Event::Kind::Video};
            e.gen = gen;
            e.video = std::move(ev);
            queue_.Push(std::move(e));
        });
        if (!ok) StopVideo("failed");
    }

    void StopVideo(const std::string& why) {
        video_.reset();
        Log("video: stopped, " + why);
        if (why == "no_window") videoNext_ = Now() + static_cast<uint64_t>(cfg_.videoRetryMs);
        else videoDead_ = true;   // once per connection
        TellVideo(false, why == "no_window" ? "no_window" : why == "slow" ? "slow" : "failed");
    }

    void OnVideo(const VideoSource::Event& e) {
        switch (e.kind) {
            case VideoSource::Event::Kind::Unit:
                videoLive_ = true;
                Log("video: sending");
                video_->Keyframe();   // the first may have gone before the phone was listening
                TellVideoOn();
                break;
            case VideoSource::Event::Kind::Minimised:
                videoMinimised_ = e.data == "1";
                if (videoLive_) TellVideoOn();
                break;
            case VideoSource::Event::Kind::Note:
                Log("video: " + e.data.substr(0, 200));
                break;
            case VideoSource::Event::Kind::Stopped:
                StopVideo(e.data == "no_window" ? "no_window" : "failed");
                break;
        }
    }

    // The viewer's estimate of the line: down with it at once, up a step at a time.
    void OnBitrate(int kbps) {
        if (!video_ || !videoLive_) return;
        videoEstimate_ = kbps;
        if (kbps >= kVideoSlowKbps) videoLow_ = 0;
        else if (!videoLow_) videoLow_ = Now(), videoLowFrom_ = *videoBytes_;
        int next = videoKbps_;
        if (kbps < videoKbps_) next = std::max(kbps, kVideoMinKbps);
        else if (kbps > videoKbps_ * 11 / 10) next = std::min({videoKbps_ * 23 / 20, kbps, kVideoMaxKbps});
        if (std::abs(next - videoKbps_) * 20 < videoKbps_) return;
        videoKbps_ = next;
        video_->Bitrate(next);
    }

    void TendVideo(uint64_t now) {
        // A low estimate alone says little: the viewer only measures what arrives, and a still picture is next to nothing.
        // The line is too slow when, over the whole time, more was sent than it says it takes.
        if (video_ && videoLow_ && now - videoLow_ >= static_cast<uint64_t>(cfg_.videoSlowMs)) {
            const uint64_t sent = (*videoBytes_ - videoLowFrom_) * 8 / std::max<uint64_t>(now - videoLow_, 1);   // kbit/s
            if (sent >= kVideoMinKbps / 2 && sent > static_cast<uint64_t>(videoEstimate_)) StopVideo("slow");
            else videoLow_ = now, videoLowFrom_ = *videoBytes_;
        } else if (!video_ && videoWanted_ && !videoDead_ && videoNext_ && now >= videoNext_ && directActive_) StartVideo();
    }

    // rtc.* from the phone, over the relay only. False: not one of them.
    bool OnSignal(const std::string& message) {
        json::Value m;
        json::Error e;
        if (message.size() > 32768 || !json::Parse(message, &m, &e) || !m.IsObject()) return false;
        const json::Value* t = m.Get("type");
        if (!t || !t->IsString() || t->string.rfind("rtc.", 0) != 0) return false;
        const json::Value* nv = m.Get("n");
        if (!cfg_.direct || !nv || !nv->IsNumber() || !(nv->number >= 0 && nv->number <= 1e9)) return true;
        const long long n = static_cast<long long>(nv->number);
        auto text = [&](const char* k) {
            const json::Value* v = m.Get(k);
            return v && v->IsString() ? v->string : std::string();
        };
        if (t->string == "rtc.offer") {
            DropDirect(false);
            directN_ = n;
            directStarted_ = Now();
            peer_ = cfg_.direct();
            const uint64_t gen = ++directGen_;
            const bool ok = peer_ && peer_->Start(text("sdp"), [this, gen](DirectPeer::Event ev) {
                Event q{Event::Kind::Direct};
                q.gen = gen;
                q.direct = std::move(ev);
                queue_.Push(std::move(q));
            });
            if (!ok) DropDirect(true);
        } else if (peer_ && n == directN_) {
            if (t->string == "rtc.ice") peer_->AddCandidate(text("candidate"), text("mid"));
            else if (t->string == "rtc.leave") {
                Log("direct: the phone went back to the relay");
                DropDirect(false);
            }
        }
        return true;
    }

    // A relay session has started. It keeps the direct channel only by naming it ("direct": n).
    void OnRelayHello(const std::string& frame) {
        json::Value h;
        json::Error e;
        if (frame.size() < 2 || !json::Parse(std::string_view(frame).substr(1), &h, &e) || !h.IsObject()) return;
        const json::Value* keep = h.Get("direct");
        const bool named = keep && keep->IsNumber() && keep->number >= 0 && keep->number <= 1e9;
        const long long n = named ? static_cast<long long>(keep->number) : -1;
        if (peer_ && (!named || n != directN_)) DropDirect(false);
        if (!peer_ && named) SendOverRelay(RtcMessage("rtc.down", n));
    }

    void OnDirect(const DirectPeer::Event& e) {
        switch (e.kind) {
            case DirectPeer::Event::Kind::Answer:
                SendOverRelay(jm::Obj().Str("type", "rtc.answer").Int("n", directN_).Str("sdp", e.data).End());
                break;
            case DirectPeer::Event::Kind::Candidate:
                SendOverRelay(jm::Obj().Str("type", "rtc.ice").Int("n", directN_).Str("candidate", e.data).Str("mid", e.mid).End());
                break;
            case DirectPeer::Event::Kind::Keyframe:
                if (video_) video_->Keyframe();
                break;
            case DirectPeer::Event::Kind::Bitrate:
                OnBitrate(e.kbps);
                break;
            case DirectPeer::Event::Kind::Closed:
                Log("direct: closed");
                DropDirect(true);
                break;
            case DirectPeer::Event::Kind::Frame: {
                Identity id{keys_.helper, keys_.device, {}, 0};   // no pairing this way
                std::string out;
                bool paired = false;
                const Channel::Result r = directChannel_.OnFrame(e.data, id, Now(), &out, &paired);
                if (r == Channel::Result::Hello || r == Channel::Result::Refused) {
                    peer_->SendFrame(out);
                } else if (r == Channel::Result::Message) {
                    directHeard_ = Now();
                    if (!directActive_) Log("direct: connected");
                    directActive_ = true;
                    json::Value m;
                    json::Error je;
                    const json::Value* t = json::Parse(out, &m, &je) && m.IsObject() ? m.Get("type") : nullptr;
                    const std::string type = t && t->IsString() ? t->string : std::string();
                    const json::Value* on = type == "video" ? m.Get("on") : nullptr;
                    if (type == "video") OnVideoWanted(on && on->type == json::Type::Bool && on->boolean);
                    else OnApp(out);
                }
                break;
            }
        }
    }

    // A frame from the relay.
    void OnFrame(const std::string& frame) {
        Identity id{keys_.helper, keys_.device, secret_, expires_};
        std::string out;
        bool paired = false;
        const Channel::Result r = channel_.OnFrame(frame, id, Now(), &out, &paired);
        if (r == Channel::Result::Hello || r == Channel::Result::Refused) {
            if (paired) {
                // Another phone: the old one holds the mailbox and the friends' keys, so both start over (section 11). So
                // does a phone paired where none was: one forgotten without this helper may have left them behind.
                if (keys_.device != id.device) social_->Post([](Social& s) { s.Forget(); });
                keys_.device = id.device;
                oldJoin_.clear();   // the code was used: its join token is the room's now
                if (!SaveKeys(cfg_.dataDir, keys_)) Log("could not save the paired phone");
                EndPairing();
                justPaired_ = true;
                pairError_.clear();
                cfg_.autostart(true);
                Log("a phone was paired");
            }
            relay_.SendFrame(out);
            if (paired) ownJoinDue_ = true;
            if (r == Channel::Result::Hello) OnRelayHello(frame);
        } else if (r == Channel::Result::Message) {
            if (!OnSignal(out)) OnApp(out);
            SwitchToOwnJoin();
        }
    }

    // After pairing, the link's J is shut out of the room once the phone has shown it is paired (its first message: the
    // app has stored the PC by then, so being refused the link's J sends it straight back with its own), or has gone.
    void SwitchToOwnJoin() {
        if (!ownJoinDue_) return;
        ownJoinDue_ = false;
        if (OwnJoin()) StartRelay();
    }

    void Handle(const Event& e) {
        switch (e.kind) {
            case Event::Kind::Relay:
                switch (e.relay.kind) {
                    case Relay::Event::Kind::Joined:
                        relayUp_ = true;
                        phoneHere_ = e.relay.peer;
                        relayError_.clear();
                        break;
                    case Relay::Event::Kind::Peer:
                        phoneHere_ = e.relay.peer;
                        // Whoever is there now starts with its own hello.
                        channel_.Reset();
                        if (!e.relay.peer) SwitchToOwnJoin();
                        break;
                    case Relay::Event::Kind::Frame:
                        phoneHere_ = true;
                        OnFrame(e.relay.data);
                        break;
                    case Relay::Event::Kind::Error:
                        relayError_ = e.relay.data;
                        break;
                    case Relay::Event::Kind::Down:
                        if (relayUp_) downSince_ = Now();
                        relayUp_ = phoneHere_ = false;
                        channel_.Reset();
                        break;
                }
                break;
            case Event::Kind::Game:
                if (e.gen != game_.Generation()) break;
                if (e.channel == "state") brain_.OnGameState(e.data);
                else if (e.channel == "mod.mentat.remote") brain_.OnRemoteEvent(e.data);
                else if (e.channel == "entities") brain_.OnEntities(e.data);
                else if (e.channel == "explosions") brain_.OnExplosions(e.data);
                else if (e.channel == "friends.msg") social_->Post([d = e.data](Social& s) { s.OnFriendMessage(d); });
                break;
            case Event::Kind::GameClosed:
                if (e.gen != game_.Generation()) break;
                game_.Disconnect();
                brain_.SetConnected(false);
                break;
            case Event::Kind::Direct:
                if (peer_ && e.gen == directGen_) OnDirect(e.direct);
                break;
            case Event::Kind::Video:
                if (video_ && e.gen == videoGen_) OnVideo(e.video);
                break;
            case Event::Kind::Social:
                SendToPhone(e.channel);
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

    void TendPower(uint64_t now) {
        if (!power_ || !Paired() || now < powerNext_) return;
        powerNext_ = now + static_cast<uint64_t>(cfg_.powerTimes.probeMs);
        power_->Tick({game_.Connected(), brain_.InMatch(), brain_.Online(), brain_.Demo()});
        brain_.SetGameMessage(power_->Message());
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
        brain_.SetConnected(false);
        if (!Paired() && secret_.empty()) return;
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
            brain_.SetConnected(true);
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
        else if (brain_.MentatMissing())
            p = "Turn on the Mentat plugin in Melange on your PC, then restart the game.";
        else if (puzzles_.Empty())
            p = "This copy of Melange has no puzzles. Update Melange on your PC.";
        if (p != problem_) {
            problem_ = p;
            brain_.SetProblem(p);
        }
        // What only the PC can show: the phone cannot be told about a line that is down.
        pcProblem_ = p;
        if (!relayUp_ && relay_.Running()) {
            if (relayError_ == "version") pcProblem_ = "Update Melange on your PC to keep using your phone.";
            else if (relayError_ == "bad_token" || relayError_ == "no_room") pcProblem_ = "The phone link stopped working. Press \"Forget phone\", then connect again.";
            else if (now - downSince_ > 15000) pcProblem_ = "Melange can't reach the internet. It keeps trying by itself.";
        }
    }

    void WriteStatus(bool force) {
        jm::Obj o;
        o.Bool("running", running_)
            .Bool("paired", Paired())
            .Bool("justPaired", justPaired_)
            .Bool("online", relayUp_)
            .Bool("phoneOnline", (phoneHere_ && channel_.Up()) || directActive_)
            .Bool("direct", directActive_)
            .Str("game", brain_.Game())
            .Str("message", pcProblem_)
            .Str("gameDir", Narrow(cfg_.gameDir));
        if (!link_.empty()) o.Str("link", link_).Raw("qr", qr_).UInt("expiresAt", expiresUnix_);
        std::string s = o.End();
        if (!force && s == status_) return;
        if (WriteAtomic(cfg_.dataDir + L"\\status.json", s) == 0) status_ = std::move(s);
    }

    HelperConfig cfg_;
    Queue queue_;
    OasisGame game_;
    GameThread gameThread_{[this] { queue_.Push(Event{Event::Kind::Done}); }};   // after game_, which it calls
    Puzzles puzzles_;
    Relay relay_;
    Channel channel_, directChannel_;   // the relay's and the direct path's
    std::unique_ptr<DirectPeer> peer_;  // after queue_, which its threads push to
    std::unique_ptr<VideoSource> video_;   // after peer_, which it sends on: destroyed first
    bool socialHere_ = false;
    std::unique_ptr<SocialThread> social_;   // after queue_ and game_, which it uses: destroyed first
    bool videoWanted_ = false, videoDead_ = false, videoLive_ = false, videoMinimised_ = false;
    int videoKbps_ = 0, videoEstimate_ = 0;
    std::shared_ptr<std::atomic<uint64_t>> videoBytes_;   // sent on the track, counted on the source's thread
    uint64_t videoLowFrom_ = 0;                           // that count when the estimate went low
    uint64_t videoGen_ = 0, videoNext_ = 0, videoLow_ = 0;
    bool directActive_ = false;
    long long directN_ = 0;             // the phone's number for this attempt
    uint64_t directGen_ = 0, directStarted_ = 0, directHeard_ = 0;
    Brain brain_;
    std::unique_ptr<Power> power_;
    bool startWanted_ = false;   // by the social thread: told when it fails
    uint64_t powerNext_ = 0;
    Keys keys_;
    bool have_ = false, running_ = true, relayUp_ = false, phoneHere_ = false, justPaired_ = false, restartNeeded_ = false;
    uint64_t expires_ = 0, expiresUnix_ = 0, runningSince_ = 0, downSince_ = 0;
    std::string oldJoin_;   // the paired phone's join token while a code for a different phone is up
    bool ownJoinDue_ = false;   // a phone was just paired with the link's J (SwitchToOwnJoin)
    bool dropsSeen_ = false;   // friends.bin had a mailbox to delete while this helper ran
    std::string secret_, link_, qr_, status_, problem_, pcProblem_, pairError_, iniError_, gameError_, relayError_;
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
