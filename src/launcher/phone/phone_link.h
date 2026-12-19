#pragma once
// The link with one phone (docs/phone-protocol.md sections 1 to 3 and 8): its room on the relay, its secure channel, its
// direct connection and its join token. The helper has one for the owner's phone, one for each guest's and one for a
// party's door, which many phones use in turn (section 15); they share nothing but this PC's static key. Everything but the two `*Event` hooks runs on the helper's own thread.
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "launcher/phone/channel.h"
#include "launcher/phone/direct.h"
#include "launcher/phone/relay.h"
#include "launcher/phone/store.h"

namespace melange::launcher::phone {
struct HelperConfig;

// So many at once, refilled at a steady rate: what a guest's phone may cost the others.
class Budget {
public:
    Budget(double burst, double aSecond) : burst_(burst), rate_(aSecond), left_(burst) {}
    bool Take(uint64_t nowMs);

private:
    double burst_, rate_, left_;
    uint64_t at_ = 0;
};

// Whose link it is. Waiting: a guest at the door, whom the owner has not let in.
enum class Role { Owner, Guest, Waiting, Door };

class PhoneLink {
public:
    struct Hooks {
        // On any thread. `gen` names the connection: OnRelay and OnDirect pass over what an earlier one left behind.
        std::function<void(uint64_t gen, Relay::Event)> relayEvent;
        std::function<void(uint64_t gen, DirectPeer::Event)> directEvent;
        std::function<void()> hello;                      // a phone has just connected through the relay: nothing sent before reached this one
        std::function<void(const std::string&)> app;      // one app message
        std::function<void(bool on)> video;               // the phone wants the picture, or not (direct connection only)
        std::function<void()> keyframe;                   // its decoder asks for one
        std::function<void(int kbps)> bitrate;            // what it says its line takes
        std::function<void()> dropping;                   // the direct connection is about to go: nothing may be sent on it after this
        std::function<void(const std::string& was)> paired;   // a phone used the code; `was`: the one before, "" for none
        std::function<void()> save;                       // `keys` changed
        // Door: the phone with this device key has said hello and has its channel. Answer(gen) reaches it and nobody else.
        std::function<void(const std::string& device, uint64_t gen)> knock;
    };
    PhoneLink(const HelperConfig& cfg, Role role, Hooks hooks);
    void SetRole(Role role) { role_ = role; }

    Keys keys;

    // ---- the relay
    void Start();
    void Halt() { relay_.Halt(); }
    void Stop() { relay_.Stop(); }
    bool Running() const { return relay_.Running(); }
    void Tick(uint64_t now);   // the keep-alive, and a direct connection that went quiet
    bool Notify() { return relay_.SendControl(R"({"t":"notify"})"); }
    bool RelayUp() const { return relayUp_; }
    const std::string& RelayError() const { return relayError_; }
    uint64_t DownSince() const { return downSince_; }
    bool Here() const { return (phoneHere_ && channel_.Up()) || directActive_; }

    // ---- the way in
    // The paired phone's own join token in place of the link's (section 1). True: it changed; Start tells the relay.
    bool OwnJoin();
    // A new join token: the relay then refuses the old one, so a phone that held it can no longer get into the room.
    void NewJoin(bool keep);
    // A one-time code. Code() is its link. A guest's says p=2 and g=1: an app that knows nothing of guests refuses it, and does
    // not take this PC for its own.
    void OpenCode(int ms);
    // The door's link, with p=3. Its secret takes any number of phones until then (on GetTickCount64's clock).
    void OpenDoor(const std::string& secret, uint64_t until);
    // To the phone whose knock this was; false when its channel is gone.
    bool Answer(uint64_t gen, const std::string& message);
    void CloseCode() { secret_.clear(), code_.clear(); }
    bool CodeOpen() const { return !secret_.empty(); }
    uint64_t CodeExpires() const { return expires_; }
    const std::string& Code() const { return code_; }
    // The switch to its own token is due (a phone just paired): made now, without telling the relay.
    void SettleJoin() {
        if (ownJoinDue_) ownJoinDue_ = false, OwnJoin();
    }

    // ---- messages
    void Send(const std::string& message);   // the direct way while it is up, else over the relay
    void OnRelay(uint64_t gen, const Relay::Event& e);
    void OnDirect(uint64_t gen, const DirectPeer::Event& e);
    void ResetChannel() { channel_.Reset(); }

    // ---- the direct connection
    bool DirectActive() const { return directActive_; }
    DirectPeer* Peer() const { return peer_.get(); }
    // Nothing more is read from or sent on it after this. tell: the phone does not know yet.
    void DropDirect(bool tell);

private:
    void SendOverRelay(const std::string& message);
    bool OnSignal(const std::string& message);
    void OnRelayHello(const std::string& frame);
    void OnFrame(const std::string& frame);
    void SwitchToOwnJoin();
    void OnKnock(const std::string& frame);
    void WriteCode(const char* kind);

    const HelperConfig& cfg_;
    Role role_;
    Hooks hooks_;
    Relay relay_;
    Channel channel_, directChannel_;     // the relay's and the direct path's
    std::unique_ptr<DirectPeer> peer_;
    uint64_t relayGen_ = 0, downSince_ = 0, expires_ = 0;
    bool relayUp_ = false, phoneHere_ = false;
    bool ownJoinDue_ = false;             // a phone was just paired with the link's J (SwitchToOwnJoin)
    std::string relayError_, secret_, code_;
    bool directActive_ = false;
    long long directN_ = 0;               // the phone's number for this attempt
    uint64_t knockGen_ = 0;
    uint64_t directGen_ = 0, directStarted_ = 0, directHeard_ = 0;
    Budget frames_{120, 30}, offers_{4, 0.3};   // a guest's: the relay's own limits, on the direct path too
    Budget hellos_;                             // a door's
};
}  // namespace melange::launcher::phone
