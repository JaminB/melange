#pragma once
// netfeed's pure logic (Melange 0.18.0), header-only and unit-tested offline (tests/netfeed_selftest.cpp):
// - rx: the small pattern matcher the registry's path and query patterns are written in;
// - path and query validation against a source, and their canonical wire form;
// - the canonical cache key, sha256(id | path | sorted query);
// - the per-source token bucket and the daily quota;
// - the Retry-After and cooldown policy;
// - the consent grant hash.
// No I/O, no clock, no globals: callers pass the time in.
#include <algorithm>
#include <bitset>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#include "netfeed/registry_types.h"
#include "tools/hash.h"

namespace melange::netfeed {

// ---------------------------------------------------------------------------------------------------------------
// rx: a backtracking matcher for the subset of regular expressions the registry uses. Always a full match; a leading
// ^ and a trailing $ are allowed (and expected) but change nothing. Supported: literals, `.`, classes `[...]` with
// ranges and negation, escapes \d \w \s \D \W \S \xHH \n \r \t and escaped punctuation, groups `( | )`, and the
// quantifiers ? * + {n} {n,} {n,m} (m <= 1000). Works on bytes. A match costs at most kRxBudget steps; a pattern that
// would need more fails to match instead of stalling the caller. Patterns come from the registry, never from a mod.
// ---------------------------------------------------------------------------------------------------------------
namespace rx {
constexpr int kRxBudget = 200000;

struct Term;
struct Seq {
    std::vector<Term> terms;
};
struct Term {
    bool group = false;
    std::bitset<256> set;   // !group: the bytes this term matches
    std::vector<Seq> alts;  // group: the alternatives
    int min = 1, max = 1;   // max -1: unbounded
};
struct Prog {
    std::vector<Seq> alts;
    bool ok = false;
    std::string error;
};

namespace detail {
struct Parser {
    std::string_view p;
    size_t i = 0;
    std::string err;
    int depth = 0;

