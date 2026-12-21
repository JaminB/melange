#pragma once
#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "launcher/phone/social.h"

#pragma comment(lib, "normaliz.lib")

// The names that people at one PC give themselves (docs/phone-protocol.md section 15). The owner decides by a name whom to let
// in, so it must show what it is: nothing invisible in it, and none that looks like another's.
namespace melange::launcher::phone::names {
inline bool In(uint32_t c, uint32_t from, uint32_t to) { return c >= from && c <= to; }

inline bool IsSpace(uint32_t c) {
    return c <= 0x20 || In(c, 0x7F, 0xA0) || c == 0x1680 || In(c, 0x2000, 0x200A) || c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F || c == 0x2800 || c == 0x3000;
}
// Nothing is drawn for these: format characters, fillers, selectors and tags.
inline bool IsHidden(uint32_t c) {
    return c == 0xAD || c == 0x34F || c == 0x61C || c == 0x115F || c == 0x1160 || c == 0x17B4 || c == 0x17B5 || In(c, 0x180B, 0x180F) || In(c, 0x200B, 0x200F) ||
           In(c, 0x202A, 0x202E) || In(c, 0x2060, 0x206F) || c == 0x3164 || In(c, 0xFE00, 0xFE0F) || c == 0xFEFF || c == 0xFFA0 || In(c, 0xFFF0, 0xFFFB) ||
           In(c, 0x1BCA0, 0x1BCA3) || In(c, 0x1D173, 0x1D17A) || In(c, 0xE0000, 0xE0FFF);
}
// Marks that sit on the letter before them.
inline bool IsMark(uint32_t c) { return In(c, 0x300, 0x36F) || In(c, 0x1AB0, 0x1AFF) || In(c, 0x1DC0, 0x1DFF) || In(c, 0x20D0, 0x20FF) || In(c, 0xFE20, 0xFE2F); }
inline bool IsPicture(uint32_t c) { return In(c, 0x203C, 0x2049) || In(c, 0x2122, 0x2BFF) || In(c, 0x3030, 0x3299) || In(c, 0x1F000, 0x1FAFF); }
// Arabic to Sinhala: there the joiners are part of how a word is written.
inline bool Joins(uint32_t c) { return In(c, 0x620, 0xDFF); }

inline std::vector<uint32_t> Points(const std::string& in) {
    std::vector<uint32_t> out;
    for (size_t i = 0; i < in.size();) {
        uint32_t c;
        if (NextCodePoint(in, &i, &c)) out.push_back(c);
        else ++i;
    }
    return out;
}
inline void Append(std::string* s, uint32_t c) {
    auto put = [s](uint32_t b) { s->push_back(static_cast<char>(b)); };
    if (c < 0x80) return put(c);
    if (c < 0x800) return put(0xC0 | c >> 6), put(0x80 | (c & 0x3F));
    if (c < 0x10000) return put(0xE0 | c >> 12), put(0x80 | (c >> 6 & 0x3F)), put(0x80 | (c & 0x3F));
    put(0xF0 | c >> 18), put(0x80 | (c >> 12 & 0x3F)), put(0x80 | (c >> 6 & 0x3F)), put(0x80 | (c & 0x3F));
}

// The name as it is kept and shown, "" for one with nothing to see in it. Two hidden kinds stay where a name is drawn wrong
// without them: what joins an emoji or colours it, and the joiners inside a Persian or Indian word. (Fold passes over them.)
inline std::string Clean(const std::string& in, size_t maxChars) {
    const std::vector<uint32_t> all = Points(in);
    std::vector<uint32_t> out;
    bool space = false, seen = false;
    for (size_t i = 0; i < all.size(); ++i) {
        const uint32_t c = all[i], next = i + 1 < all.size() ? all[i + 1] : 0, last = out.empty() || space ? 0 : out.back();
        if (IsSpace(c)) {
            space = !out.empty();
            continue;
        }
        if (IsHidden(c)) {
            const bool emoji = (c == 0xFE0F && IsPicture(last)) || (c == 0x200D && (IsPicture(last) || last == 0xFE0F) && IsPicture(next));
            const bool word = (c == 0x200C || c == 0x200D) && Joins(last) && Joins(next);
            if (!emoji && !word) continue;
        } else if (IsMark(c)) {
            if (!seen) continue;
        } else {
            seen = true;
        }
        if (out.size() + (space ? 1 : 0) >= maxChars) break;
        if (space) out.push_back(0x20);
        space = false;
        out.push_back(c);
    }
    while (!out.empty() && (out.back() == 0x200C || out.back() == 0x200D || out.back() == 0x20)) out.pop_back();
    std::string s;
    for (const uint32_t c : out) Append(&s, c);
    return s;
}

inline void Lower(std::wstring* w) {
    std::wstring low(w->size(), L'\0');
    if (!w->empty() && LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, w->data(), static_cast<int>(w->size()), low.data(), static_cast<int>(low.size()), nullptr, nullptr, 0) > 0)
        *w = std::move(low);
}
// What a name looks like, as it is written or (`small`) in small letters: a capital may look like another letter than its small
// one (Greek nu: N, v). Never shown.
inline std::wstring Fold(const std::string& name, bool small = false) {
    std::wstring w;
    bool space = false;
    for (const uint32_t c : Points(name)) {
        if (IsHidden(c)) continue;
        if (IsSpace(c)) {
            space = !w.empty();
            continue;
        }
        if (space) w += L' ';
        space = false;
        if (c < 0x10000) w += static_cast<wchar_t>(c);
        else w += static_cast<wchar_t>(0xD7C0 + (c >> 10)), w += static_cast<wchar_t>(0xDC00 | (c & 0x3FF));
    }
    if (w.empty()) return w;
    // Full-width and "fancy" letters become plain ones, and a letter with its accent is one character.
    if (const int room = NormalizeString(NormalizationKC, w.data(), static_cast<int>(w.size()), nullptr, 0); room > 0) {
        std::wstring n(static_cast<size_t>(room), L'\0');
        if (const int len = NormalizeString(NormalizationKC, w.data(), static_cast<int>(w.size()), n.data(), room); len > 0) n.resize(static_cast<size_t>(len)), w = std::move(n);
    }
    if (small) Lower(&w);
    static constexpr std::pair<const wchar_t*, const wchar_t*> kLooks[] = {
        {L"\u0410\u0412\u0415\u041A\u041C\u041D\u041E\u0420\u0421\u0422\u0423\u0425\u0406\u0408\u0405\u04AE\u04BA\u04C0\u0417\u0500\u051A\u051C", L"ABEKMHOPCTYXIJSYHI3DQW"},   // Cyrillic
        {L"\u0430\u0432\u0435\u043A\u043C\u043D\u043E\u0440\u0441\u0442\u0443\u0445\u0456\u0458\u0455\u04AF\u04BB\u04CF\u0437\u0501\u051B\u051D", L"abekmhopctyxijsyhl3dqw"},
        {L"\u0401\u0451\u0407\u0457", L"\u00CB\u00EB\u00CF\u00EF"},
        {L"\u0391\u0392\u0395\u0396\u0397\u0399\u039A\u039C\u039D\u039F\u03A1\u03A4\u03A5\u03A7", L"ABEZHIKMNOPTYX"},                                       // Greek
        {L"\u03B1\u03B2\u03B5\u03B7\u03B9\u03BA\u03BC\u03BD\u03BF\u03C1\u03C4\u03C5\u03C7\u03C9", L"abenikuvoptuxw"},
        {L"\u03C2\u0131\u0251\u0261\u01C0", L"\u03C3iagl"},
    };
    for (wchar_t& c : w)
        for (const auto& [from, to] : kLooks)
            if (const wchar_t* at = wcschr(from, c)) {
                c = to[at - from];
                break;
            }
    Lower(&w);
    for (wchar_t& c : w) c = c == L'i' || c == L'1' || c == L'|' ? L'l' : c == L'0' ? L'o' : c;   // "Bill" and "BiII"
    return w;
}

