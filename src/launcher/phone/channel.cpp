#include "launcher/phone/channel.h"

#include "tools/json_mini.h"
#include "tools/json_read.h"

namespace melange::launcher::phone {
namespace {
std::string Counter(uint64_t n) {
    std::string s(8, '\0');
    for (int i = 7; i >= 0; --i, n >>= 8) s[static_cast<size_t>(i)] = static_cast<char>(n & 0xff);
    return s;
}
std::string Iv(std::string_view counter) { return std::string(4, '\0') + std::string(counter); }
const std::string kAad(1, '\x02');

std::string HelloFrame(const std::string& json) { return std::string(1, '\x01') + json; }

bool Field(const json::Value& o, const char* k, size_t len, std::string* out) {
    const json::Value* v = o.Get(k);
    return v && v->IsString() && crypto::UnB64(v->string, out) && out->size() == len;
}
}  // namespace

void Channel::Reset() {
    send_.clear();
    receive_.clear();
    sent_ = received_ = 0;
}

std::string Channel::Seal(std::string_view message) {
    if (!Up() || message.size() + 25 > kMaxFrame) return {};
    const std::string ctr = Counter(sent_ + 1);
    std::string sealed;
    if (!crypto::Seal(send_, Iv(ctr), kAad, message, &sealed)) return {};
    ++sent_;
    return kAad + ctr + sealed;
}

Channel::Result Channel::OnFrame(std::string_view frame, Identity& id, uint64_t nowMs, std::string* reply, bool* paired, const Fixed* fixed) {
    reply->clear();
    *paired = false;
    if (frame.size() < 2 || frame.size() > kMaxFrame) return Result::Ignored;
    if (frame[0] == 1) return OnHello(frame.substr(1), id, nowMs, reply, paired, fixed);
    if (frame[0] != 2 || !Up() || frame.size() < 25) return Result::Ignored;
    uint64_t n = 0;
    for (size_t i = 1; i <= 8; ++i) n = n << 8 | static_cast<unsigned char>(frame[i]);
    if (n <= received_) return Result::Ignored;
    if (!crypto::Open(receive_, Iv(frame.substr(1, 8)), kAad, frame.substr(9), reply)) return Result::Ignored;
    received_ = n;
    return Result::Message;
}

Channel::Result Channel::OnHello(std::string_view text, Identity& id, uint64_t nowMs, std::string* reply, bool* paired, const Fixed* fixed) {
    auto refuse = [&](const char* why) {
        *reply = HelloFrame(jsonmini::Obj().Int("v", 1).Str("error", why).End());
        return Result::Refused;
    };
    json::Value h;
    json::Error je;
    if (text.size() > 4096 || !json::Parse(text, &h, &je) || !h.IsObject()) return Result::Ignored;
    const json::Value* v = h.Get("v");
    if (!v || !v->IsNumber()) return Result::Ignored;
    if (v->number != 1) return refuse("version");
    std::string device, eph, nonce, mac;
    if (!Field(h, "device", 65, &device) || !Field(h, "eph", 65, &eph) || !Field(h, "nonce", 16, &nonce)) return Result::Ignored;

    const bool known = !id.device.empty() && device == id.device;
    bool pairing = false;
    if (h.Get("pair")) {
        if (!Field(h, "pair", 32, &mac)) return Result::Ignored;
        const bool live = !id.pairSecret.empty() && nowMs < id.pairExpiresMs;
        if (live && crypto::Equal(mac, crypto::Hmac(id.pairSecret, "melange-pair-v1" + device + eph + nonce))) pairing = true;
        // A phone that paired but never saw the answer sends `pair` again: its stored key is what counts.
        else if (!known) return refuse("expired");
    } else if (!known) {
        return refuse("unpaired");
    }

    Fixed mine = fixed ? *fixed : Fixed{};
    if (mine.eph.priv.empty() && !crypto::Generate(&mine.eph)) return Result::Ignored;
    if (mine.nonce.empty()) mine.nonce = crypto::Random(16);
    std::string ee, ss;
    if (!crypto::Ecdh(mine.eph, eph, &ee) || !crypto::Ecdh(id.helper, device, &ss)) return Result::Ignored;
    const std::string okm = crypto::Hkdf(ee + ss, nonce + mine.nonce, "melange-phone-v1", 64);
    if (okm.size() != 64) return Result::Ignored;

    Reset();
    receive_ = okm.substr(0, 32);
    send_ = okm.substr(32);
    if (pairing) {
        id.device = device;
        id.pairSecret.clear();
        id.pairExpiresMs = 0;
        *paired = true;
    }
    const std::string confirm = crypto::Hmac(send_, "confirm" + device + eph + mine.eph.pub);
    *reply = HelloFrame(jsonmini::Obj().Int("v", 1).Str("eph", crypto::B64(mine.eph.pub)).Str("nonce", crypto::B64(mine.nonce)).Str("confirm", crypto::B64(confirm)).End());
    return Result::Hello;
}
}  // namespace melange::launcher::phone