    bool Fail(const char* why) {
        if (err.empty()) err = std::string(why) + " at " + std::to_string(i);
        return false;
    }
    static int Hex(char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    }
    static void AddRange(std::bitset<256>* s, int a, int b) {
        for (int c = a; c <= b; ++c) s->set(static_cast<size_t>(c));
    }
    static void AddClassEscape(std::bitset<256>* s, char e) {
        std::bitset<256> t;
        const char lower = static_cast<char>(e | 0x20);
        if (lower == 'd') AddRange(&t, '0', '9');
        if (lower == 'w') {
            AddRange(&t, '0', '9');
            AddRange(&t, 'A', 'Z');
            AddRange(&t, 'a', 'z');
            t.set('_');
        }
        if (lower == 's')
            for (char c : {' ', '\t', '\r', '\n', '\f', '\v'}) t.set(static_cast<unsigned char>(c));
        if (e == 'D' || e == 'W' || e == 'S') t.flip();
        *s |= t;
    }
    // After a backslash: a class escape into *set (returns true, *single = -1) or one byte (*single).
    bool Escape(std::bitset<256>* set, int* single) {
        if (i >= p.size()) return Fail("dangling backslash");
        const char e = p[i++];
        *single = -1;
        switch (e) {
            case 'd': case 'D': case 'w': case 'W': case 's': case 'S': AddClassEscape(set, e); return true;
            case 'n': *single = '\n'; return true;
            case 'r': *single = '\r'; return true;
            case 't': *single = '\t'; return true;
            case 'f': *single = '\f'; return true;
            case 'v': *single = '\v'; return true;
            case 'x': {
                if (i + 2 > p.size() || Hex(p[i]) < 0 || Hex(p[i + 1]) < 0) return Fail("bad \\x escape");
                *single = Hex(p[i]) * 16 + Hex(p[i + 1]);
                i += 2;
                return true;
            }
            default:
                if ((e >= 'a' && e <= 'z') || (e >= 'A' && e <= 'Z') || (e >= '0' && e <= '9')) return Fail("unknown escape");
                *single = static_cast<unsigned char>(e);
                return true;
        }
    }
    bool Class(std::bitset<256>* out) {  // after '['
        bool neg = false;
        if (i < p.size() && p[i] == '^') {
            neg = true;
            ++i;
        }
        std::bitset<256> s;
        bool first = true;
        while (true) {
            if (i >= p.size()) return Fail("unterminated class");
            char c = p[i];
            if (c == ']' && !first) {
                ++i;
                break;
            }
            first = false;
            int lo = -1;
            ++i;
            if (c == '\\') {
                if (!Escape(&s, &lo)) return false;
                if (lo < 0) continue;  // a class escape inside the class
            } else {
                lo = static_cast<unsigned char>(c);
            }
            if (i + 1 < p.size() && p[i] == '-' && p[i + 1] != ']') {
                ++i;
                int hi = -1;
                const char d = p[i++];
                if (d == '\\') {
                    std::bitset<256> junk;
                    if (!Escape(&junk, &hi)) return false;
                    if (hi < 0) return Fail("class escape as a range end");
                } else {
                    hi = static_cast<unsigned char>(d);
                }
                if (hi < lo) return Fail("reversed range");
                AddRange(&s, lo, hi);
            } else {
                s.set(static_cast<size_t>(lo));
            }
        }
        if (neg) s.flip();
        *out = s;
        return true;
    }
    bool Number(int* out) {
        size_t start = i;
        long v = 0;
        while (i < p.size() && p[i] >= '0' && p[i] <= '9' && i - start < 5) v = v * 10 + (p[i++] - '0');
        if (i == start) return false;
        *out = static_cast<int>(v);
        return true;
    }
    bool Quant(Term* t) {
        if (i >= p.size()) return true;
        const char c = p[i];
        if (c == '?') { t->min = 0; t->max = 1; ++i; }
        else if (c == '*') { t->min = 0; t->max = -1; ++i; }
        else if (c == '+') { t->min = 1; t->max = -1; ++i; }
        else if (c == '{') {
            ++i;
            int a = 0, b = 0;
            if (!Number(&a)) return Fail("bad {n,m}");
            b = a;
            if (i < p.size() && p[i] == ',') {
                ++i;
                if (i < p.size() && p[i] == '}') b = -1;
                else if (!Number(&b)) return Fail("bad {n,m}");
            }
            if (i >= p.size() || p[i] != '}') return Fail("bad {n,m}");
            ++i;
            if (a > 1000 || b > 1000 || (b >= 0 && b < a)) return Fail("bad {n,m} bounds");
            t->min = a;
            t->max = b;
        } else {
            return true;
        }
        if (i < p.size() && (p[i] == '?' || p[i] == '*' || p[i] == '+' || p[i] == '{')) return Fail("stacked quantifier");
        return true;
    }
    bool Alt(std::vector<Seq>* out) {
        if (++depth > 16) return Fail("nesting too deep");
        out->emplace_back();
        while (i < p.size()) {
            const char c = p[i];
            if (c == ')') break;
            if (c == '|') {
                ++i;
                out->emplace_back();
                continue;
            }
            if (c == '$' && i + 1 == p.size()) break;  // the trailing anchor
            Term t;
            ++i;
            if (c == '(') {
                t.group = true;
                if (!Alt(&t.alts)) return false;
                if (i >= p.size() || p[i] != ')') return Fail("unbalanced (");
                ++i;
            } else if (c == '[') {
                if (!Class(&t.set)) return false;
            } else if (c == '\\') {
                int one = -1;
                if (!Escape(&t.set, &one)) return false;
                if (one >= 0) t.set.set(static_cast<size_t>(one));
            } else if (c == '.') {
                t.set.set();
            } else if (c == '*' || c == '+' || c == '?' || c == '{' || c == '}' || c == ']' || c == '^' || c == '$') {
                return Fail("misplaced metacharacter");
            } else {
                t.set.set(static_cast<unsigned char>(c));
            }
            if (!Quant(&t)) return false;
            out->back().terms.push_back(std::move(t));
        }
        --depth;
        return true;
    }
};

// A non-owning continuation: what to try after a term matched up to a position.
struct Cont {
    bool (*fn)(const void*, size_t);
    const void* obj;
    bool operator()(size_t p) const { return fn(obj, p); }
};
template <class F>
Cont MakeCont(const F& f) {
    return {[](const void* o, size_t p) { return (*static_cast<const F*>(o))(p); }, &f};
}

struct Matcher {
    std::string_view in;
    int budget = kRxBudget;

