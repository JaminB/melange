// netfeed's decoders (Melange 0.18.0); see decode.h. Worker threads only (and the self-test): no globals, no I/O.
#include "netfeed/decode.h"

#include <cctype>
#include <charconv>
#include <cmath>
#include <cstring>

namespace melange::netfeed::decode {

// ---------------------------------------------------------------------------------------------------------------- Tree
int64_t Tree::Get(uint32_t obj, std::string_view key) const {
    if (obj >= nodes.size() || nodes[obj].type != NodeType::Obj) return -1;
    const Node& o = nodes[obj];
    for (uint32_t k = 0; k < o.n; ++k)
        if (Str(nodes[Key(o, k)]) == key) return Val(o, k);
    return -1;
}

namespace {
bool Room(Tree* t, size_t strBytes) {
    if (t->full) return false;
    if (t->nodes.size() >= kMaxNodes || t->strs.size() + strBytes > kMaxStringBytes) {
        t->full = true;
        return false;
    }
    return true;
}
uint32_t Push(Tree* t, const Node& n) {
    t->nodes.push_back(n);
    return static_cast<uint32_t>(t->nodes.size() - 1);
}
}  // namespace

uint32_t Tree::AddNull() {
    if (!Room(this, 0)) return 0;
    return Push(this, Node{});
}
uint32_t Tree::AddBool(bool v) {
    if (!Room(this, 0)) return 0;
    Node n;
    n.type = v ? NodeType::True : NodeType::False;
    return Push(this, n);
}
uint32_t Tree::AddInt(int64_t v) {
    if (!Room(this, 0)) return 0;
    Node n;
    n.type = NodeType::Int;
    n.i = v;
    return Push(this, n);
}
uint32_t Tree::AddNum(double v) {
    if (!Room(this, 0)) return 0;
    Node n;
    n.type = NodeType::Num;
    n.d = v;
    return Push(this, n);
}
uint32_t Tree::AddStr(std::string_view s) {
    if (!Room(this, s.size())) return 0;
    Node n;
    n.type = NodeType::Str;
    n.a = static_cast<uint32_t>(strs.size());
    n.n = static_cast<uint32_t>(s.size());
    strs.append(s);
    return Push(this, n);
}
uint32_t Tree::AddArr(const std::vector<uint32_t>& items) {
    if (!Room(this, 0)) return 0;
    Node n;
    n.type = NodeType::Arr;
    n.a = static_cast<uint32_t>(kids.size());
    n.n = static_cast<uint32_t>(items.size());
    kids.insert(kids.end(), items.begin(), items.end());
    return Push(this, n);
}
uint32_t Tree::AddObj(const std::vector<std::pair<uint32_t, uint32_t>>& members) {
    if (!Room(this, 0)) return 0;
    Node n;
    n.type = NodeType::Obj;
    n.a = static_cast<uint32_t>(kids.size());
    n.n = static_cast<uint32_t>(members.size());
    for (const auto& [k, v] : members) {
        kids.push_back(k);
        kids.push_back(v);
    }
    return Push(this, n);
}

namespace {
const char kTooBig[] = "the answer is too large to decode (250000 values or 8 MB of text)";

void AppendUtf8(std::string& o, uint32_t cp) {
    if (cp < 0x80) {
        o += static_cast<char>(cp);
    } else if (cp < 0x800) {
        o += static_cast<char>(0xC0 | (cp >> 6));
        o += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        o += static_cast<char>(0xE0 | (cp >> 12));
        o += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        o += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        o += static_cast<char>(0xF0 | (cp >> 18));
        o += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        o += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        o += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

// The length of the valid UTF-8 sequence at s[i] (strict), or 0.
size_t Utf8Len(std::string_view s, size_t i) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) return 1;
    size_t len;
    uint32_t cp;
    if (c >= 0xC2 && c <= 0xDF) len = 2, cp = c & 0x1F;
    else if (c >= 0xE0 && c <= 0xEF) len = 3, cp = c & 0x0F;
    else if (c >= 0xF0 && c <= 0xF4) len = 4, cp = c & 0x07;
    else return 0;
    if (i + len > s.size()) return 0;
    for (size_t k = 1; k < len; ++k) {
        const unsigned char d = static_cast<unsigned char>(s[i + k]);
        if ((d & 0xC0) != 0x80) return 0;
        cp = (cp << 6) | (d & 0x3F);
    }
    if ((len == 3 && cp < 0x800) || (len == 4 && cp < 0x10000) || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return 0;
    return len;
}

std::string_view StripBom(std::string_view s) {
    if (s.size() >= 3 && static_cast<unsigned char>(s[0]) == 0xEF && static_cast<unsigned char>(s[1]) == 0xBB &&
        static_cast<unsigned char>(s[2]) == 0xBF)
        s.remove_prefix(3);
    return s;
}

// ---------------------------------------------------------------------------------------------------------------- JSON
struct JsonParser {
    std::string_view s;
    size_t i = 0;
    Decoded* out = nullptr;
    bool collect = false;
    std::string err;
    int depth = 0;

    bool Fail(const char* what) {
        if (err.empty()) err = std::string(what) + " at byte " + std::to_string(i);
        return false;
    }
    void Ws() {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) ++i;
    }
    static int Hex(char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    }
    bool Hex4(uint32_t* v) {
        if (i + 4 > s.size()) return false;
        uint32_t x = 0;
        for (int k = 0; k < 4; ++k) {
            const int h = Hex(s[i + k]);
            if (h < 0) return false;
            x = x * 16 + static_cast<uint32_t>(h);
        }
        i += 4;
        *v = x;
        return true;
    }
    bool String(std::string* o) {  // at the opening quote
        ++i;
        o->clear();
        while (true) {
            if (i >= s.size()) return Fail("unterminated string");
            const char c = s[i];
            if (c == '"') {
                ++i;
                return true;
            }
            if (c == '\\') {
                if (++i >= s.size()) return Fail("unterminated string");
                const char e = s[i++];
                switch (e) {
                    case '"': *o += '"'; break;
                    case '\\': *o += '\\'; break;
                    case '/': *o += '/'; break;
                    case 'b': *o += '\b'; break;
                    case 'f': *o += '\f'; break;
                    case 'n': *o += '\n'; break;
                    case 'r': *o += '\r'; break;
                    case 't': *o += '\t'; break;
                    case 'u': {
                        uint32_t cp = 0;
                        if (!Hex4(&cp)) return Fail("bad \\u escape");
                        if (cp >= 0xD800 && cp <= 0xDBFF) {
                            uint32_t lo = 0;
                            const size_t save = i;
                            if (i + 1 < s.size() && s[i] == '\\' && s[i + 1] == 'u') {
                                i += 2;
                                if (Hex4(&lo) && lo >= 0xDC00 && lo <= 0xDFFF) {
                                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                                } else {
                                    i = save;
                                    cp = 0xFFFD;
                                }
                            } else {
                                cp = 0xFFFD;
                            }
                        } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                            cp = 0xFFFD;  // a lone low surrogate
                        }
                        AppendUtf8(*o, cp);
                        break;
                    }
                    default: return Fail("bad escape");
                }
                continue;
            }
            const size_t n = Utf8Len(s, i);
            if (!n) return Fail("invalid UTF-8");
            o->append(s.data() + i, n);
            i += n;
        }
    }
    bool Number(uint32_t* idx) {
        const size_t start = i;
        if (i < s.size() && s[i] == '-') ++i;
        if (i >= s.size() || !isdigit(static_cast<unsigned char>(s[i]))) return Fail("bad number");
        while (i < s.size() && isdigit(static_cast<unsigned char>(s[i]))) ++i;
        bool isFloat = false;
        if (i < s.size() && s[i] == '.') {
            isFloat = true;
            ++i;
            if (i >= s.size() || !isdigit(static_cast<unsigned char>(s[i]))) return Fail("bad number");
            while (i < s.size() && isdigit(static_cast<unsigned char>(s[i]))) ++i;
        }
        if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
            isFloat = true;
            ++i;
            if (i < s.size() && (s[i] == '+' || s[i] == '-')) ++i;
            if (i >= s.size() || !isdigit(static_cast<unsigned char>(s[i]))) return Fail("bad number");
            while (i < s.size() && isdigit(static_cast<unsigned char>(s[i]))) ++i;
        }
        const char* b = s.data() + start;
        const char* e = s.data() + i;
        if (!isFloat) {
            int64_t v = 0;
            const auto r = std::from_chars(b, e, v);
            if (r.ec == std::errc() && r.ptr == e) {
                *idx = out->tree.AddInt(v);
                return true;
            }
        }
        double d = 0;
        const auto r = std::from_chars(b, e, d);
        if (r.ptr != e) return Fail("bad number");
        if (!std::isfinite(d)) d = d < 0 ? -1.7976931348623157e308 : 1.7976931348623157e308;
        *idx = out->tree.AddNum(d);
        return true;
    }
    bool Literal(const char* word) {
        const size_t n = strlen(word);
        if (s.substr(i, n) != word) return Fail("bad literal");
        i += n;
        return true;
    }
    bool Value(uint32_t* idx) {
        Ws();
        if (i >= s.size()) return Fail("unexpected end");
        Tree& t = out->tree;
        const char c = s[i];
        if (c == '{' || c == '[') {
            if (++depth > kMaxJsonDepth) return Fail("nested deeper than 64");
            ++i;
            if (c == '[') {
                std::vector<uint32_t> items;
                Ws();
                if (i < s.size() && s[i] == ']') {
                    ++i;
                } else {
                    while (true) {
                        uint32_t v = 0;
                        if (!Value(&v)) return false;
                        items.push_back(v);
                        Ws();
                        if (i < s.size() && s[i] == ',') {
                            ++i;
                            continue;
                        }
                        if (i < s.size() && s[i] == ']') {
                            ++i;
                            break;
                        }
                        return Fail("expected , or ]");
                    }
                }
                *idx = t.AddArr(items);
            } else {
                std::vector<std::pair<uint32_t, uint32_t>> members;
                Ws();
                if (i < s.size() && s[i] == '}') {
                    ++i;
                } else {
                    std::string key;
                    while (true) {
                        Ws();
                        if (i >= s.size() || s[i] != '"') return Fail("expected a key");
                        if (!String(&key)) return false;
                        Ws();
                        if (i >= s.size() || s[i] != ':') return Fail("expected :");
                        ++i;
                        const uint32_t k = t.AddStr(key);
                        uint32_t v = 0;
                        if (!Value(&v)) return false;
                        if (collect && key == "url" && !t.full && t.nodes[v].type == NodeType::Str) {
                            const std::string_view u = t.Str(t.nodes[v]);
                            if (u.rfind("https://", 0) == 0) {
                                out->links.emplace_back(u);
                                out->linkSlots.push_back(0);
                            }
                        }
                        members.emplace_back(k, v);
                        Ws();
                        if (i < s.size() && s[i] == ',') {
                            ++i;
                            continue;
                        }
                        if (i < s.size() && s[i] == '}') {
                            ++i;
                            break;
                        }
                        return Fail("expected , or }");
                    }
                }
                *idx = t.AddObj(members);
            }
            --depth;
            return true;
        }
        if (c == '"') {
            std::string str;
            if (!String(&str)) return false;
            *idx = t.AddStr(str);
            return true;
        }
        if (c == 't') {
            if (!Literal("true")) return false;
            *idx = t.AddBool(true);
            return true;
        }
        if (c == 'f') {
            if (!Literal("false")) return false;
            *idx = t.AddBool(false);
            return true;
        }
        if (c == 'n') {
            if (!Literal("null")) return false;
            *idx = t.AddNull();
            return true;
        }
        return Number(idx);
    }
};

