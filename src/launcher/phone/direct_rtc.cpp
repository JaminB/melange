#include "launcher/phone/direct_rtc.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>

#include <rtc/rtc.hpp>

#include "launcher/phone/crypto.h"
#include "launcher/phone/log.h"

namespace melange::launcher::phone {
namespace {
// What libdatachannel's threads share with the peer. They never touch the peer itself.
struct State {
    std::mutex mx;
    std::shared_ptr<rtc::DataChannel> dc;
    std::shared_ptr<rtc::Track> video;
    DirectPeer::Sink sink;
    bool closed = false;

    void Emit(DirectPeer::Event e) {
        std::lock_guard lk(mx);
        if (!closed) sink(std::move(e));
    }
};

// Adds a send-only H.264 track when the offer asks to receive one the decoder is sure to take.
void AddVideo(rtc::PeerConnection& pc, rtc::Description& offer, const std::shared_ptr<State>& s) {
    for (int i = 0; i < offer.mediaCount(); ++i) {
        auto entry = offer.media(i);
        auto** media = std::get_if<rtc::Description::Media*>(&entry);
        if (!media || (*media)->type() != "video") continue;
        for (const int pt : (*media)->payloadTypes()) {
            const rtc::Description::Media::RtpMap* map = (*media)->rtpMap(pt);
            if (!map || map->format != "H264") continue;
            std::string fmtp;
            for (const std::string& f : map->fmtps) fmtp += f;
            if (fmtp.find("packetization-mode=1") == std::string::npos || fmtp.find("profile-level-id=42e01f") == std::string::npos) continue;

            const std::string r = crypto::Random(4);
            uint32_t ssrc = 0;
            for (const char c : r) ssrc = ssrc << 8 | static_cast<uint8_t>(c);
            ssrc |= 1u;
            rtc::Description::Video video((*media)->mid(), rtc::Description::Direction::SendOnly);
            video.addH264Codec(pt, fmtp);
            video.addSSRC(ssrc, "melange", "melange", "video");
            auto track = pc.addTrack(video);
            auto rtp = std::make_shared<rtc::RtpPacketizationConfig>(ssrc, "melange", static_cast<uint8_t>(pt), rtc::H264RtpPacketizer::ClockRate);
            auto packetizer = std::make_shared<rtc::H264RtpPacketizer>(rtc::NalUnit::Separator::StartSequence, rtp);
            packetizer->addToChain(std::make_shared<rtc::RtcpSrReporter>(rtp));
            packetizer->addToChain(std::make_shared<rtc::RtcpNackResponder>());
            const std::weak_ptr<State> weak = s;   // the track is kept by the state
            packetizer->addToChain(std::make_shared<rtc::PliHandler>([weak] {
                if (auto state = weak.lock()) state->Emit({DirectPeer::Event::Kind::Keyframe, {}, {}});
            }));
            packetizer->addToChain(std::make_shared<rtc::RembHandler>([weak](unsigned bps) {
                if (auto state = weak.lock()) state->Emit({DirectPeer::Event::Kind::Bitrate, {}, {}, static_cast<int>(bps / 1000)});
            }));
            track->setMediaHandler(packetizer);
            std::lock_guard lk(s->mx);
            s->video = std::move(track);
            return;
        }
    }
}

class RtcPeer : public DirectPeer {
public:
    RtcPeer(std::string stun, std::string bind) : stun_(std::move(stun)), bind_(std::move(bind)) {}

    ~RtcPeer() override {
        std::shared_ptr<rtc::DataChannel> dc;
        std::shared_ptr<rtc::Track> video;
        {
            std::lock_guard lk(state_->mx);
            state_->closed = true;
            dc = std::move(state_->dc);
            video = std::move(state_->video);
        }
        try {
            if (video) video->close();
            if (dc) {
                dc->resetCallbacks();
                dc->close();
            }
            if (pc_) {
                pc_->resetCallbacks();
                pc_->close();
            }
        } catch (const std::exception&) {
        }
    }

