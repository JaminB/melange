#pragma once
// The direct path to the phone (docs/phone-protocol.md section 8) as the helper sees it: one attempt, made from the
// phone's offer. Its frames are sealed like the relay's, by a Channel of its own. direct_rtc.cpp is the real one
// (builds with MELANGE_PHONE_DIRECT); the self-test stands in its own.
#include <functional>
#include <memory>
#include <string>

#include "launcher/phone/channel.h"

namespace melange::launcher::phone {
class DirectPeer : public FrameTransport {
public:
    struct Event {
        enum class Kind { Answer, Candidate, Frame, Closed, Keyframe, Bitrate } kind;
        std::string data;   // Answer: the SDP; Candidate: the candidate; Frame: the bytes
        std::string mid;    // Candidate
        int kbps = 0;       // Bitrate: what the viewer says it can take
    };
    using Sink = std::function<void(Event)>;   // on any thread

    // False when the offer is unusable. Destroying the peer closes it and ends the calls to `sink`.
    virtual bool Start(const std::string& offerSdp, Sink sink) = 0;
    virtual void AddCandidate(const std::string& candidate, const std::string& mid) = 0;
    // The video track beside the data channel (section 9): whether the offer and the answer have one, and one H.264
    // access unit on it. SendVideo may be called from any thread.
    virtual bool VideoNegotiated() const { return false; }
    virtual bool SendVideo(const std::string& /*accessUnit*/, uint64_t /*ptsUs*/) { return false; }
};
// Empty: this helper does not offer a direct connection.
using DirectFactory = std::function<std::unique_ptr<DirectPeer>()>;
}  // namespace melange::launcher::phone
