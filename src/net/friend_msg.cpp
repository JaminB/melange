#include "net/friend_msg.h"

#include <windows.h>

#include <algorithm>
#include <map>
#include <vector>

#include "core/log.h"
#include "net/p2p.h"
#include "net/steam.h"

namespace melange::net::friendmsg {
namespace {
constexpr uint8_t kMagic[5] = {'M', 'L', 'F', 'M', 1};
constexpr size_t kMaxPacket = sizeof(kMagic) + kMaxData;
constexpr int kImmediate = 0x04;  // k_EFriendFlagImmediate

// ISteamFriends009: 10 HasFriend. ISteamNetworking005: 3 AcceptP2PSessionWithUser.
void* Accessor(const char* name) {
    HMODULE api = GetModuleHandleW(L"steam_api.dll");
    auto fn = api ? reinterpret_cast<void*(__cdecl*)()>(GetProcAddress(api, name)) : nullptr;
    return fn ? fn() : nullptr;
}

bool IsFriend(uint64_t id) {
    void* f = Accessor("SteamFriends");
    if (!f || !id) return false;
    void** vt = *static_cast<void***>(f);
    return reinterpret_cast<bool(__thiscall*)(void*, uint64_t, int)>(vt[10])(f, id, kImmediate);
}

// A token bucket per user and one for all of them.
class Limit {
public:
    Limit(double burst, double perSecond, double allBurst, double allPerSecond)
        : burst_(burst), rate_(perSecond), allBurst_(allBurst), allRate_(allPerSecond), all_{allBurst, 0} {}
    bool Take(uint64_t id) {
        const ULONGLONG now = GetTickCount64();
        if (users_.size() > 1000) users_.clear();
        Bucket& b = users_.try_emplace(id, Bucket{burst_, now}).first->second;
        Fill(b, now, burst_, rate_);
        Fill(all_, now, allBurst_, allRate_);
        if (b.tokens < 1 || all_.tokens < 1) return false;
        b.tokens -= 1;
        all_.tokens -= 1;
        return true;
    }

private:
    struct Bucket {
        double tokens;
        ULONGLONG at;
    };
    static void Fill(Bucket& b, ULONGLONG now, double burst, double rate) {
        b.tokens = std::min(burst, b.tokens + static_cast<double>(now - b.at) * rate / 1000.0);
        b.at = now;
    }
    double burst_, rate_, allBurst_, allRate_;
    Bucket all_;
    std::map<uint64_t, Bucket> users_;
};

// One card to each of 100 friends at once, and then little.
Limit g_out(4, 0.5, 120, 10), g_in(8, 1, 200, 20);

bool Utf8(std::string_view s) {
    return s.empty() || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), nullptr, 0) > 0;
}

class SessionRequests final : public steam::CallbackBase {
public:
    void Register() { steam::RegisterCallback(this, steam::kP2PSessionRequest); }
    void Run(void* p) override {
        const uint64_t from = *static_cast<const uint64_t*>(p);
        if (!listening || !IsFriend(from)) return;  // not ours to accept (the game has its own handler)
        if (void* n = Accessor("SteamNetworking")) {
            void** vt = *static_cast<void***>(n);
            reinterpret_cast<bool(__thiscall*)(void*, uint64_t)>(vt[3])(n, from);
        }
    }
    void Run(void* p, bool, steam::SteamAPICall) override { Run(p); }
    int GetCallbackSizeBytes() override { return 8; }
    bool listening = false;
} g_requests;

struct Sink {
    bool listening;
    RecvFn fn;
    void* user;
};

void OnPacket(uint64_t from, const uint8_t* p, size_t n, void* user) {
    const Sink& s = *static_cast<const Sink*>(user);
    if (!s.listening || n <= sizeof(kMagic) || n > kMaxPacket || !std::equal(kMagic, kMagic + sizeof(kMagic), p)) return;
    const std::string_view data(reinterpret_cast<const char*>(p) + sizeof(kMagic), n - sizeof(kMagic));
    if (!IsFriend(from) || !g_in.Take(from) || !Utf8(data)) return;
    s.fn(from, data, s.user);
}
}  // namespace

std::string Send(uint64_t to, std::string_view data) {
    if (!p2p::Available()) return "unsupported";
    if (data.empty() || data.size() > kMaxData) return "too_big";
    if (!IsFriend(to)) return "not_friend";
    if (!g_out.Take(to)) return "rate";
    std::vector<uint8_t> packet(kMagic, kMagic + sizeof(kMagic));
    packet.insert(packet.end(), data.begin(), data.end());
    return p2p::Send(to, packet, p2p::SendType::Reliable, kChannel) ? "" : "send_failed";
}

void Poll(bool listening, RecvFn fn, void* user) {
    static bool registered = false;
    if (!registered) {
        if (!GetModuleHandleW(L"steam_api.dll")) return;
        registered = true;
        g_requests.Register();
    }
    g_requests.listening = listening;
    Sink s{listening, fn, user};
    uint64_t oversized = 0;
    p2p::Drain(kChannel, kMaxPacket, &OnPacket, &s, 16, &oversized);
}
}  // namespace melange::net::friendmsg