// ---------------------------------------------------------------------------------------------------------------- text
struct NamedEntity {
    const char* name;
    uint32_t cp;
};
const NamedEntity kEntities[] = {{"amp", '&'},      {"lt", '<'},        {"gt", '>'},       {"quot", '"'},     {"apos", '\''},
                                 {"nbsp", 0xA0},    {"ndash", 0x2013},  {"mdash", 0x2014}, {"lsquo", 0x2018}, {"rsquo", 0x2019},
                                 {"ldquo", 0x201C}, {"rdquo", 0x201D},  {"hellip", 0x2026}, {"copy", 0xA9},   {"reg", 0xAE},
                                 {"trade", 0x2122}, {"euro", 0x20AC},   {"pound", 0xA3},   {"yen", 0xA5},     {"laquo", 0xAB},
                                 {"raquo", 0xBB},   {"middot", 0xB7},   {"bull", 0x2022},  {"deg", 0xB0},     {"times", 0xD7}};

// Entities decoded; anything unknown or malformed stays as written. Never defines an entity: no DTD is read.
std::string DecodeEntities(std::string_view s) {
    std::string o;
    o.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '&') {
            o += s[i];
            continue;
        }
        const size_t semi = s.find(';', i + 1);
        if (semi == std::string_view::npos || semi - i > 12) {
            o += '&';
            continue;
        }
        const std::string_view ent = s.substr(i + 1, semi - i - 1);
        uint32_t cp = 0;
        bool ok = false;
        if (ent.size() >= 2 && ent[0] == '#') {
            const bool hex = ent[1] == 'x' || ent[1] == 'X';
            const std::string_view digits = ent.substr(hex ? 2 : 1);
            if (!digits.empty() && digits.size() <= 7) {
                ok = true;
                for (const char c : digits) {
                    const int v = hex ? JsonParser::Hex(c) : (c >= '0' && c <= '9' ? c - '0' : -1);
                    if (v < 0) {
                        ok = false;
                        break;
                    }
                    cp = cp * (hex ? 16 : 10) + static_cast<uint32_t>(v);
                }
                if (ok && (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))) cp = 0xFFFD;
            }
        } else {
            for (const NamedEntity& e : kEntities)
                if (ent == e.name) {
                    cp = e.cp;
                    ok = true;
                    break;
                }
        }
        if (!ok) {
            o += '&';
            continue;
        }
        AppendUtf8(o, cp);
        i = semi;
    }
    return o;
}

