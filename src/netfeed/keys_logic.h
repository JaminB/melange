#pragma once
// netfeed keys (Melange 0.18.0), the pure parts: finding a pasted key in clipboard text, the hint Lua may see, and the
// shape of the SEC contact. No game, no clipboard, no DPAPI: netfeed_selftest tests them offline.
#include <string>
#include <string_view>

#include "netfeed/logic.h"

namespace melange::netfeed::keys {
// A run of key-ish characters (letters, digits, '-', '_'): text around a key ("key = abc...", quotes, a URL query) splits
// into runs, so the key is found without the source's anchored pattern needing to know about the rest.
inline bool IsRunChar(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_'; }

// The first run of `text` that matches `pattern` as a whole (the source's key pattern, e.g. "^[0-9a-f]{32}$"), or "".
// Text longer than `cap` bytes is cut. A bad pattern finds nothing.
inline std::string FindKey(std::string_view text, std::string_view pattern, size_t cap = 16384) {
    if (pattern.empty()) return {};
    const rx::Prog prog = rx::Compile(pattern);
    if (!prog.ok) return {};
    if (text.size() > cap) text = text.substr(0, cap);
    size_t i = 0;
    while (i < text.size()) {
        if (!IsRunChar(text[i])) {
            ++i;
            continue;
        }
        size_t j = i;
        while (j < text.size() && IsRunChar(text[j])) ++j;
        if (j - i <= 128 && rx::Match(prog, text.substr(i, j - i))) return std::string(text.substr(i, j - i));
        i = j;
    }
    return {};
}

// What pasteKey tells Lua: an ellipsis and the last four characters ("…ab12"), enough to recognise a key, never a usable part.
inline std::string Hint(std::string_view key) {
    const size_t n = key.size() < 8 ? 0 : 4;  // a key under 8 characters shows nothing of itself
    return std::string("\xE2\x80\xA6") + std::string(key.substr(key.size() - n));
}

// The SEC contact is a name or an email in a User-Agent header: printable ASCII, 3 to 120 characters, with a visible character.
inline constexpr const char* kContactRegex = "[ -~]{3,120}";
inline constexpr const char* kContactMessage = "Use a name or an email address: 3 to 120 plain characters (letters, digits, punctuation).";
inline bool ValidContact(std::string_view c) {
    if (c.size() < 3 || c.size() > 120) return false;
    bool visible = false;
    for (char ch : c) {
        if (ch < 0x20 || ch > 0x7e) return false;
        if (ch != ' ') visible = true;
    }
    return visible;
}
}  // namespace melange::netfeed::keys
