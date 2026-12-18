#pragma once
// The host's side of the relay (docs/phone-protocol.md section 1): one WebSocket kept up for ever with backoff, the
// join, keep-alive pings, and binary frames both ways. The bytes it carries are sealed elsewhere.
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "launcher/oasislink/ws_client.h"
#include "launcher/phone/channel.h"

namespace melange::launcher::phone {
// wss://host[:port] (ws:// only for this PC, for tests). *path keeps any path prefix.
bool ParseRelayUrl(const std::string& base, const std::string& room, oasislink::WsUrl* out);

class Relay : public FrameTransport {
public:
    struct Event {
        enum class Kind { Joined, Peer, Frame, Error, Down } kind;
        bool peer = false;   // Joined, Peer
        std::string data;    // Frame: the bytes; Error: the code
    };
    using Sink = std::function<void(Event)>;   // on the relay's thread

    ~Relay() override { Stop(); }
    // room, host token and join token as raw bytes.
    bool Start(const std::string& baseUrl, const std::string& room, const std::string& hostToken, const std::string& joinToken, Sink sink);
    void Halt();   // asks it to end; Stop also waits, for as long as a connect attempt under way takes
    void Stop();
    bool Running() const { return thread_.joinable(); }
    bool SendFrame(const std::string& frame) override;
    bool SendControl(const std::string& json);   // a text frame for the relay itself; dropped when not joined
    void Tick(uint64_t nowMs);   // sends the keep-alive ping when due

private:
    void Loop();
    bool Wait(int ms);   // false when stopping

    oasislink::WsUrl url_;
    std::string join_;
    Sink sink_;
    std::thread thread_;
    std::mutex mx_;
    std::condition_variable cv_;
    std::shared_ptr<oasislink::WsClient> ws_;
    bool stop_ = false, joined_ = false;
    uint64_t pingAt_ = 0;
};
}  // namespace melange::launcher::phone