    bool Start(const std::string& offerSdp, Sink sink) override {
        state_->sink = std::move(sink);
        try {
            rtc::Configuration c;
            if (!stun_.empty()) c.iceServers.emplace_back("stun:" + stun_);
            if (!bind_.empty()) c.bindAddress = bind_;
            pc_ = std::make_shared<rtc::PeerConnection>(c);
            const std::shared_ptr<State> s = state_;
            pc_->onLocalDescription([s](rtc::Description d) { s->Emit({Event::Kind::Answer, std::string(d), {}}); });
            pc_->onLocalCandidate([s](rtc::Candidate cand) { s->Emit({Event::Kind::Candidate, cand.candidate(), cand.mid()}); });
            pc_->onStateChange([s](rtc::PeerConnection::State st) {
                using S = rtc::PeerConnection::State;
                if (st == S::Disconnected || st == S::Failed || st == S::Closed) s->Emit({Event::Kind::Closed, {}, {}});
            });
            pc_->onDataChannel([s](std::shared_ptr<rtc::DataChannel> dc) {
                if (dc->label() != "melange") return;
                {
                    std::lock_guard lk(s->mx);
                    if (s->closed || s->dc) return;
                    s->dc = dc;
                }
                dc->onClosed([s] { s->Emit({Event::Kind::Closed, {}, {}}); });
                dc->onMessage([s](rtc::message_variant m) {
                    const rtc::binary* b = std::get_if<rtc::binary>(&m);
                    if (b && b->size() <= kMaxFrame)
                        s->Emit({Event::Kind::Frame, std::string(reinterpret_cast<const char*>(b->data()), b->size()), {}});
                });
            });
            rtc::Description offer(offerSdp, rtc::Description::Type::Offer);
            AddVideo(*pc_, offer, state_);
            pc_->setRemoteDescription(offer);
            return true;
        } catch (const std::exception& e) {
            Log(std::string("direct: the phone's offer was not usable: ") + e.what());
            return false;
        }
    }

    void AddCandidate(const std::string& candidate, const std::string& mid) override {
        try {
            if (pc_) pc_->addRemoteCandidate(rtc::Candidate(candidate, mid));
        } catch (const std::exception&) {
            // One candidate that cannot be read: the others still count.
        }
    }

    bool VideoNegotiated() const override {
        std::lock_guard lk(state_->mx);
        return static_cast<bool>(state_->video);
    }

    bool SendVideo(const std::string& au, uint64_t ptsUs) override {
        std::shared_ptr<rtc::Track> track;
        {
            std::lock_guard lk(state_->mx);
            track = state_->video;
        }
        try {
            if (!track || !track->isOpen()) return false;
            track->sendFrame(reinterpret_cast<const std::byte*>(au.data()), au.size(),
                             rtc::FrameInfo(std::chrono::duration<double, std::micro>(static_cast<double>(ptsUs))));
            return true;
        } catch (const std::exception&) {
            return false;
        }
    }

    bool SendFrame(const std::string& frame) override {
        std::shared_ptr<rtc::DataChannel> dc;
        {
            std::lock_guard lk(state_->mx);
            dc = state_->dc;
        }
        try {
            // A queue that only grows is a line that has stopped.
            if (!dc || !dc->isOpen() || dc->bufferedAmount() > 1u << 20) return false;
            dc->send(reinterpret_cast<const std::byte*>(frame.data()), frame.size());
            return true;
        } catch (const std::exception&) {
            return false;
        }
    }

private:
    std::string stun_, bind_;
    std::shared_ptr<State> state_ = std::make_shared<State>();
    std::shared_ptr<rtc::PeerConnection> pc_;
};
}  // namespace

DirectFactory RtcDirect(std::string stunServer, std::string bindAddress) {
    return [stun = std::move(stunServer), bind = std::move(bindAddress)]() -> std::unique_ptr<DirectPeer> {
        return std::make_unique<RtcPeer>(stun, bind);
    };
}

void ShutdownRtc() { rtc::Cleanup().wait_for(std::chrono::seconds(3)); }
}  // namespace melange::launcher::phone