    bool Seq(const rx::Seq& s, size_t ti, size_t pos, const Cont& k) {
        if (--budget < 0) return false;
        if (ti == s.terms.size()) return k(pos);
        const Term& t = s.terms[ti];
        auto nextFn = [&](size_t p) { return Seq(s, ti + 1, p, k); };
        const Cont next = MakeCont(nextFn);
        if (!t.group) {
            const size_t maxN = t.max < 0 ? in.size() - pos : std::min(in.size() - pos, static_cast<size_t>(t.max));
            size_t n = 0;
            while (n < maxN && t.set.test(static_cast<unsigned char>(in[pos + n]))) ++n;
            if (n < static_cast<size_t>(t.min)) return false;
            for (size_t c = n + 1; c-- > static_cast<size_t>(t.min);) {
                if (next(pos + c)) return true;
                if (budget < 0) return false;
            }
            return false;
        }
        return Rep(t, 0, pos, next);
    }
    bool Rep(const Term& t, int count, size_t pos, const Cont& k) {
        if (--budget < 0) return false;
        if (t.max < 0 || count < t.max) {
            auto againFn = [&](size_t p) {
                if (p == pos && count >= t.min) return false;  // an empty iteration never repeats
                return Rep(t, count + 1, p, k);
            };
            const Cont again = MakeCont(againFn);
            for (const rx::Seq& a : t.alts) {
                if (Seq(a, 0, pos, again)) return true;
                if (budget < 0) return false;
            }
        }
        return count >= t.min && k(pos);
    }
};
}  // namespace detail

inline Prog Compile(std::string_view pattern) {
    Prog prog;
    detail::Parser ps;
    ps.p = pattern;
    if (!ps.p.empty() && ps.p.front() == '^') ps.i = 1;
    if (!ps.Alt(&prog.alts)) {
        prog.error = ps.err;
        return prog;
    }
    if (ps.i < ps.p.size() && !(ps.p[ps.i] == '$' && ps.i + 1 == ps.p.size())) {
        prog.error = "unbalanced ) at " + std::to_string(ps.i);
        return prog;
    }
    prog.ok = true;
    return prog;
}

inline bool Match(const Prog& prog, std::string_view in) {
    if (!prog.ok) return false;
    detail::Matcher m;
    m.in = in;
    auto endFn = [&](size_t p) { return p == in.size(); };
    const detail::Cont end = detail::MakeCont(endFn);
    for (const Seq& a : prog.alts) {
        if (m.Seq(a, 0, 0, end)) return true;
        if (m.budget < 0) return false;
    }
    return false;
}

inline bool Match(std::string_view pattern, std::string_view in) { return Match(Compile(pattern), in); }
}  // namespace rx

// ---------------------------------------------------------------------------------------------------------------
// Paths and queries
// ---------------------------------------------------------------------------------------------------------------
constexpr size_t kMaxPathBytes = 512;
constexpr size_t kMaxQueryValueBytes = 600;
constexpr size_t kMaxQueryKeys = 16;

inline int HexVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// A request path as a mod may give it: "/" then RFC 3986 path characters, at most 512 bytes. Refused: anything outside
// printable ASCII, ? # \ and the characters " < > [ ] { } | `; an empty segment ("//", except one trailing "/"); a "."
// or ".." segment; a malformed %-escape; and %-escapes of "/", "\", ".", "%", "?", "#" and control bytes (encoded
// traversal and double encoding). On success *canonical is the wire form: %-escapes upper-cased and a raw ^ (index
// tickers) written as %5E.
inline bool CanonicalPath(std::string_view path, std::string* canonical, std::string* why) {
    auto no = [&](const char* w) {
        if (why) *why = w;
        return false;
    };
    if (path.empty() || path.front() != '/') return no("the path must start with /");
    if (path.size() > kMaxPathBytes) return no("the path is longer than 512 bytes");
    std::string out;
    out.reserve(path.size() + 8);
    size_t segStart = 1;
    for (size_t i = 0; i < path.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(path[i]);
        if (c <= 0x20 || c >= 0x7f) return no("the path holds a space, a control byte or a non-ASCII byte");
        if (std::string_view("?#\\\"<>[]{}|`").find(static_cast<char>(c)) != std::string_view::npos)
            return no("the path holds a character that is not allowed (? # \\ \" < > [ ] { } | `)");
        if (c == '%') {
            if (i + 2 >= path.size() || HexVal(path[i + 1]) < 0 || HexVal(path[i + 2]) < 0) return no("a malformed %-escape");
            const int b = HexVal(path[i + 1]) * 16 + HexVal(path[i + 2]);
            if (b < 0x20 || b == 0x7f || b == '/' || b == '\\' || b == '.' || b == '%' || b == '?' || b == '#')
                return no("an encoded /, \\, ., %, ?, # or control byte");
            static const char kHex[] = "0123456789ABCDEF";
            out += '%';
            out += kHex[b >> 4];
            out += kHex[b & 15];
            i += 2;
            continue;
        }
        if (c == '/') {
            if (i > 0) {
                const std::string_view seg = path.substr(segStart, i - segStart);
                if (seg.empty()) return no("an empty path segment (//)");
                if (seg == "." || seg == "..") return no("a . or .. path segment");
            }
            segStart = i + 1;
            out += '/';
            continue;
        }
        if (c == '^') {
            out += "%5E";
            continue;
        }
        out += static_cast<char>(c);
    }
    const std::string_view last = path.substr(segStart);
    if (last == "." || last == "..") return no("a . or .. path segment");
    if (canonical) *canonical = std::move(out);
    return true;
}

// Strict UTF-8: no overlong forms, no surrogates, nothing above U+10FFFF.
inline bool ValidUtf8(std::string_view s) {
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        size_t n = 0;
        uint32_t cp = 0;
        if (c < 0x80) { ++i; continue; }
        if (c >= 0xc2 && c <= 0xdf) { n = 1; cp = c & 0x1f; }
        else if (c >= 0xe0 && c <= 0xef) { n = 2; cp = c & 0x0f; }
        else if (c >= 0xf0 && c <= 0xf4) { n = 3; cp = c & 0x07; }
        else return false;
        if (i + n >= s.size()) return false;
        for (size_t k = 1; k <= n; ++k) {
            const unsigned char d = static_cast<unsigned char>(s[i + k]);
            if ((d & 0xc0) != 0x80) return false;
            cp = (cp << 6) | (d & 0x3f);
        }
        if ((n == 2 && cp < 0x800) || (n == 3 && (cp < 0x10000 || cp > 0x10ffff)) || (cp >= 0xd800 && cp <= 0xdfff)) return false;
        i += n + 1;
    }
    return true;
}

