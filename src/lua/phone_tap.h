#pragma once
// The tap on the paired phone that counts as the click wum.ai.ask needs (docs/phone-protocol.md section 13). Core makes one
// as it enters a mod's phone method (wum_web.cpp) and takes it back as the method returns: it is for that mod and that
// call only, for one wum.ai.ask, and at most 2 s old (a fault that skips the destructor leaves nothing usable behind).
// No Lua function makes, keeps or reads one, and only wum.ai.ask looks at it. Main thread only.
#include <windows.h>

#include <string>

namespace melange::sandbox::phonetap {
inline constexpr ULONGLONG kMaxAgeMs = 2000;
inline std::string g_mod;   // "" = no tap
inline ULONGLONG g_at = 0;

class Grant {
public:
    explicit Grant(const std::string& mod) {
        g_mod = mod;
        g_at = GetTickCount64();
    }
    ~Grant() { g_mod.clear(); }
    Grant(const Grant&) = delete;
    Grant& operator=(const Grant&) = delete;
};

// True once for the mod the tap was delivered to.
inline bool Take(const std::string& mod) {
    const bool mine = !mod.empty() && g_mod == mod;
    const bool fresh = GetTickCount64() - g_at <= kMaxAgeMs;
    if (mine) g_mod.clear();
    return mine && fresh;
}
}  // namespace melange::sandbox::phonetap
