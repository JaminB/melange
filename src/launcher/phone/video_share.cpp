#include "launcher/phone/video_share.h"

#include <windows.h>

#include <algorithm>
#include <cstdlib>

#include "launcher/phone/helper.h"
#include "launcher/phone/log.h"
#include "launcher/phone/phone_link.h"
#include "tools/json_mini.h"

namespace melange::launcher::phone {
namespace {
uint64_t Now() { return GetTickCount64(); }
// A guest's phone alone starts the capture, and makes everybody's picture start afresh, no more often than this.
constexpr uint64_t kGuestStartMs = 2000, kGuestKeyMs = 500;
}  // namespace

std::vector<uint64_t> VideoShare::Ids() const {
    std::vector<uint64_t> out;
    for (const auto& [id, v] : viewers_) out.push_back(id);
    return out;
}

VideoShare::Viewer* VideoShare::Find(uint64_t id) {
    const auto it = viewers_.find(id);
    return it == viewers_.end() ? nullptr : &it->second;
}

void VideoShare::Tell(uint64_t id, bool on, const char* why) {
    if (const Viewer* v = Find(id); v && v->link->DirectActive()) v->link->Send(jsonmini::Obj().Str("type", "video").Bool("on", on).Str("why", why).End());
}

void VideoShare::Attach(uint64_t id, Viewer& v) {
    v.watching = true;
    v.live = false;
    v.estimate = 0;
    v.low = 0;
    v.sent = std::make_shared<std::atomic<uint64_t>>(0);
    std::lock_guard lk(fan_->mx);
    fan_->to.push_back({id, v.link->Peer(), v.sent});
}

void VideoShare::Detach(uint64_t id, Viewer& v) {
    if (!v.watching) return;
    v.watching = v.live = false;
    std::lock_guard lk(fan_->mx);
    std::erase_if(fan_->to, [&](const Fan::To& t) { return t.id == id; });
}

void VideoShare::StopIfUnwatched() {
    if (std::any_of(viewers_.begin(), viewers_.end(), [](const auto& v) { return v.second.watching; })) return;
    source_.reset();
    keyDue_ = false;
}

void VideoShare::Fresh(bool guest) {
    if (!source_) return;
    if (guest && keyAt_ && Now() - keyAt_ < kGuestKeyMs) {
        keyDue_ = true;
        return;
    }
    keyDue_ = false;
    keyAt_ = Now();
    source_->Keyframe();
}

void VideoShare::Want(uint64_t id, PhoneLink& link, bool guest, bool on) {
    Viewer& v = viewers_[id];
    v.link = &link;
    v.guest = guest;
    v.wanted = on;
    if (!on) {
        if (v.watching) Log("video: a phone stopped watching");
        Detach(id, v);
        StopIfUnwatched();
        Tell(id, false, "off");
    } else if (!cfg_.video || !link.Peer() || !link.Peer()->VideoNegotiated() || v.dead) {
        v.wanted = false;
        Tell(id, false, "off");
    } else if (v.watching) {
        Fresh(guest);
        if (v.live) TellOn(id);
    } else if (!guest) {
        nextAt_ = 0;   // at the next turn of the loop
    }
}

void VideoShare::Leave(uint64_t id) {
    Viewer* v = Find(id);
    if (!v) return;
    Detach(id, *v);
    viewers_.erase(id);
    StopIfUnwatched();
}

void VideoShare::StopAll(const std::string& why) {
    source_.reset();
    keyDue_ = false;
    Log("video: stopped, " + why);
    const bool again = why == "no_window";
    if (again) nextAt_ = Now() + static_cast<uint64_t>(cfg_.videoRetryMs);
    for (const uint64_t id : Ids()) {
        Viewer* v = Find(id);
        if (!v || !v->watching) continue;
        Detach(id, *v);
        v->dead = !again;   // once per connection
        Tell(id, false, again ? "no_window" : "failed");
    }
}

void VideoShare::OnEvent(uint64_t gen, uint64_t id, const VideoSource::Event& e) {
    if (!source_ || gen != gen_) return;
    switch (e.kind) {
        case VideoSource::Event::Kind::Unit:
            if (Viewer* v = Find(id); v && v->watching) {
                v->live = true;
                Log("video: sending");
                Fresh(v->guest);   // the first may have gone before the phone was listening
                TellOn(id);
            }
            break;
        case VideoSource::Event::Kind::Minimised:
            minimised_ = e.data == "1";
            for (const uint64_t one : Ids())
                if (const Viewer* v = Find(one); v && v->live) TellOn(one);
            break;
        case VideoSource::Event::Kind::Note:
            Log("video: " + e.data.substr(0, 200));
            break;
        case VideoSource::Event::Kind::Stopped:
            StopAll(e.data == "no_window" ? "no_window" : "failed");
            break;
    }
}

void VideoShare::Keyframe(uint64_t id) {
    if (const Viewer* v = Find(id); v && v->watching) Fresh(v->guest);
}

// A viewer's estimate of its line: down with the lowest at once, up with it a step at a time.
void VideoShare::Bitrate(uint64_t id, int kbps) {
    Viewer* v = Find(id);
    if (!source_ || !v || !v->live) return;
    v->estimate = kbps;
    if (kbps >= kVideoSlowKbps) v->low = 0;
    else if (!v->low) v->low = Now(), v->lowFrom = *v->sent;
    for (const auto& [other, x] : viewers_)
        if (x.live && x.estimate > 0) kbps = std::min(kbps, x.estimate);
    int next = kbps_;
    if (kbps < kbps_) next = std::max(kbps, kVideoMinKbps);
    else if (kbps > kbps_ * 11 / 10) next = std::min({kbps_ * 23 / 20, kbps, kVideoMaxKbps});
    if (std::abs(next - kbps_) * 20 < kbps_) return;
    kbps_ = next;
    source_->Bitrate(next);
}

void VideoShare::Tend(uint64_t now) {
    // A low estimate alone says little: the viewer only measures what arrives, and a still picture is next to nothing.
    // The line is too slow when, over the whole time, more was sent than it says it takes.
    for (const uint64_t id : Ids()) {
        Viewer* v = Find(id);
        if (!v || !v->watching || !v->low || now - v->low < static_cast<uint64_t>(cfg_.videoSlowMs)) continue;
        const uint64_t sent = (*v->sent - v->lowFrom) * 8 / std::max<uint64_t>(now - v->low, 1);   // kbit/s
        if (sent >= kVideoMinKbps / 2 && sent > static_cast<uint64_t>(v->estimate)) {
            Log("video: a phone's line is too slow");
            Detach(id, *v);
            v->dead = true;
            StopIfUnwatched();
            Tell(id, false, "slow");
        } else {
            v->low = now, v->lowFrom = *v->sent;
        }
    }
    if (keyDue_) Fresh(true);

    bool owner = false, guest = false;
    auto waits = [](const Viewer& v) { return v.wanted && !v.dead && !v.watching && v.link->DirectActive(); };
    for (const auto& [id, v] : viewers_)
        if (waits(v)) (v.guest ? guest : owner) = true;
    if (!owner && !guest) return;
    const bool fresh = !source_;
    if (fresh && (now < nextAt_ || (!owner && startedAt_ && now - startedAt_ < kGuestStartMs))) return;
    for (auto& [id, v] : viewers_)
        if (waits(v)) Attach(id, v);
    if (!fresh) return Fresh(!owner);   // the new viewer can start only at a key frame

    nextAt_ = 0;
    startedAt_ = now;
    minimised_ = false;
    kbps_ = kVideoStartKbps;
    source_ = cfg_.video();
    const bool ok = source_ && source_->Start(kbps_, [gen = ++gen_, fan = fan_, push = push_](VideoSource::Event ev) {
        if (ev.kind != VideoSource::Event::Kind::Unit) return push(gen, 0, std::move(ev));
        // The units go straight to the tracks; only each viewer's first is told to the helper's own thread.
        std::vector<uint64_t> first;
        {
            std::lock_guard lk(fan->mx);
            for (Fan::To& t : fan->to) {
                if (!t.peer->SendVideo(ev.data, ev.ptsUs)) continue;
                *t.sent += ev.data.size();
                if (t.first) first.push_back(t.id);
                t.first = false;
            }
        }
        for (const uint64_t id : first) push(gen, id, {VideoSource::Event::Kind::Unit, {}, ev.ptsUs});
    });
    if (!ok) StopAll("failed");
}
}  // namespace melange::launcher::phone
