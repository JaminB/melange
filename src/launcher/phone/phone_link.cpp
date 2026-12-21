#include "launcher/phone/phone_link.h"

#include <windows.h>

#include <algorithm>

#include "launcher/phone/helper.h"
#include "launcher/phone/log.h"
#include "tools/json_mini.h"
#include "tools/json_read.h"

namespace melange::launcher::phone {
namespace jm = melange::jsonmini;
namespace {
uint64_t Now() { return GetTickCount64(); }
std::string RtcMessage(const char* type, long long n) { return jm::Obj().Str("type", type).Int("n", n).End(); }
}  // namespace

bool Budget::Take(uint64_t now) {
    if (at_) left_ = std::min(burst_, left_ + static_cast<double>(now - at_) * rate_ / 1000);
    at_ = now;
    if (left_ < 1) return false;
    --left_;
    return true;
}

PhoneLink::PhoneLink(const HelperConfig& cfg, Role role, Hooks hooks)
    : cfg_(cfg), role_(role), hooks_(std::move(hooks)), hellos_(4, 1000.0 / cfg.doorHelloMs) {}

void PhoneLink::Start() {
    relayUp_ = phoneHere_ = false;
    downSince_ = Now();
    channel_.Reset();
    relay_.Stop();
    if (!relay_.Start(cfg_.relayUrl, keys.room, keys.host, keys.join, [gen = ++relayGen_, sink = hooks_.relayEvent](Relay::Event ev) { sink(gen, std::move(ev)); }))
        Log("the relay address is not usable");
}

void PhoneLink::Tick(uint64_t now) {
    if (peer_ && now - (directActive_ ? directHeard_ : directStarted_) >
                     static_cast<uint64_t>(directActive_ ? cfg_.directSilenceMs : cfg_.directSetupMs)) {
        Log(directActive_ ? "direct: the phone went quiet, back to the relay" : "direct: it did not come up");
        DropDirect(true);
    }
    relay_.Tick(now);
}

bool PhoneLink::OwnJoin() {
    const std::string own = PairedJoin(keys.helper, keys.device);
    if (own.empty() || own == keys.join) return false;
    keys.join = own;
    hooks_.save();
    return true;
}

void PhoneLink::NewJoin(bool keep) {
    keys.join = crypto::Random(16);
    if (keep) hooks_.save();
    Start();
}

void PhoneLink::OpenCode(int ms) {
    secret_ = crypto::Random(16);
    expires_ = Now() + static_cast<uint64_t>(ms);
    WriteCode(role_ == Role::Owner ? "1" : "2");
}

void PhoneLink::OpenDoor(const std::string& secret, uint64_t until) {
    secret_ = secret;
    expires_ = until;
    WriteCode("3");
}

void PhoneLink::WriteCode(const char* kind) {
    code_ = cfg_.appUrl + (!cfg_.appUrl.empty() && cfg_.appUrl.back() == '/' ? "" : "/") + "#p=" + kind + "&r=" + crypto::B64(keys.room) + "&h=" +
            crypto::B64(keys.helper.pub) + "&s=" + crypto::B64(secret_) + "&j=" + crypto::B64(keys.join) + (role_ == Role::Owner ? "" : "&g=1");
}

void PhoneLink::Send(const std::string& message) {
    if (directActive_) {
        const std::string frame = directChannel_.Seal(message);
        if (!frame.empty() && peer_->SendFrame(frame)) return;
        Log("direct: sending failed, back to the relay");
        DropDirect(true);
    }
    SendOverRelay(message);
}

void PhoneLink::SendOverRelay(const std::string& message) {
    if (!channel_.Up()) return;
    const std::string frame = channel_.Seal(message);
    if (frame.empty()) {
        Log("a message was too big for the phone");
        return;
    }
    relay_.SendFrame(frame);
}

void PhoneLink::DropDirect(bool tell) {
    if (!peer_) return;
    hooks_.dropping();   // before the peer goes: the picture is sent on it from another thread
    ++directGen_;
    peer_.reset();
    directChannel_.Reset();
    directActive_ = false;
    if (tell) SendOverRelay(RtcMessage("rtc.down", directN_));
}

// rtc.* from the phone, over the relay only. False: not one of them.
bool PhoneLink::OnSignal(const std::string& message) {
    json::Value m;
    json::Error e;
    if (message.size() > 32768 || !json::Parse(message, &m, &e) || !m.IsObject()) return false;
    const json::Value* t = m.Get("type");
    if (!t || !t->IsString() || t->string.rfind("rtc.", 0) != 0) return false;
    // At the door neither side learns the other's address: nothing is made, and it is refused like any other command.
    if (role_ == Role::Waiting || role_ == Role::Door) return false;
    const json::Value* nv = m.Get("n");
    if (!cfg_.direct || !nv || !nv->IsNumber() || !(nv->number >= 0 && nv->number <= 1e9)) return true;
    const long long n = static_cast<long long>(nv->number);
    auto text = [&](const char* k) {
        const json::Value* v = m.Get(k);
        return v && v->IsString() ? v->string : std::string();
    };
    if (t->string == "rtc.offer") {
        DropDirect(false);
        if (role_ != Role::Owner && !offers_.Take(Now())) {   // each one costs this PC sockets and threads
            SendOverRelay(RtcMessage("rtc.down", n));
            return true;
        }
        directN_ = n;
        directStarted_ = Now();
        peer_ = cfg_.direct();
        const bool ok = peer_ && peer_->Start(text("sdp"), [gen = ++directGen_, sink = hooks_.directEvent](DirectPeer::Event ev) { sink(gen, std::move(ev)); });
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
void PhoneLink::OnRelayHello(const std::string& frame) {
    if (role_ == Role::Waiting) return;
    json::Value h;
    json::Error e;
    if (frame.size() < 2 || !json::Parse(std::string_view(frame).substr(1), &h, &e) || !h.IsObject()) return;
    const json::Value* keep = h.Get("direct");
    const bool named = keep && keep->IsNumber() && keep->number >= 0 && keep->number <= 1e9;
    const long long n = named ? static_cast<long long>(keep->number) : -1;
    if (peer_ && (!named || n != directN_)) DropDirect(false);
    if (!peer_ && named) SendOverRelay(RtcMessage("rtc.down", n));
}

void PhoneLink::OnDirect(uint64_t gen, const DirectPeer::Event& e) {
    if (!peer_ || gen != directGen_) return;
    switch (e.kind) {
        case DirectPeer::Event::Kind::Answer:
            SendOverRelay(jm::Obj().Str("type", "rtc.answer").Int("n", directN_).Str("sdp", e.data).End());
            break;
        case DirectPeer::Event::Kind::Candidate:
            SendOverRelay(jm::Obj().Str("type", "rtc.ice").Int("n", directN_).Str("candidate", e.data).Str("mid", e.mid).End());
            break;
        case DirectPeer::Event::Kind::Keyframe:
            hooks_.keyframe();
            break;
        case DirectPeer::Event::Kind::Bitrate:
            hooks_.bitrate(e.kbps);
            break;
        case DirectPeer::Event::Kind::Closed:
            Log("direct: closed");
            DropDirect(true);
            break;
        case DirectPeer::Event::Kind::Frame: {
            if (role_ != Role::Owner && !frames_.Take(Now())) break;
            Identity id{keys.helper, keys.device, {}, 0};   // no pairing this way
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
                if (t && t->IsString() && t->string == "video") {
                    const json::Value* on = m.Get("on");
                    hooks_.video(on && on->IsBool() && on->boolean);
                } else {
                    hooks_.app(out);
                }
            }
            break;
        }
    }
}

// A frame from the relay.
void PhoneLink::OnFrame(const std::string& frame) {
    if (role_ == Role::Door) return OnKnock(frame);
    if (role_ != Role::Owner && !frames_.Take(Now())) return;
    Identity id{keys.helper, keys.device, secret_, expires_};
    std::string out;
    bool paired = false;
    const Channel::Result r = channel_.OnFrame(frame, id, Now(), &out, &paired);
    if (r == Channel::Result::Hello || r == Channel::Result::Refused) {
        if (paired) {
            const std::string was = std::move(keys.device);
            keys.device = id.device;
            CloseCode();
            hooks_.paired(was);
        }
        relay_.SendFrame(out);
        if (paired) ownJoinDue_ = true;
        if (r == Channel::Result::Hello) hooks_.hello(), OnRelayHello(frame);
    } else if (r == Channel::Result::Message) {
        if (!OnSignal(out)) hooks_.app(out);
        SwitchToOwnJoin();
    }
}

// Nothing is read at the door but a hello, and every one starts from the same: the door keeps no phone, and no phone spends
// its secret.
void PhoneLink::OnKnock(const std::string& frame) {
    if (frame.empty() || frame[0] != 1 || !hellos_.Take(Now())) return;
    Identity id{keys.helper, {}, secret_, expires_};
    std::string out;
    bool paired = false;
    const Channel::Result r = channel_.OnFrame(frame, id, Now(), &out, &paired);
    if (r == Channel::Result::Ignored) return;
    ++knockGen_;   // an answer still owed to the phone before is not for this one
    relay_.SendFrame(out);
    if (r == Channel::Result::Hello && paired) hooks_.knock(id.device, knockGen_);
}

bool PhoneLink::Answer(uint64_t gen, const std::string& message) {
    if (gen != knockGen_ || !channel_.Up()) return false;
    SendOverRelay(message);
    return true;
}

// After pairing, the link's J is shut out of the room once the phone has shown it is paired (its first message: the
// app has stored the PC by then, so being refused the link's J sends it straight back with its own), or has gone.
void PhoneLink::SwitchToOwnJoin() {
    if (!ownJoinDue_) return;
    ownJoinDue_ = false;
    if (OwnJoin()) Start();
}

void PhoneLink::OnRelay(uint64_t gen, const Relay::Event& e) {
    if (gen != relayGen_) return;
    switch (e.kind) {
        case Relay::Event::Kind::Joined:
            relayUp_ = true;
            phoneHere_ = e.peer;
            relayError_.clear();
            break;
        case Relay::Event::Kind::Peer:
            phoneHere_ = e.peer;
            // Whoever is there now starts with its own hello.
            channel_.Reset();
            if (!e.peer) SwitchToOwnJoin();
            break;
        case Relay::Event::Kind::Frame:
            phoneHere_ = true;
            OnFrame(e.data);
            break;
        case Relay::Event::Kind::Error:
            relayError_ = e.data;
            break;
        case Relay::Event::Kind::Down:
            if (relayUp_) downSince_ = Now();
            relayUp_ = phoneHere_ = false;
            channel_.Reset();
            break;
    }
}
}  // namespace melange::launcher::phone
