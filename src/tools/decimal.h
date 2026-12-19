#pragma once
#include <cstdint>
#include <string_view>

namespace melange {
// A whole number in plain decimal digits, such as a Steam id in a message. False for anything else, and for one that does not
// fit: wrapped round, it would name something other than what was checked. Compare the numbers, or std::to_string of them.
inline bool ParseU64(std::string_view s, uint64_t* out) {
    if (s.empty() || s.size() > 20) return false;
    uint64_t v = 0;
    for (const char c : s) {
        if (c < '0' || c > '9') return false;
        const uint64_t d = static_cast<uint64_t>(c - '0');
        if (v > (UINT64_MAX - d) / 10) return false;
        v = v * 10 + d;
    }
    *out = v;
    return true;
}
}  // namespace melange