struct QueryArg {
    std::string key, value;
};

// A Lua number as a query value: an integer (within +-2^53) without a fraction, else up to 15 significant digits.
// NaN and infinities are refused.
inline bool FormatNumber(double v, std::string* out) {
    if (!std::isfinite(v)) return false;
    char buf[40];
    if (std::floor(v) == v && std::fabs(v) <= 9007199254740992.0)
        snprintf(buf, sizeof buf, "%lld", static_cast<long long>(v));
    else
        snprintf(buf, sizeof buf, "%.15g", v);
    *out = buf;
    return true;
}

// Unreserved bytes (A-Z a-z 0-9 - . _ ~) stay, every other byte becomes %XX: the wire form of a query key or value.
inline std::string PercentEncode(std::string_view s) {
    static const char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() * 3);
    for (const char ch : s) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' || c == '~') {
            out += ch;
        } else {
            out += '%';
            out += kHex[c >> 4];
            out += kHex[c & 15];
        }
    }
    return out;
}

// The compiled patterns of one source, built once per source.
struct CompiledSource {
    const Source* src = nullptr;
    std::vector<rx::Prog> paths;
    std::vector<std::pair<std::string, rx::Prog>> query;
    bool ok = false;
    std::string error;  // the first pattern that failed to compile
};
inline CompiledSource CompileSource(const Source& s) {
    CompiledSource c;
    c.src = &s;
    c.ok = true;
    for (const char* const* p = s.paths; p && *p; ++p) {
        c.paths.push_back(rx::Compile(*p));
        if (!c.paths.back().ok && c.ok) {
            c.ok = false;
            c.error = std::string("path ") + *p + ": " + c.paths.back().error;
        }
    }
    for (const QueryKey* q = s.query; q && q->key; ++q) {
        c.query.emplace_back(q->key, rx::Compile(q->pattern));
        if (!c.query.back().second.ok && c.ok) {
            c.ok = false;
            c.error = std::string("query ") + q->key + ": " + c.query.back().second.error;
        }
    }
    return c;
}