std::string Trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) s.remove_suffix(1);
    return std::string(s);
}

// A link as display text: trimmed, http(s), no spaces or control bytes, at most 2048 bytes; "" otherwise.
std::string CleanLink(std::string_view raw) {
    std::string l = Trim(raw);
    if (l.size() > 2048 || !(l.rfind("https://", 0) == 0 || l.rfind("http://", 0) == 0)) return {};
    for (const char c : l)
        if (static_cast<unsigned char>(c) <= 0x20 || c == 0x7f || c == '"' || c == '<' || c == '>') return {};
    return l;
}

// ---------------------------------------------------------------------------------------------------------------- dates
int64_t DaysFromCivil(int64_t y, unsigned m, unsigned d) {
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

bool Digits(std::string_view s, size_t at, size_t n, int* out) {
    if (at + n > s.size()) return false;
    int v = 0;
    for (size_t k = 0; k < n; ++k) {
        const char c = s[at + k];
        if (c < '0' || c > '9') return false;
        v = v * 10 + (c - '0');
    }
    *out = v;
    return true;
}

bool Civil(int y, int mo, int d, int h, int mi, int se, int64_t offsetSec, int64_t* out) {
    if (y < 1970 || y > 9999 || mo < 1 || mo > 12 || d < 1 || d > 31 || h > 24 || mi > 59 || se > 60) return false;
    *out = DaysFromCivil(y, static_cast<unsigned>(mo), static_cast<unsigned>(d)) * 86400 + h * 3600 + mi * 60 + se - offsetSec;
    return true;
}

bool ParseIsoDate(std::string_view s, int64_t* out) {
    int y = 0, mo = 0, d = 0, h = 0, mi = 0, se = 0;
    if (!Digits(s, 0, 4, &y) || s.size() < 10 || s[4] != '-' || !Digits(s, 5, 2, &mo) || s[7] != '-' || !Digits(s, 8, 2, &d))
        return false;
    size_t i = 10;
    int64_t off = 0;
    if (i < s.size() && (s[i] == 'T' || s[i] == 't' || s[i] == ' ')) {
        ++i;
        if (!Digits(s, i, 2, &h) || i + 2 >= s.size() || s[i + 2] != ':' || !Digits(s, i + 3, 2, &mi)) return false;
        i += 5;
        if (i < s.size() && s[i] == ':') {
            if (!Digits(s, i + 1, 2, &se)) return false;
            i += 3;
            if (i < s.size() && (s[i] == '.' || s[i] == ',')) {
                ++i;
                while (i < s.size() && s[i] >= '0' && s[i] <= '9') ++i;
            }
        }
        if (i < s.size()) {
            if (s[i] == 'Z' || s[i] == 'z') {
                ++i;
            } else if (s[i] == '+' || s[i] == '-') {
                const int sign = s[i] == '-' ? -1 : 1;
                int oh = 0, om = 0;
                if (!Digits(s, i + 1, 2, &oh)) return false;
                size_t j = i + 3;
                if (j < s.size() && s[j] == ':') ++j;
                if (j < s.size() && Digits(s, j, 2, &om)) j += 2;
                off = sign * (oh * 3600 + om * 60);
                i = j;
            }
        }
    }
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
    if (i != s.size()) return false;
    return Civil(y, mo, d, h, mi, se, off, out);
}

bool ParseRfc822(std::string_view s, int64_t* out) {
    std::vector<std::string_view> tok;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == ',')) ++i;
        const size_t st = i;
        while (i < s.size() && s[i] != ' ' && s[i] != '\t' && s[i] != ',') ++i;
        if (i > st) tok.push_back(s.substr(st, i - st));
    }
    size_t k = 0;
    if (k < tok.size() && !tok[k].empty() && isalpha(static_cast<unsigned char>(tok[k][0]))) ++k;  // the weekday
    if (tok.size() < k + 4) return false;
    int d = 0, y = 0, h = 0, mi = 0, se = 0;
    if (tok[k].size() > 2 || !Digits(tok[k], 0, tok[k].size(), &d)) return false;
    static const char* kMon[] = {"jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec"};
    int mo = 0;
    std::string m3(tok[k + 1].substr(0, 3));
    for (char& c : m3) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    for (int n = 0; n < 12; ++n)
        if (m3 == kMon[n]) mo = n + 1;
    if (!mo) return false;
    const std::string_view ys = tok[k + 2];
    if (ys.size() == 4 ? !Digits(ys, 0, 4, &y) : ys.size() == 2 ? !Digits(ys, 0, 2, &y) : true) return false;
    if (ys.size() == 2) y += y < 70 ? 2000 : 1900;
    const std::string_view t = tok[k + 3];
    if (!Digits(t, 0, 2, &h) || t.size() < 5 || t[2] != ':' || !Digits(t, 3, 2, &mi)) return false;
    if (t.size() >= 8 && t[5] == ':' && !Digits(t, 6, 2, &se)) return false;
    int64_t off = 0;
    if (tok.size() > k + 4) {
        std::string z(tok[k + 4]);
        for (char& c : z) c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
        if ((z[0] == '+' || z[0] == '-') && z.size() == 5) {
            int oh = 0, om = 0;
            if (!Digits(z, 1, 2, &oh) || !Digits(z, 3, 2, &om)) return false;
            off = (z[0] == '-' ? -1 : 1) * (oh * 3600 + om * 60);
        } else {
            static const struct {
                const char* name;
                int hours;
            } kZones[] = {{"GMT", 0}, {"UT", 0},  {"UTC", 0}, {"Z", 0},   {"EST", -5}, {"EDT", -4},
                          {"CST", -6}, {"CDT", -5}, {"MST", -7}, {"MDT", -6}, {"PST", -8}, {"PDT", -7}};
            for (const auto& zn : kZones)
                if (z == zn.name) off = zn.hours * 3600;
        }
    }
    return Civil(y, mo, d, h, mi, se, off, out);
}

