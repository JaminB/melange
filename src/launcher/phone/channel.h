#pragma once
// The helper's end of the secure channel (docs/phone-protocol.md section 3). It turns binary frames into app messages
// and back, and knows nothing about what carries them: the relay today, a data channel later (section 8). Each transport
// has its own Channel, so its own keys and counters.
#include <cstdint>
#include <string>
#include <string_view>

#include "launcher/phone/crypto.h"

namespace melange::launcher::phone {

// Whatever carries frames to the phone.
class FrameTransport {
public:
    virtual ~FrameTransport() = default;
    virtual bool SendFrame(const std::string& frame) = 0;
};

constexpr size_t kMaxFrame = 65536;

struct Identity {
    crypto::KeyPair helper;       // this PC's static key
    std::string device;           // the paired phone's static public key (65 bytes), "" before the first pairing
    std::string pairSecret;       // the one-time pairing secret (16 bytes), "" when none was issued or it was used
    uint64_t pairExpiresMs = 0;   // on the clock passed to OnFrame
};

class Channel {
public:
    // The channel's fixed inputs for tests (the vectors): empty = fresh.
    struct Fixed {
        crypto::KeyPair eph;
        std::string nonce;
    };
    enum class Result {
        Ignored,   // junk, a replay, a bad tag: nothing to do
        Hello,     // a hello was answered (*reply is the frame to send back); the session is up
        Refused,   // a hello was refused (*reply says why)
        Message,   // *reply holds the app message (JSON text)
    };
    // `id` is updated by a first pairing: the device is stored and the secret spent (*paired = true).
    Result OnFrame(std::string_view frame, Identity& id, uint64_t nowMs, std::string* reply, bool* paired, const Fixed* fixed = nullptr);
    bool Up() const { return !send_.empty(); }
    // A data frame for one app message; "" before a hello or when it would be over the frame limit.
    std::string Seal(std::string_view message);
    void Reset();
    const std::string& SendKey() const { return send_; }
    const std::string& ReceiveKey() const { return receive_; }

private:
    Result OnHello(std::string_view json, Identity& id, uint64_t nowMs, std::string* reply, bool* paired, const Fixed* fixed);

    std::string send_, receive_;   // kH2P, kP2H
    uint64_t sent_ = 0, received_ = 0;
};
}  // namespace melange::launcher::phone