// The path is valid (CanonicalPath) and matches one of the source's path patterns. "path" is the refusal reason.
inline bool CheckPath(const CompiledSource& c, std::string_view path, std::string* canonical, std::string* why) {
    std::string canon;
    if (!CanonicalPath(path, &canon, why)) return false;
    for (const rx::Prog& p : c.paths)
        if (rx::Match(p, path)) {
            if (canonical) *canonical = std::move(canon);
            return true;
        }
    if (why) *why = "the path matches none of the source's patterns";
    return false;
}

// Every key is one the source lists (exact name, at most once, at most 16 keys) and every value is valid UTF-8 of at
// most 600 bytes that matches the key's pattern. The source's key parameter is never accepted from a caller: core
// adds it. "query" is the refusal reason.
inline bool CheckQuery(const CompiledSource& c, const std::vector<QueryArg>& q, std::string* why) {
    auto no = [&](const std::string& w) {
        if (why) *why = w;
        return false;
    };
    if (q.size() > kMaxQueryKeys) return no("more than 16 query keys");
    for (size_t i = 0; i < q.size(); ++i) {
        const QueryArg& a = q[i];
        // A key ending in "[]" (archive.org's fl[]) is a list: it may repeat, but never with the same value twice.
        const bool list = a.key.size() > 2 && a.key.compare(a.key.size() - 2, 2, "[]") == 0;
        for (size_t j = 0; j < i; ++j)
            if (q[j].key == a.key && (!list || q[j].value == a.value)) return no("query key '" + a.key + "' given twice");
        if (c.src && c.src->keyParam && a.key == c.src->keyParam) return no("query key '" + a.key + "' is the source's key slot");
        const rx::Prog* pat = nullptr;
        for (const auto& [k, p] : c.query)
            if (k == a.key) pat = &p;
        if (!pat) return no("unknown query key '" + a.key.substr(0, 40) + "'");
        if (a.value.size() > kMaxQueryValueBytes) return no("query value for '" + a.key + "' is longer than 600 bytes");
        if (!ValidUtf8(a.value)) return no("query value for '" + a.key + "' is not valid UTF-8");
        if (!rx::Match(*pat, a.value)) return no("query value for '" + a.key + "' does not match its pattern");
    }
    return true;
}