// ---------------------------------------------------------------------------------------------------------------- XML
std::string Lower(std::string_view s) {
    std::string o(s);
    for (char& c : o) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    return o;
}

// Latin-1 (and windows-1252, approximated) to UTF-8, for a feed that declares it.
std::string Latin1ToUtf8(std::string_view s) {
    std::string o;
    o.reserve(s.size() + s.size() / 8);
    for (const char ch : s) AppendUtf8(o, static_cast<unsigned char>(ch));
    return o;
}

struct Attr {
    std::string name, value;
};

struct Item {
    std::string title, link, guid, published, source, sourceTitle, summary, content;
    bool guidPermalink = true;
};
}  // namespace

std::string SanitizeUtf8(std::string_view s) {
    std::string o;
    o.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        const size_t n = Utf8Len(s, i);
        if (n) {
            o.append(s.data() + i, n);
            i += n;
        } else {
            o += "\xEF\xBF\xBD";
            ++i;
        }
    }
    return o;
}

std::string CleanText(std::string_view raw, size_t maxBytes) {
    // 1. Tags become a space ('<' followed by a letter, '/', '!' or '?'; a lone '<' stays text).
    std::string noTags;
    noTags.reserve(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) {
        const char c = raw[i];
        if (c == '<' && i + 1 < raw.size() &&
            (isalpha(static_cast<unsigned char>(raw[i + 1])) || raw[i + 1] == '/' || raw[i + 1] == '!' || raw[i + 1] == '?')) {
            const size_t close = raw.find('>', i + 1);
            if (close == std::string_view::npos) break;
            noTags += ' ';
            i = close;
            continue;
        }
        noTags += c;
    }
    // 2. Entities, 3. invalid UTF-8, 4. whitespace (and U+00A0) collapsed.
    const std::string text = SanitizeUtf8(DecodeEntities(noTags));
    std::string o;
    o.reserve(text.size());
    bool space = false;
    for (size_t i = 0; i < text.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        bool ws = c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v';
        if (c == 0xC2 && i + 1 < text.size() && static_cast<unsigned char>(text[i + 1]) == 0xA0) {
            ws = true;
            ++i;
        }
        if (c < 0x20 && !ws) continue;
        if (ws) {
            space = !o.empty();
            continue;
        }
        if (space) o += ' ';
        space = false;
        o += static_cast<char>(c);
    }
    // 5. The cut, on a character boundary, with an ellipsis.
    if (o.size() > maxBytes) {
        size_t cut = maxBytes >= 3 ? maxBytes - 3 : 0;
        while (cut > 0 && (static_cast<unsigned char>(o[cut]) & 0xC0) == 0x80) --cut;
        o.resize(cut);
        while (!o.empty() && o.back() == ' ') o.pop_back();
        if (maxBytes >= 3) o += "\xE2\x80\xA6";
    }
    return o;
}

