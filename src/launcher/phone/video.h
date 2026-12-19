#pragma once
// Live video of the game window (docs/phone-protocol.md section 9) as the helper sees it: a source of H.264 access units
// for one viewer. video_host.cpp is the real one: it runs Melange.exe --phone-capture (video_capture.cpp) as a child and
// reads the units from its pipe. The self-test stands in its own.
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace melange::launcher::phone {
constexpr int kVideoStartKbps = 2500, kVideoMinKbps = 600, kVideoMaxKbps = 4000, kVideoSlowKbps = 500;

// The child's output: a stream of records, each a 13 byte header (payload size, type, time in microseconds; all
// little-endian) and the payload. 'F': one access unit, Annex B. 'S': a line of plain text for the log.
// 'M': the game's window was minimised ("1") or restored ("0").
// 'X': it is stopping, payload "no_window", "failed" (no video on this PC) or "next": this encoder does not work, so a new
// process should try the next one (an encoder that stalls can leave its driver unusable in the process that opened it).
constexpr size_t kVideoHeader = 13;
constexpr uint32_t kVideoMaxUnit = 4u << 20;

class VideoSource {
public:
    struct Event {
        enum class Kind { Unit, Note, Stopped, Minimised } kind;
        std::string data;     // Unit: the access unit; Note: the line; Stopped: "no_window" or "failed"; Minimised: "1" or "0"
        uint64_t ptsUs = 0;
    };
    using Sink = std::function<void(Event)>;   // on the source's own thread

    virtual ~VideoSource() = default;          // stops it and ends the calls to `sink`
    virtual bool Start(int kbps, Sink sink) = 0;
    virtual void Keyframe() = 0;
    virtual void Bitrate(int kbps) = 0;
};
// Empty: this helper offers no video.
using VideoFactory = std::function<std::unique_ptr<VideoSource>()>;

// video_host.cpp. `exe` is this program; the window is that of <gameDir>\WormsMayhem.exe and no other.
VideoFactory CaptureVideo(std::wstring exe, std::wstring gameDir);
// video_capture.cpp: the body of Melange.exe --phone-capture --game <dir> [--kbps n] [--encoder n | --software]. Encoder 0
// is the best; the software one is the last.
int CaptureMain(const std::vector<std::wstring>& args);
}  // namespace melange::launcher::phone