// The query sorted by key then value, encoded: "k=v&k2=v2" ("" for none). Used on the wire and in the cache key.
inline std::string CanonicalQuery(std::vector<QueryArg> q) {
    std::sort(q.begin(), q.end(), [](const QueryArg& a, const QueryArg& b) { return a.key != b.key ? a.key < b.key : a.value < b.value; });
    std::string out;
    for (const QueryArg& a : q) {
        if (!out.empty()) out += '&';
        out += PercentEncode(a.key);
        out += '=';
        out += PercentEncode(a.value);
    }
    return out;
}

// What the cache key hashes: "<id>|<canonical path>|<canonical query>".
inline std::string CacheText(std::string_view id, std::string_view canonicalPath, const std::vector<QueryArg>& q) {
    std::string t(id);
    t += '|';
    t += canonicalPath;
    t += '|';
    t += CanonicalQuery(q);
    return t;
}
inline std::string CacheKey(std::string_view id, std::string_view canonicalPath, const std::vector<QueryArg>& q) {
    const std::string t = CacheText(id, canonicalPath, q);
    return hashutil::Sha256Hex(t.data(), t.size());
}

// ---------------------------------------------------------------------------------------------------------------
// Rate: a token bucket per source (shared by every mod on this machine) and a daily quota.
// ---------------------------------------------------------------------------------------------------------------
class TokenBucket {
public:
    TokenBucket() = default;
    TokenBucket(int perMin, int burst) { Configure(perMin, burst); }
    void Configure(int perMin, int burst) {
        capacity_ = std::max(1, burst);
        perMs_ = std::max(1, perMin) / 60000.0;
        tokens_ = capacity_;
        started_ = false;
    }
    // Takes a token at nowMs (monotonic milliseconds) if one is there.
    bool TryTake(uint64_t nowMs) {
        Refill(nowMs);
        if (tokens_ + 1e-9 < 1.0) return false;
        tokens_ -= 1.0;
        return true;
    }
    // Milliseconds until a token is there (0: now).
    uint64_t WaitMs(uint64_t nowMs) {
        Refill(nowMs);
        if (tokens_ + 1e-9 >= 1.0) return 0;
        return static_cast<uint64_t>(std::ceil((1.0 - tokens_) / perMs_));
    }
    double Tokens(uint64_t nowMs) {
        Refill(nowMs);
        return tokens_;
    }

private:
    void Refill(uint64_t nowMs) {
        if (!started_) {
            started_ = true;
            last_ = nowMs;
            return;
        }
        if (nowMs > last_) {
            tokens_ = std::min(static_cast<double>(capacity_), tokens_ + static_cast<double>(nowMs - last_) * perMs_);
            last_ = nowMs;
        }
    }
    int capacity_ = 1;
    double perMs_ = 1 / 60000.0;
    double tokens_ = 1;
    uint64_t last_ = 0;
    bool started_ = false;
};

// Requests counted per UTC day (unix time / 86400). limit 0 = no quota.
struct DayQuota {
    int64_t day = -1;
    int used = 0;
    bool TryUse(int limit, int64_t unixNow) {
        const int64_t d = unixNow / 86400;
        if (d != day) {
            day = d;
            used = 0;
        }
        if (limit > 0 && used >= limit) return false;
        ++used;
        return true;
    }
};