bool ParseFeedDate(std::string_view s, int64_t* unixOut) {
    const std::string t = Trim(s);
    if (t.empty()) return false;
    if (t.size() >= 10 && isdigit(static_cast<unsigned char>(t[0])) && t[4] == '-') return ParseIsoDate(t, unixOut);
    return ParseRfc822(t, unixOut);
}

bool CsvNumber(std::string_view s, bool* isInt, int64_t* iv, double* dv) {
    size_t i = 0;
    if (s.empty()) return false;
    if (s[i] == '-' || s[i] == '+') ++i;
    const size_t intStart = i;
    while (i < s.size() && isdigit(static_cast<unsigned char>(s[i]))) ++i;
    const size_t intDigits = i - intStart;
    bool frac = false;
    size_t fracDigits = 0;
    if (i < s.size() && s[i] == '.') {
        frac = true;
        ++i;
        const size_t f = i;
        while (i < s.size() && isdigit(static_cast<unsigned char>(s[i]))) ++i;
        fracDigits = i - f;
    }
    if (!intDigits && !fracDigits) return false;
    bool exp = false;
    if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
        exp = true;
        ++i;
        if (i < s.size() && (s[i] == '+' || s[i] == '-')) ++i;
        const size_t e = i;
        while (i < s.size() && isdigit(static_cast<unsigned char>(s[i]))) ++i;
        if (i == e) return false;
    }
    if (i != s.size()) return false;
    const char* b = s.data() + (s[0] == '+' ? 1 : 0);
    const char* e = s.data() + s.size();
    if (!frac && !exp) {
        int64_t v = 0;
        const auto r = std::from_chars(b, e, v);
        if (r.ec == std::errc() && r.ptr == e) {
            *isInt = true;
            *iv = v;
            return true;
        }
    }
    double d = 0;
    const auto r = std::from_chars(b, e, d);
    if (r.ptr != e || !std::isfinite(d)) return false;
    *isInt = false;
    *dv = d;
    return true;
}

