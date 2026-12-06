#include "core/secrets.h"

#include <windows.h>
#include <wincrypt.h>

#include <cctype>
#include <cstring>
#include <mutex>
#include <vector>


namespace melange::secrets {
namespace {
constexpr size_t kMaxPlain = 400;  // keeps "dpapi:<base64>" well under the 1000 characters ini.set and the ini reader allow

struct Rule {
    std::string section, key;
};
std::mutex& Mx() {
    static std::mutex m;
    return m;
}
std::vector<Rule>& Rules() {
    // Melange.exe has no modules to register their keys, so every secret key a 0.18 feature declares is known here.
    static std::vector<Rule> r = {{"Thumper", "GrantSalt"}, {"AI", "ApiKey"}, {"NetKeys", "*"}, {"NetFeeds", "SecContact"}};
    return r;
}

char Low(char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); }

bool Glob(std::string_view pat, std::string_view s) {
    size_t p = 0, i = 0, star = std::string_view::npos, mark = 0;
    while (i < s.size()) {
        if (p < pat.size() && (pat[p] == '?' || Low(pat[p]) == Low(s[i]))) {
            ++p, ++i;
        } else if (p < pat.size() && pat[p] == '*') {
            star = p++;
            mark = i;
        } else if (star != std::string_view::npos) {
            p = star + 1;
            i = ++mark;
        } else {
            return false;
        }
    }
    while (p < pat.size() && pat[p] == '*') ++p;
    return p == pat.size();
}

const char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string B64(const unsigned char* d, size_t n) {
    std::string o;
    o.reserve((n + 2) / 3 * 4);
    for (size_t i = 0; i < n; i += 3) {
        unsigned v = static_cast<unsigned>(d[i]) << 16 | (i + 1 < n ? static_cast<unsigned>(d[i + 1]) << 8 : 0u) |
                     (i + 2 < n ? static_cast<unsigned>(d[i + 2]) : 0u);
        o += kB64[v >> 18 & 63];
        o += kB64[v >> 12 & 63];
        o += i + 1 < n ? kB64[v >> 6 & 63] : '=';
        o += i + 2 < n ? kB64[v & 63] : '=';
    }
    return o;
}

bool FromB64(std::string_view s, std::vector<unsigned char>* out) {
    out->clear();
    unsigned acc = 0;
    int bits = 0;
    size_t pad = 0;
    for (char c : s) {
        if (c == '=') {
            ++pad;
            continue;
        }
        if (pad) return false;
        const char* p = c ? strchr(kB64, c) : nullptr;
        if (!p) return false;
        acc = acc << 6 | static_cast<unsigned>(p - kB64);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out->push_back(static_cast<unsigned char>(acc >> bits & 0xff));
        }
    }
    return pad <= 2;
}

// A fixed application entropy: a blob made by another program for the same Windows user does not unprotect here.
DATA_BLOB Entropy() {
    static const char kE[] = "melange.secrets.v1";
    DATA_BLOB b;
    b.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(kE));
    b.cbData = sizeof(kE) - 1;
    return b;
}
}  // namespace

bool IsProtectedValue(std::string_view s) { return s.substr(0, kDpapiPrefix.size()) == kDpapiPrefix; }

bool Protect(std::string_view plain, std::string* stored) {
    stored->clear();
    if (plain.empty()) return true;
    if (plain.size() > kMaxPlain) return false;
    DATA_BLOB in;
    in.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(plain.data()));
    in.cbData = static_cast<DWORD>(plain.size());
    DATA_BLOB ent = Entropy(), enc{};
    if (!CryptProtectData(&in, L"Melange", &ent, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &enc)) return false;
    *stored = std::string(kDpapiPrefix) + B64(enc.pbData, enc.cbData);
    LocalFree(enc.pbData);
    return true;
}

bool Unprotect(std::string_view stored, std::string* plain) {
    plain->clear();
    if (!IsProtectedValue(stored)) {
        plain->assign(stored);
        return true;
    }
    std::vector<unsigned char> blob;
    if (!FromB64(stored.substr(kDpapiPrefix.size()), &blob) || blob.empty()) return false;
    DATA_BLOB in;
    in.pbData = blob.data();
    in.cbData = static_cast<DWORD>(blob.size());
    DATA_BLOB ent = Entropy(), out{};
    if (!CryptUnprotectData(&in, nullptr, &ent, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return false;
    plain->assign(reinterpret_cast<const char*>(out.pbData), out.cbData);
    SecureZeroMemory(out.pbData, out.cbData);
    LocalFree(out.pbData);
    return true;
}

void RegisterSecretKey(std::string_view section, std::string_view keyGlob) {
    std::lock_guard lk(Mx());
    for (const Rule& r : Rules())
        if (r.section == section && r.key == keyGlob) return;
    Rules().push_back({std::string(section), std::string(keyGlob)});
}

bool IsSecret(std::string_view section, std::string_view key) {
    std::lock_guard lk(Mx());
    for (const Rule& r : Rules())
        if (Glob(r.section, section) && Glob(r.key, key)) return true;
    return false;
}
}  // namespace melange::secrets