// May be taken for each other.
inline bool Alike(const std::string& a, const std::string& b) { return Fold(a) == Fold(b) || Fold(a, true) == Fold(b, true); }

// What the apps call people by themselves: "Host", "You" and "Player N".
enum class Is { Free, Word, Player };
inline Is Reserved(const std::string& name) {
    std::wstring f = Fold(name);
    std::erase_if(f, [](wchar_t c) { return c < 0x80 && !((c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9')); });
    if (f == L"host" || f == L"you") return Is::Word;
    if (f.rfind(L"player", 0) == 0 && std::all_of(f.begin() + 6, f.end(), [](wchar_t c) { return (c >= L'0' && c <= L'9') || c == L'l' || c == L'o'; })) return Is::Player;
    return Is::Free;
}
// The label for this name that none of `taken` looks like: the name, or with a number after it.
inline std::string Distinct(const std::string& name, size_t maxChars, const std::vector<std::string>& taken) {
    const Is is = Reserved(name);
    for (int n = is == Is::Free ? 1 : 2;; ++n) {
        // "Player 2" with a 2 after it, or "Player", must not read as another player's number.
        const std::string after = n == 1 ? std::string() : is == Is::Player ? " (" + std::to_string(n) + ")" : " " + std::to_string(n);
        const std::string label = Clean(name, maxChars - after.size()) + after;
        if (std::none_of(taken.begin(), taken.end(), [&](const std::string& t) { return Alike(t, label); })) return label;
    }
}
}  // namespace melange::launcher::phone::names