// ---------------------------------------------------------------------------------------------------------------- JSON
bool DecodeJson(std::string_view body, Decoded* out, std::string* why, bool collectUrls) {
    *out = Decoded{};
    JsonParser p;
    p.s = StripBom(body);
    p.out = out;
    p.collect = collectUrls;
    uint32_t root = 0;
    if (!p.Value(&root)) {
        *why = out->tree.full ? kTooBig : "not JSON: " + p.err;
        return false;
    }
    p.Ws();
    if (p.i != p.s.size()) {
        *why = "not JSON: trailing data at byte " + std::to_string(p.i);
        return false;
    }
    if (out->tree.full) {
        *why = kTooBig;
        return false;
    }
    out->tree.root = root;
    return true;
}

// ---------------------------------------------------------------------------------------------------------------- CSV
bool DecodeCsv(std::string_view body, Decoded* out, std::string* why) {
    *out = Decoded{};
    const std::string_view s = StripBom(body);
    Tree& t = out->tree;
    std::vector<uint32_t> header, rows, row;
    bool haveHeader = false;
    size_t cells = 0;
    std::string cell;
    size_t i = 0;
    auto endCell = [&](bool quoted) {
        ++cells;
        uint32_t idx;
        bool isInt = false;
        int64_t iv = 0;
        double dv = 0;
        const std::string clean = SanitizeUtf8(cell);
        if (haveHeader && CsvNumber(clean, &isInt, &iv, &dv)) idx = isInt ? t.AddInt(iv) : t.AddNum(dv);
        else idx = t.AddStr(clean);
        (void)quoted;
        row.push_back(idx);
        cell.clear();
    };
    auto endRow = [&]() {
        if (!haveHeader) {
            header.swap(row);
            haveHeader = true;
        } else {
            rows.push_back(t.AddArr(row));
        }
        row.clear();
    };
    while (i < s.size()) {
        // A blank line (nothing at all) is skipped.
        if (row.empty() && cell.empty() && (s[i] == '\n' || s[i] == '\r')) {
            ++i;
            continue;
        }
        bool quoted = false;
        if (s[i] == '"') {
            quoted = true;
            ++i;
            while (i < s.size()) {
                if (s[i] == '"') {
                    if (i + 1 < s.size() && s[i + 1] == '"') {
                        cell += '"';
                        i += 2;
                        continue;
                    }
                    ++i;
                    break;
                }
                cell += s[i++];
            }
        }
        while (i < s.size() && s[i] != ',' && s[i] != '\n' && s[i] != '\r') cell += s[i++];  // after a quote: tolerated
        endCell(quoted);
        if (cells > kMaxCsvCells) {
            *why = "more than 100000 CSV cells";
            return false;
        }
        if (i < s.size() && s[i] == ',') {
            ++i;
            if (i == s.size()) {  // a trailing comma at the very end: one more empty cell
                endCell(false);
                endRow();
            }
            continue;
        }
        if (i < s.size() && s[i] == '\r') ++i;
        if (i < s.size() && s[i] == '\n') ++i;
        endRow();
        if (t.full) break;
    }
    if (!row.empty()) endRow();
    const uint32_t hk = t.AddStr("header");
    const uint32_t hv = t.AddArr(header);
    const uint32_t rk = t.AddStr("rows");
    const uint32_t rv = t.AddArr(rows);
    t.root = t.AddObj({{hk, hv}, {rk, rv}});
    if (t.full) {
        *why = kTooBig;
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------------------------------------------- RSS
bool DecodeRss(std::string_view body, Decoded* out, std::string* why) {
    *out = Decoded{};
    std::string_view s = StripBom(body);
    std::string converted;
    // The XML declaration's encoding: Latin-1 and windows-1252 are converted, everything else is read as UTF-8.
    if (s.rfind("<?xml", 0) == 0) {
        const size_t end = s.find("?>");
        const std::string decl = Lower(s.substr(0, end == std::string_view::npos ? 0 : end));
        const size_t enc = decl.find("encoding");
        if (enc != std::string::npos) {
            const std::string rest = decl.substr(enc, 40);
            if (rest.find("iso-8859-1") != std::string::npos || rest.find("latin1") != std::string::npos ||
                rest.find("windows-1252") != std::string::npos) {
                converted = Latin1ToUtf8(s);
                s = converted;
            }
        }
    }

    std::vector<std::string> stack;  // lower-cased qualified names
    bool sawFeed = false;
    std::string feedTitle;
    bool haveFeedTitle = false;
    std::vector<Item> items;
    bool inItem = false;
    size_t itemDepth = 0;
    Item cur;
    std::string* capture = nullptr;  // the field text goes to
    size_t captureDepth = 0;         // the stack size at the captured element's start
    std::string feedTitleBuf;
    bool capturingFeedTitle = false;
    bool inSource = false;
    size_t sourceDepth = 0;
    bool stopped = false;  // 200 items: the rest is not read

    auto text = [&](std::string_view raw, bool cdata) {
        std::string* dst = capture;
        if (capturingFeedTitle) dst = &feedTitleBuf;
        if (!dst) return;
        if (dst->size() > 64 * 1024) return;  // a field longer than this is cut anyway
        if (cdata) dst->append(raw);
        else dst->append(DecodeEntities(raw));
    };

    size_t i = 0;
    while (i < s.size() && !stopped) {
        const size_t lt = s.find('<', i);
        if (lt == std::string_view::npos) {
            text(s.substr(i), false);
            break;
        }
        if (lt > i) text(s.substr(i, lt - i), false);
        i = lt;
        if (s.compare(i, 4, "<!--") == 0) {
            const size_t e = s.find("-->", i + 4);
            i = e == std::string_view::npos ? s.size() : e + 3;
            continue;
        }
        if (s.compare(i, 9, "<![CDATA[") == 0) {
            const size_t e = s.find("]]>", i + 9);
            const size_t stop = e == std::string_view::npos ? s.size() : e;
            text(s.substr(i + 9, stop - (i + 9)), true);
            i = e == std::string_view::npos ? s.size() : e + 3;
            continue;
        }
        if (s.compare(i, 2, "<?") == 0) {
            const size_t e = s.find("?>", i + 2);
            i = e == std::string_view::npos ? s.size() : e + 2;
            continue;
        }
        if (s.compare(i, 2, "<!") == 0) {  // DOCTYPE (its internal subset is skipped, never read) or another declaration
            size_t j = i + 2;
            int bracket = 0;
            while (j < s.size()) {
                if (s[j] == '[') ++bracket;
                else if (s[j] == ']') --bracket;
                else if (s[j] == '>' && bracket <= 0) break;
                ++j;
            }
            i = j < s.size() ? j + 1 : s.size();
            continue;
        }
        const bool closing = i + 1 < s.size() && s[i + 1] == '/';
        size_t j = i + (closing ? 2 : 1);
        const size_t nameStart = j;
        while (j < s.size() && !isspace(static_cast<unsigned char>(s[j])) && s[j] != '/' && s[j] != '>') ++j;
        if (j == nameStart) {  // a lone '<': text
            text("<", true);
            i = i + 1;
            continue;
        }
        const std::string name = Lower(s.substr(nameStart, j - nameStart));
        // Attributes, up to '>' (quotes respected).
        std::vector<Attr> attrs;
        bool selfClosing = false;
        while (j < s.size() && s[j] != '>') {
            if (s[j] == '/') {
                selfClosing = true;
                ++j;
                continue;
            }
            if (isspace(static_cast<unsigned char>(s[j]))) {
                ++j;
                continue;
            }
            const size_t an = j;
            while (j < s.size() && s[j] != '=' && s[j] != '>' && !isspace(static_cast<unsigned char>(s[j])) && s[j] != '/') ++j;
            Attr a;
            a.name = Lower(s.substr(an, j - an));
            while (j < s.size() && isspace(static_cast<unsigned char>(s[j]))) ++j;
            if (j < s.size() && s[j] == '=') {
                ++j;
                while (j < s.size() && isspace(static_cast<unsigned char>(s[j]))) ++j;
                if (j < s.size() && (s[j] == '"' || s[j] == '\'')) {
                    const char q = s[j++];
                    const size_t vs = j;
                    while (j < s.size() && s[j] != q) ++j;
                    a.value = DecodeEntities(s.substr(vs, j - vs));
                    if (j < s.size()) ++j;
                } else {
                    const size_t vs = j;
                    while (j < s.size() && !isspace(static_cast<unsigned char>(s[j])) && s[j] != '>') ++j;
                    a.value = DecodeEntities(s.substr(vs, j - vs));
                }
            }
            if (!a.name.empty() && attrs.size() < 16) attrs.push_back(std::move(a));
        }
        i = j < s.size() ? j + 1 : s.size();
        auto attr = [&](const char* n) -> std::string {
            for (const Attr& a : attrs)
                if (a.name == n) return a.value;
            return {};
        };

        if (closing) {
            // Pop to the matching start tag (a stray end tag is ignored).
            size_t at = stack.size();
            while (at > 0 && stack[at - 1] != name) --at;
            if (at == 0) continue;
            const size_t newSize = at - 1;
            if (capture && newSize < captureDepth) capture = nullptr;
            if (capturingFeedTitle && newSize < captureDepth) {
                capturingFeedTitle = false;
                haveFeedTitle = true;
                feedTitle = feedTitleBuf;
            }
            if (inSource && newSize < sourceDepth) inSource = false;
            if (inItem && newSize < itemDepth) {
                inItem = false;
                items.push_back(std::move(cur));
                cur = Item{};
                if (items.size() >= kMaxRssItems) stopped = true;
            }
            stack.resize(newSize);
            continue;
        }

        const std::string parent = stack.empty() ? std::string() : stack.back();
        if (name == "rss" || name == "feed" || name == "rdf:rdf" || name == "channel") sawFeed = true;
        if (!selfClosing) {
            if (stack.size() >= static_cast<size_t>(kMaxXmlDepth)) {
                *why = "the feed is nested deeper than 32 levels";
                return false;
            }
            stack.push_back(name);
        }
        const size_t depthNow = stack.size();  // includes this element unless self-closing

        if (!inItem && !selfClosing && (name == "item" || name == "entry")) {
            inItem = true;
            itemDepth = depthNow;
            cur = Item{};
            continue;
        }
        if (inItem) {
            const bool direct = parent == stack[itemDepth - 1] && (selfClosing ? stack.size() == itemDepth : stack.size() == itemDepth + 1);
            if (direct) {
                if (name == "link") {
                    const std::string rel = attr("rel");
                    const std::string href = attr("href");
                    if (!href.empty()) {
                        if ((rel.empty() || rel == "alternate") && cur.link.empty()) cur.link = href;
                    } else if (!selfClosing && cur.link.empty()) {
                        capture = &cur.link;
                        captureDepth = depthNow;
                    }
                    continue;
                }
                if (selfClosing) continue;
                std::string* field = nullptr;
                if (name == "title") field = &cur.title;
                else if (name == "description" || name == "summary") field = &cur.summary;
                else if (name == "content:encoded" || name == "content") field = &cur.content;
                else if (name == "pubdate" || name == "published" || name == "dc:date" || (name == "updated" && cur.published.empty()))
                    field = &cur.published;
                else if (name == "guid" || name == "id") {
                    field = &cur.guid;
                    cur.guidPermalink = Lower(attr("ispermalink")) != "false";
                } else if (name == "source") {
                    field = &cur.source;
                    inSource = true;
                    sourceDepth = depthNow;
                }
                if (field) {
                    field->clear();
                    capture = field;
                    captureDepth = depthNow;
                }
                continue;
            }
            if (inSource && name == "title" && !selfClosing) {
                capture = &cur.sourceTitle;
                captureDepth = depthNow;
            }
            continue;
        }
        // The feed's own title: <channel><title> (RSS) or <feed><title> (Atom), once.
        if (!haveFeedTitle && !selfClosing && name == "title" && (parent == "channel" || parent == "feed")) {
            capturingFeedTitle = true;
            captureDepth = depthNow;
            feedTitleBuf.clear();
        }
    }
    if (inItem && !stopped) items.push_back(std::move(cur));
    if (capturingFeedTitle && !haveFeedTitle) feedTitle = feedTitleBuf;
    if (!sawFeed) {
        *why = "not an RSS or Atom feed";
        return false;
    }

    Tree& t = out->tree;
    std::vector<std::pair<uint32_t, uint32_t>> rootMembers;
    const std::string title = CleanText(feedTitle, kMaxTitleBytes);
    if (!title.empty()) rootMembers.emplace_back(t.AddStr("title"), t.AddStr(title));
    std::vector<uint32_t> itemNodes;
    for (const Item& it : items) {
        std::vector<std::pair<uint32_t, uint32_t>> m;
        const std::string ti = CleanText(it.title, kMaxTitleBytes);
        if (!ti.empty()) m.emplace_back(t.AddStr("title"), t.AddStr(ti));
        std::string link = CleanLink(it.link);
        if (link.empty() && it.guidPermalink) link = CleanLink(it.guid);
        uint32_t slot = 0;
        if (!link.empty()) {
            m.emplace_back(t.AddStr("link"), t.AddStr(link));
            if (link.rfind("https://", 0) == 0) {
                slot = t.AddInt(0);
                m.emplace_back(t.AddStr("linkId"), slot);
            }
        }
        out->links.push_back(slot ? link : std::string());
        out->linkSlots.push_back(slot);
        int64_t when = 0;
        if (ParseFeedDate(it.published, &when)) m.emplace_back(t.AddStr("published"), t.AddInt(when));
        const std::string src = CleanText(it.sourceTitle.empty() ? it.source : it.sourceTitle, kMaxTitleBytes);
        if (!src.empty()) m.emplace_back(t.AddStr("source"), t.AddStr(src));
        const std::string sum = CleanText(it.summary.empty() ? it.content : it.summary, kMaxSummaryBytes);
        if (!sum.empty()) m.emplace_back(t.AddStr("summary"), t.AddStr(sum));
        itemNodes.push_back(t.AddObj(m));
        if (t.full) break;
    }
    rootMembers.emplace_back(t.AddStr("items"), t.AddArr(itemNodes));
    t.root = t.AddObj(rootMembers);
    if (t.full) {
        *why = kTooBig;
        return false;
    }
    return true;
}
}  // namespace melange::netfeed::decode
