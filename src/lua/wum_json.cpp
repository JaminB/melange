// wum.json (Melange 0.18): encode and decode JSON for client mods, exactly.
//
//   * Integers are exact: a Lua integer encodes as digits, and a JSON number with no fraction or exponent that fits
//     int64 decodes to a Lua integer (2^53+1 survives). Anything else is a float; a float with no fraction below
//     2^53 encodes without ".0".
//   * Lua has no null and no empty-array/empty-object split, so three markers exist: wum.json.null (a sentinel),
//     wum.json.array(t) and wum.json.object(t) (tag a table and return it). An empty table encodes as {} unless it
//     is tagged array. The decoder returns wum.json.null for every JSON null (a key with null is present, an absent
//     key is nil) and tags every empty array it builds, so [] round-trips.
//   * Strict RFC 8259: UTF-8 is checked (input and output strings), no comments, no trailing commas, no duplicate
//     keys, nesting at most 64 deep, text at most 4 MB. Errors come back as nil, message, never as a Lua error.
//
// Pure client-VM presentation code: nothing here touches the sim.
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "lua/sandbox_core.h"

namespace melange::sandbox {
namespace {
constexpr int kDepth = 64;
constexpr size_t kMaxText = 4u << 20;
constexpr const char kNullKey[] = "melange.json.null";
constexpr const char kArrayKey[] = "melange.json.array";
constexpr const char kObjectKey[] = "melange.json.object";

// Strict UTF-8 (no overlong forms, no surrogates, nothing above U+10FFFF).
bool Utf8Ok(const unsigned char* s, size_t n) {
    for (size_t i = 0; i < n;) {
        const unsigned char c = s[i];
        if (c < 0x80) {
            ++i;
            continue;
        }
        size_t len;
        uint32_t cp;
        if (c >= 0xC2 && c <= 0xDF) len = 2, cp = c & 0x1F;
        else if (c >= 0xE0 && c <= 0xEF) len = 3, cp = c & 0x0F;
        else if (c >= 0xF0 && c <= 0xF4) len = 4, cp = c & 0x07;
        else return false;
        if (i + len > n) return false;
        for (size_t k = 1; k < len; ++k) {
            if ((s[i + k] & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (s[i + k] & 0x3F);
        }
        if ((len == 3 && cp < 0x800) || (len == 4 && cp < 0x10000) || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
            return false;
        i += len;
    }
    return true;
}

void AppendUtf8(std::string& o, uint32_t cp) {
    if (cp < 0x80) o += static_cast<char>(cp);
    else if (cp < 0x800) {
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

// Is the value at idx a table carrying the metatable stored in the registry under `key`?
bool HasMarker(lua_State* L, int idx, const char* key) {
    if (!lua_getmetatable(L, idx)) return false;
    lua_getfield(L, LUA_REGISTRYINDEX, key);
    const bool same = lua_rawequal(L, -1, -2) != 0;
    lua_pop(L, 2);
    return same;
}

bool IsNull(lua_State* L, int idx) {
    if (lua_type(L, idx) != LUA_TUSERDATA) return false;
    lua_getfield(L, LUA_REGISTRYINDEX, kNullKey);
    const bool same = lua_rawequal(L, idx, -1) != 0;
    lua_pop(L, 1);
    return same;
}

// ------------------------------------------------------------------ encode
struct Enc {
    std::string out;
    std::string err;
    bool Fail(std::string m) {
        if (err.empty()) err = std::move(m);
        return false;
    }
    bool Room(size_t extra) { return out.size() + extra <= kMaxText || Fail("result larger than 4 MB"); }
};

bool EncString(Enc& e, const char* s, size_t n) {
    if (!Utf8Ok(reinterpret_cast<const unsigned char*>(s), n)) return e.Fail("strings must be valid UTF-8");
    if (!e.Room(n + 2)) return false;
    e.out += '"';
    for (size_t i = 0; i < n; ++i) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        switch (c) {
            case '"': e.out += "\\\""; break;
            case '\\': e.out += "\\\\"; break;
            case '\b': e.out += "\\b"; break;
            case '\f': e.out += "\\f"; break;
            case '\n': e.out += "\\n"; break;
            case '\r': e.out += "\\r"; break;
            case '\t': e.out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char b[8];
                    snprintf(b, sizeof(b), "\\u%04x", c);
                    e.out += b;
                } else e.out += static_cast<char>(c);
        }
        if (e.out.size() > kMaxText) return e.Fail("result larger than 4 MB");
    }
    e.out += '"';
    return true;
}

bool EncNumber(Enc& e, lua_State* L, int idx) {
    char b[40];
    if (lua_isinteger(L, idx)) {
        snprintf(b, sizeof(b), "%lld", static_cast<long long>(lua_tointeger(L, idx)));
    } else {
        const double d = static_cast<double>(lua_tonumber(L, idx));
        if (!std::isfinite(d)) return e.Fail("numbers must be finite");
        if (d == std::floor(d) && std::fabs(d) < 9007199254740992.0) {
            snprintf(b, sizeof(b), "%lld", static_cast<long long>(d));
        } else {
            for (int prec = 15; prec <= 17; ++prec) {  // the shortest text that reads back to the same double
                snprintf(b, sizeof(b), "%.*g", prec, d);
                if (strtod(b, nullptr) == d) break;
            }
        }
    }
    if (!e.Room(strlen(b))) return false;
    e.out += b;
    return true;
}

// The table at idx: kind 0 = decide by shape, 1 = tagged array, 2 = tagged object.
bool EncValue(Enc& e, lua_State* L, int idx, int depth);

bool EncTable(Enc& e, lua_State* L, int idx, int depth) {
    if (depth > kDepth) return e.Fail("nested more than 64 deep (or a cycle)");
    const bool tagArray = HasMarker(L, idx, kArrayKey), tagObject = !tagArray && HasMarker(L, idx, kObjectKey);
    const lua_Unsigned len = lua_rawlen(L, idx);
    size_t count = 0;
    bool seq = true;  // keys are exactly 1..len
    lua_pushnil(L);
    while (lua_next(L, idx)) {
        ++count;
        if (!lua_isinteger(L, -2) || lua_tointeger(L, -2) < 1 || static_cast<lua_Unsigned>(lua_tointeger(L, -2)) > len)
            seq = false;
        lua_pop(L, 1);
    }
    seq = seq && count == len;
    bool array = tagArray ? true : tagObject ? false : (seq && len > 0);
    if (tagArray && !seq) return e.Fail("wum.json.array: the table is not a sequence 1..n");
    if (!e.Room(2)) return false;
    if (array) {
        e.out += '[';
        for (lua_Unsigned i = 1; i <= len; ++i) {
            if (i > 1) e.out += ',';
            lua_rawgeti(L, idx, static_cast<lua_Integer>(i));
            const bool ok = EncValue(e, L, lua_gettop(L), depth + 1);
            lua_pop(L, 1);
            if (!ok) return false;
        }
        e.out += ']';
        return true;
    }
    std::vector<std::string> keys;
    lua_pushnil(L);
    while (lua_next(L, idx)) {
        if (lua_type(L, -2) != LUA_TSTRING) {
            lua_pop(L, 2);
            return e.Fail("object keys must be strings");
        }
        size_t n;
        const char* k = lua_tolstring(L, -2, &n);
        keys.emplace_back(k, n);
        lua_pop(L, 1);
    }
    std::sort(keys.begin(), keys.end());  // deterministic output
    e.out += '{';
    bool first = true;
    for (const std::string& k : keys) {
        if (!first) e.out += ',';
        first = false;
        if (!EncString(e, k.data(), k.size())) return false;
        e.out += ':';
        lua_pushlstring(L, k.data(), k.size());
        lua_rawget(L, idx);
        const bool ok = EncValue(e, L, lua_gettop(L), depth + 1);
        lua_pop(L, 1);
        if (!ok) return false;
    }
    e.out += '}';
    return true;
}

bool EncValue(Enc& e, lua_State* L, int idx, int depth) {
    switch (lua_type(L, idx)) {
        case LUA_TNIL: return e.Room(4) && (e.out += "null", true);
        case LUA_TBOOLEAN: return e.Room(5) && (e.out += lua_toboolean(L, idx) ? "true" : "false", true);
        case LUA_TNUMBER: return EncNumber(e, L, idx);
        case LUA_TSTRING: {
            size_t n;
            const char* s = lua_tolstring(L, idx, &n);
            return EncString(e, s, n);
        }
        case LUA_TTABLE: return EncTable(e, L, idx, depth);
        case LUA_TUSERDATA:
            if (IsNull(L, idx)) return e.Room(4) && (e.out += "null", true);
            return e.Fail("cannot encode a userdata value");
        default: return e.Fail(std::string("cannot encode a ") + luaL_typename(L, idx) + " value");
    }
}

int JsonEncode(lua_State* L) {
    luaL_checkany(L, 1);
    if (!lua_checkstack(L, kDepth * 4 + 24)) return luaL_error(L, "wum.json.encode: stack");
    Enc e;
    e.out.reserve(256);
    if (!EncValue(e, L, 1, 1)) {
        lua_pushnil(L);
        lua_pushlstring(L, e.err.data(), e.err.size());
        return 2;
    }
    lua_pushlstring(L, e.out.data(), e.out.size());
    return 1;
}

// ------------------------------------------------------------------ decode
struct Dec {
    lua_State* L;
    const char* s;
    size_t n, i = 0;
    std::string err;
    bool Fail(const char* m) {
        if (err.empty()) {
            size_t line = 1, col = 1;
            for (size_t k = 0; k < i && k < n; ++k) {
                if (s[k] == '\n') ++line, col = 1;
                else ++col;
            }
            err = std::string(m) + " at " + std::to_string(line) + ":" + std::to_string(col);
        }
        return false;
    }
    void Ws() {
        while (i < n && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) ++i;
    }
};

int Hex(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool Hex4(Dec& d, uint32_t* out) {
    if (d.i + 4 > d.n) return d.Fail("bad \\u escape");
    uint32_t v = 0;
    for (int k = 0; k < 4; ++k) {
        const int h = Hex(d.s[d.i + k]);
        if (h < 0) return d.Fail("bad \\u escape");
        v = v * 16 + static_cast<uint32_t>(h);
    }
    d.i += 4;
    *out = v;
    return true;
}

// d.s[d.i] is the opening quote. On success the (already UTF-8 checked) string is in `out`.
bool DecString(Dec& d, std::string& out) {
    ++d.i;
    out.clear();
    while (true) {
        if (d.i >= d.n) return d.Fail("unterminated string");
        const unsigned char c = static_cast<unsigned char>(d.s[d.i]);
        if (c == '"') {
            ++d.i;
            return true;
        }
        if (c < 0x20) return d.Fail("control character in string");
        if (c != '\\') {
            out += static_cast<char>(c);
            ++d.i;
            continue;
        }
        ++d.i;
        if (d.i >= d.n) return d.Fail("unterminated string");
        const char x = d.s[d.i++];
        switch (x) {
            case '"': out += '"'; break;
            case '\\': out += '\\'; break;
            case '/': out += '/'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u': {
                uint32_t cp;
                if (!Hex4(d, &cp)) return false;
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    uint32_t lo;
                    if (d.i + 1 < d.n && d.s[d.i] == '\\' && d.s[d.i + 1] == 'u') {
                        d.i += 2;
                        if (!Hex4(d, &lo)) return false;
                        if (lo < 0xDC00 || lo > 0xDFFF) return d.Fail("unpaired surrogate");
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    } else return d.Fail("unpaired surrogate");
                } else if (cp >= 0xDC00 && cp <= 0xDFFF) return d.Fail("unpaired surrogate");
                AppendUtf8(out, cp);
                break;
            }
            default: --d.i; return d.Fail("bad escape");
        }
    }
}

bool DecNumber(Dec& d) {
    const size_t start = d.i;
    size_t p = d.i;
    if (p < d.n && d.s[p] == '-') ++p;
    if (p >= d.n) return d.Fail("bad number");
    if (d.s[p] == '0') ++p;
    else if (d.s[p] >= '1' && d.s[p] <= '9') while (p < d.n && d.s[p] >= '0' && d.s[p] <= '9') ++p;
    else return d.Fail("bad number");
    bool real = false;
    if (p < d.n && d.s[p] == '.') {
        real = true;
        ++p;
        const size_t k = p;
        while (p < d.n && d.s[p] >= '0' && d.s[p] <= '9') ++p;
        if (p == k) {
            d.i = p;
            return d.Fail("bad number");
        }
    }
    if (p < d.n && (d.s[p] == 'e' || d.s[p] == 'E')) {
        real = true;
        ++p;
        if (p < d.n && (d.s[p] == '+' || d.s[p] == '-')) ++p;
        const size_t k = p;
        while (p < d.n && d.s[p] >= '0' && d.s[p] <= '9') ++p;
        if (p == k) {
            d.i = p;
            return d.Fail("bad number");
        }
    }
    const std::string text(d.s + start, p - start);
    d.i = p;
    if (!real) {
        errno = 0;
        char* end = nullptr;
        const long long v = strtoll(text.c_str(), &end, 10);
        if (errno == 0 && end && *end == 0) {
            lua_pushinteger(d.L, static_cast<lua_Integer>(v));
            return true;
        }
    }
    const double v = strtod(text.c_str(), nullptr);  // beyond int64 (or with a fraction/exponent): a float
    if (!std::isfinite(v)) return d.Fail("number out of range");
    lua_pushnumber(d.L, static_cast<lua_Number>(v));
    return true;
}

bool DecValue(Dec& d, int depth);

bool DecContainer(Dec& d, int depth, bool object) {
    if (depth > kDepth) return d.Fail("nested more than 64 deep");
    lua_State* L = d.L;
    ++d.i;
    lua_newtable(L);
    const int t = lua_gettop(L);
    const char close = object ? '}' : ']';
    d.Ws();
    if (d.i < d.n && d.s[d.i] == close) {
        ++d.i;
        if (!object) {
            lua_getfield(L, LUA_REGISTRYINDEX, kArrayKey);
            lua_setmetatable(L, t);
        }
        return true;
    }
    lua_Integer idx = 0;
    std::string key;
    while (true) {
        d.Ws();
        if (object) {
            if (d.i >= d.n || d.s[d.i] != '"') return d.Fail("expected a string key");
            if (!DecString(d, key)) return false;
            d.Ws();
            if (d.i >= d.n || d.s[d.i] != ':') return d.Fail("expected ':'");
            ++d.i;
            d.Ws();
            lua_pushlstring(L, key.data(), key.size());
            lua_pushvalue(L, -1);
            lua_rawget(L, t);
            const bool dup = !lua_isnil(L, -1);
            lua_pop(L, 1);
            if (dup) return d.Fail("duplicate key");
            if (!DecValue(d, depth + 1)) return false;
            lua_rawset(L, t);
        } else {
            if (!DecValue(d, depth + 1)) return false;
            lua_rawseti(L, t, ++idx);
        }
        d.Ws();
        if (d.i >= d.n) return d.Fail("unterminated value");
        if (d.s[d.i] == ',') {
            ++d.i;
            continue;
        }
        if (d.s[d.i] == close) {
            ++d.i;
            return true;
        }
        return d.Fail(object ? "expected ',' or '}'" : "expected ',' or ']'");
    }
}

bool DecValue(Dec& d, int depth) {
    d.Ws();
    if (d.i >= d.n) return d.Fail("unexpected end of text");
    const char c = d.s[d.i];
    switch (c) {
        case '{': return DecContainer(d, depth, true);
        case '[': return DecContainer(d, depth, false);
        case '"': {
            std::string v;
            if (!DecString(d, v)) return false;
            lua_pushlstring(d.L, v.data(), v.size());
            return true;
        }
        case 't':
            if (d.n - d.i >= 4 && memcmp(d.s + d.i, "true", 4) == 0) return d.i += 4, lua_pushboolean(d.L, 1), true;
            return d.Fail("bad value");
        case 'f':
            if (d.n - d.i >= 5 && memcmp(d.s + d.i, "false", 5) == 0) return d.i += 5, lua_pushboolean(d.L, 0), true;
            return d.Fail("bad value");
        case 'n':
            if (d.n - d.i >= 4 && memcmp(d.s + d.i, "null", 4) == 0) {
                d.i += 4;
                lua_getfield(d.L, LUA_REGISTRYINDEX, kNullKey);
                return true;
            }
            return d.Fail("bad value");
        default:
            if (c == '-' || (c >= '0' && c <= '9')) return DecNumber(d);
            return d.Fail("bad value");
    }
}

int JsonDecode(lua_State* L) {
    size_t n;
    const char* s = luaL_checklstring(L, 1, &n);
    if (!lua_checkstack(L, kDepth * 3 + 24)) return luaL_error(L, "wum.json.decode: stack");
    auto fail = [&](const std::string& m) {
        lua_pushnil(L);
        lua_pushlstring(L, m.data(), m.size());
        return 2;
    };
    if (n > kMaxText) return fail("text larger than 4 MB");
    if (!Utf8Ok(reinterpret_cast<const unsigned char*>(s), n)) return fail("text is not valid UTF-8");
    const int top = lua_gettop(L);
    Dec d{L, s, n};
    if (!DecValue(d, 1)) {
        lua_settop(L, top);
        return fail(d.err);
    }
    d.Ws();
    if (d.i != n) {
        lua_settop(L, top);
        d.Fail("trailing characters");
        return fail(d.err);
    }
    return 1;
}

// wum.json.array(t) / object(t): tag a table (a new empty one when omitted) and return it. A tagged table keeps
// its tag for good; getmetatable is not reachable from mods and the tag is protected.
int Tag(lua_State* L, const char* key) {
    if (lua_isnoneornil(L, 1)) lua_newtable(L);
    else luaL_checktype(L, 1, LUA_TTABLE);
    lua_settop(L, 1);
    if (lua_getmetatable(L, 1)) {
        lua_getfield(L, LUA_REGISTRYINDEX, kArrayKey);
        const bool a = lua_rawequal(L, -1, -2) != 0;
        lua_getfield(L, LUA_REGISTRYINDEX, kObjectKey);
        const bool o = lua_rawequal(L, -1, -3) != 0;
        lua_pop(L, 3);
        if (!a && !o) return luaL_error(L, "the table already has a metatable");
    }
    lua_getfield(L, LUA_REGISTRYINDEX, key);
    lua_setmetatable(L, 1);
    return 1;
}
int JsonArray(lua_State* L) { return Tag(L, kArrayKey); }
int JsonObject(lua_State* L) { return Tag(L, kObjectKey); }

int NullToString(lua_State* L) {
    lua_pushliteral(L, "wum.json.null");
    return 1;
}

void NewMarkerMeta(lua_State* L, const char* key, const char* name) {
    lua_newtable(L);
    lua_pushstring(L, name);
    lua_setfield(L, -2, "__name");
    lua_pushboolean(L, 0);
    lua_setfield(L, -2, "__metatable");
    lua_setfield(L, LUA_REGISTRYINDEX, key);
}

void Shared(lua_State* L, int wum) {
    static const luaL_Reg kJson[] = {{"encode", JsonEncode}, {"decode", JsonDecode}, {"array", JsonArray},
                                     {"object", JsonObject}, {nullptr, nullptr}};
    NewMarkerMeta(L, kArrayKey, "wum.json.array");
    NewMarkerMeta(L, kObjectKey, "wum.json.object");
    lua_newuserdatauv(L, 1, 0);  // the null sentinel
    lua_newtable(L);
    lua_pushcfunction(L, &NullToString);
    lua_setfield(L, -2, "__tostring");
    lua_pushboolean(L, 0);
    lua_setfield(L, -2, "__metatable");
    lua_setmetatable(L, -2);
    lua_pushvalue(L, -1);
    lua_setfield(L, LUA_REGISTRYINDEX, kNullKey);
    const int nullIdx = lua_gettop(L);
    lua_newtable(L);
    RegisterFunctions(L, -1, kJson);
    lua_pushvalue(L, nullIdx);
    lua_setfield(L, -2, "null");
    lua_setfield(L, wum, "json");
    lua_pop(L, 1);
}

const LibRegistrar g_reg(&Shared, nullptr);
}  // namespace

bool EncodeLuaJson(lua_State* L, int idx, std::string* out, std::string* err) {
    idx = lua_absindex(L, idx);
    if (!lua_checkstack(L, kDepth * 4 + 24)) {
        *err = "stack";
        return false;
    }
    Enc e;
    e.out.reserve(256);
    if (!EncValue(e, L, idx, 1)) {
        *err = e.err;
        return false;
    }
    *out = std::move(e.out);
    return true;
}

bool DecodeLuaJson(lua_State* L, const std::string& text, std::string* err) {
    if (!lua_checkstack(L, kDepth * 3 + 24)) {
        *err = "stack";
        return false;
    }
    if (text.size() > kMaxText) {
        *err = "text larger than 4 MB";
        return false;
    }
    const int top = lua_gettop(L);
    Dec d{L, text.data(), text.size()};
    if (!DecValue(d, 1)) {
        lua_settop(L, top);
        *err = d.err;
        return false;
    }
    d.Ws();
    if (d.i != text.size()) {
        lua_settop(L, top);
        d.Fail("trailing characters");
        *err = d.err;
        return false;
    }
    return true;
}
}  // namespace melange::sandbox