// ---------------------------------------------------------------------------------------------------------------
// Retry-After and cooldowns
// ---------------------------------------------------------------------------------------------------------------
inline int64_t DaysFromCivil(int64_t y, unsigned m, unsigned d) {  // Howard Hinnant's algorithm
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

// Retry-After as seconds from now: delta-seconds ("120") or an IMF-fixdate ("Wed, 21 Oct 2015 07:28:00 GMT"; a date in
// the past gives 0). -1 when the value is missing or unreadable.
inline int64_t ParseRetryAfter(std::string_view v, int64_t nowUnix) {
    while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) v.remove_prefix(1);
    while (!v.empty() && (v.back() == ' ' || v.back() == '\t' || v.back() == '\r' || v.back() == '\n')) v.remove_suffix(1);
    if (v.empty()) return -1;
    if (v.front() >= '0' && v.front() <= '9') {
        int64_t n = 0;
        for (const char c : v) {
            if (c < '0' || c > '9') return -1;
            if (n > 100000000) return -1;
            n = n * 10 + (c - '0');
        }
        return n;
    }
    // "Www, DD Mon YYYY HH:MM:SS GMT" is exactly 29 bytes.
    if (v.size() != 29 || v[3] != ',' || v[4] != ' ' || v[7] != ' ' || v[11] != ' ' || v[16] != ' ' || v[19] != ':' ||
        v[22] != ':' || v.substr(25) != " GMT")
        return -1;
    auto num = [&](size_t at, size_t n, int* out) {
        int x = 0;
        for (size_t k = 0; k < n; ++k) {
            const char c = v[at + k];
            if (c < '0' || c > '9') return false;
            x = x * 10 + (c - '0');
        }
        *out = x;
        return true;
    };
    static const char* kMon[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    int mon = 0;
    for (int k = 0; k < 12; ++k)
        if (v.substr(8, 3) == kMon[k]) mon = k + 1;
    int day = 0, year = 0, hh = 0, mm = 0, ss = 0;
    if (!mon || !num(5, 2, &day) || !num(12, 4, &year) || !num(17, 2, &hh) || !num(20, 2, &mm) || !num(23, 2, &ss)) return -1;
    if (day < 1 || day > 31 || hh > 23 || mm > 59 || ss > 60) return -1;
    const int64_t at = DaysFromCivil(year, static_cast<unsigned>(mon), static_cast<unsigned>(day)) * 86400 + hh * 3600 + mm * 60 + ss;
    return at > nowUnix ? at - nowUnix : 0;
}

constexpr int64_t kRetryMinSec = 30, kRetryMaxSec = 900, kBlockedSec = 600;

// How long a source rests after an answer: 429 and 503 honour Retry-After clamped to 30 s..15 min (30 s without one);
// 403 and 451 rest 10 min (the source reports "cooldown"); everything else does not rest. retryAfterSec -1 = none.
inline int64_t CooldownMs(int status, int64_t retryAfterSec) {
    if (status == 429 || status == 503) {
        const int64_t s = retryAfterSec < 0 ? kRetryMinSec : std::clamp(retryAfterSec, kRetryMinSec, kRetryMaxSec);
        return s * 1000;
    }
    if (status == 403 || status == 451) return kBlockedSec * 1000;
    return 0;
}

// ---------------------------------------------------------------------------------------------------------------
// Consent
// ---------------------------------------------------------------------------------------------------------------
// The text the network grant hash covers: the per-install salt, the mod id, its authors (as declared, length-prefixed)
// and its sources (sorted, without duplicates, so only a real change of the list asks again).
inline std::string GrantText(std::string_view salt, std::string_view modId, const std::vector<std::string>& authors,
                             std::vector<std::string> sources) {
    std::sort(sources.begin(), sources.end());
    sources.erase(std::unique(sources.begin(), sources.end()), sources.end());
    std::string t = "net1;salt=";
    t += salt;
    t += ";mod=";
    t += modId;
    t += ";authors=";  // length-prefixed: an author name may hold a comma
    for (size_t i = 0; i < authors.size(); ++i) t += (i ? "," : "") + std::to_string(authors[i].size()) + ":" + authors[i];
    t += ";sources=";
    for (size_t i = 0; i < sources.size(); ++i) t += (i ? "," : "") + sources[i];
    return t;
}
inline std::string GrantHash(std::string_view salt, std::string_view modId, const std::vector<std::string>& authors,
                             const std::vector<std::string>& sources) {
    const std::string t = GrantText(salt, modId, authors, sources);
    return hashutil::Sha256Hex(t.data(), t.size());
}
}  // namespace melange::netfeed
