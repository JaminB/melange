#pragma once
// Live video for every phone that watches (docs/phone-protocol.md sections 9 and 15): the window is captured and encoded
// once, and the pictures go to each viewer's own direct connection. The lowest of the viewers' estimates sets the rate, and
// a viewer whose line is too slow is dropped by itself. On the helper's thread but for the pictures, which go from the
// source's own thread straight to the connections.
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "launcher/phone/direct.h"
#include "launcher/phone/video.h"

namespace melange::launcher::phone {
struct HelperConfig;
class PhoneLink;

class VideoShare {
public:
    // From the source's thread: to be handed back to OnEvent on the helper's. `link`: the viewer it is about, 0 for all.
    using Push = std::function<void(uint64_t gen, uint64_t link, VideoSource::Event)>;
    VideoShare(const HelperConfig& cfg, Push push) : cfg_(cfg), push_(std::move(push)) {}
    ~VideoShare() {
        Release();
        if (closer_.joinable()) closer_.join();
    }

    // Guests see the window only while a local match is on (protocol section 15): what else it shows is the owner's.
    void AllowGuests(bool on);

    // `id` names the link. `guest`: what it asks for may not cost the other viewers much.
    void Want(uint64_t id, PhoneLink& link, bool guest, bool on);
    void Leave(uint64_t id);   // its direct connection is about to go; nothing is sent on it once this returns
    void Keyframe(uint64_t id);
    void Bitrate(uint64_t id, int kbps);
    void OnEvent(uint64_t gen, uint64_t id, const VideoSource::Event& e);
    void Tend(uint64_t now);

private:
    struct Viewer {
        PhoneLink* link = nullptr;
        bool guest = false, wanted = false;
        bool dead = false;        // not again on this connection
        bool watching = false;    // the pictures go to it
        bool live = false;        // ... and the first has
        int estimate = 0;
        uint64_t estimateAt = 0, farFrom = 0;   // farFrom: a guest's estimate is far below the others' since
        uint64_t low = 0, lowFrom = 0;   // since when its estimate is low, and what had been sent by then
        std::shared_ptr<std::atomic<uint64_t>> sent;
    };
    // Whom the source's thread sends to. The lock is held while it does: after a removal nothing more is sent there.
    struct Fan {
        struct To {
            uint64_t id;
            DirectPeer* peer;
            std::shared_ptr<std::atomic<uint64_t>> sent;
            bool first = true;
        };
        std::mutex mx;
        std::vector<To> to;
    };

    std::vector<uint64_t> Ids() const;   // telling a phone may drop it: walked by id, not by iterator
    Viewer* Find(uint64_t id);
    void Tell(uint64_t id, bool on, const char* why);
    void TellOn(uint64_t id) { Tell(id, true, minimised_ ? "minimised" : "ok"); }
    void Attach(uint64_t id, Viewer& v);
    void Detach(uint64_t id, Viewer& v);
    void Fresh(bool guest);              // a key frame, soon for a guest
    void StopIfUnwatched(bool linger);   // linger: a guest was the last, and may be back in a moment
    void Release();                      // the capture ends, on a thread of its own: a slow child holds nobody up
    int Reference(uint64_t id) const;    // what a guest's line is measured by: the owner's, or the best of the others'
    int Lowest(uint64_t now) const;      // what the viewers' lines take; 0: nobody has said
    void GiveUp(uint64_t id, Viewer& v, const char* line);   // its line is too slow: back to the map
    void StopAll(const std::string& why);

    const HelperConfig& cfg_;
    Push push_;
    std::map<uint64_t, Viewer> viewers_;
    std::shared_ptr<Fan> fan_ = std::make_shared<Fan>();
    std::unique_ptr<VideoSource> source_;
    std::thread closer_;                 // one at a time: no capture starts while another is ending
    std::atomic<bool> closing_{false};
    std::map<uint64_t, uint64_t> barred_;   // guests whose line was too slow -> until when, whatever connection they come with
    bool guestsMay_ = false;
    uint64_t lingerUntil_ = 0;
    uint64_t gen_ = 0, nextAt_ = 0, startedAt_ = 0, keyAt_ = 0;
    bool minimised_ = false, keyDue_ = false;
    int kbps_ = 0;
};
}  // namespace melange::launcher::phone
