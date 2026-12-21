// wum.sim.hints and wum.sim.note (sim_notes.h). Lua 5.0 rules: lua_error is a longjmp, so the trampolines raise only
// after every C++ object of the call is gone (Raise with a static buffer), as sim_api.cpp does.
#include "lua/sim/sim_notes.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>

#include "lua/sim/bridge_internal.h"
#include "mods/spice_ai.h"
#include "tools/json_read.h"

namespace melange::simnotes {
namespace {
namespace l5 = lua50;

std::mutex g_mx;
std::vector<std::pair<std::string, std::string>> g_pending;   // SetHints
bool g_frozen = false;
std::map<std::string, json::Value> g_hints;                   // frozen for the match
std::map<std::string, std::map<std::string, std::string>> g_notes;
uint32_t g_seq = 0;
Sink g_sink = nullptr;
char g_err[160];

int Raise(l5::State* L) {
    l5::A().pushstring(L, g_err);
    l5::A().error(L);
    return 0;
}

int ModIndex(l5::State* L) { return static_cast<int>(l5::A().tonumber(L, l5::kGlobals - 1)); }

bool Utf8(const char* s, size_t n) {
    for (size_t i = 0; i < n;) {
        const auto c = static_cast<unsigned char>(s[i]);
        const size_t k = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        if (!k || i + k > n) return false;
        for (size_t j = 1; j < k; ++j)
            if ((static_cast<unsigned char>(s[i + j]) & 0xC0) != 0x80) return false;
        i += k;
    }
    return true;
}

void Quote(const char* s, size_t n, std::string* out) {
    *out += '"';
    for (size_t i = 0; i < n; ++i) {
        const auto ch = static_cast<unsigned char>(s[i]);
        switch (ch) {
            case '"': *out += "\\\""; break;
            case '\\': *out += "\\\\"; break;
            case '\n': *out += "\\n"; break;
            case '\r': *out += "\\r"; break;
            case '\t': *out += "\\t"; break;
            default:
                if (ch < 0x20) {
                    char b[8];
                    snprintf(b, sizeof b, "\\u%04x", ch);
                    *out += b;
                } else {
                    *out += static_cast<char>(ch);
                }
        }
    }
    *out += '"';
}

bool Num(float f, std::string* out) {
    if (!std::isfinite(f)) return false;
    char b[32];
    if (std::floor(f) == f && std::fabs(f) < 1e15f) snprintf(b, sizeof b, "%.0f", static_cast<double>(f));
    else snprintf(b, sizeof b, "%.9g", static_cast<double>(f));
    *out += b;
    return true;
}

struct Walk {
    l5::State* L;
    const char* why = nullptr;
    bool Fail(const char* w) {
        if (!why) why = w;
        return false;
    }
    // Only type, tonumber, tostring (of strings: no conversion in place), strlen and next: nothing allocates in the VM.
    bool Value(int idx, int depth, std::string* out) {
        const auto& a = l5::A();
        switch (a.type(L, idx)) {
            case l5::kTBoolean: *out += a.toboolean(L, idx) ? "true" : "false"; return true;
            case l5::kTNumber: return Num(a.tonumber(L, idx), out) || Fail("a number is not finite");
            case l5::kTString: {
                const char* s = a.tostring(L, idx);
                const size_t n = a.strlen(L, idx);
                if (!Utf8(s, n)) return Fail("a string is not UTF-8");
                Quote(s, n, out);
                return true;
            }
            case l5::kTTable: return Table(idx, depth, out);
            default: return Fail("only tables, strings, numbers and booleans can be noted");
        }
    }
    bool Table(int idx, int depth, std::string* out) {
        if (depth >= kMaxDepth) return Fail("the value is nested too deep (8 levels)");
        const auto& a = l5::A();
        if (idx < 0) idx = a.gettop(L) + idx + 1;
        struct Entry {
            bool numeric;
            float n;
            std::string key, text;
        };
        std::vector<Entry> entries;
        a.pushnil(L);
        while (a.next(L, idx)) {
            Entry e;
            const int kt = a.type(L, -2);
            if (kt == l5::kTNumber) {
                e.numeric = true;
                e.n = a.tonumber(L, -2);
                if (!Num(e.n, &e.key)) {
                    a.settop(L, idx);
                    return Fail("a key is not finite");
                }
            } else if (kt == l5::kTString) {
                e.numeric = false;
                e.n = 0;
                const char* s = a.tostring(L, -2);
                const size_t n = a.strlen(L, -2);
                if (!Utf8(s, n)) {
                    a.settop(L, idx);
                    return Fail("a key is not UTF-8");
                }
                e.key.assign(s, n);
            } else {
                a.settop(L, idx);
                return Fail("table keys must be strings or numbers");
            }
            if (!Value(a.gettop(L), depth + 1, &e.text)) {
                a.settop(L, idx);
                return false;
            }
            entries.push_back(std::move(e));
            a.settop(L, a.gettop(L) - 1);   // pop the value, keep the key for next
            size_t bytes = out->size();
            for (const Entry& x : entries) bytes += x.key.size() + x.text.size() + 4;
            if (bytes > kMaxValueBytes) {
                a.settop(L, idx);
                return Fail("the value is over 1024 bytes as JSON");
            }
        }
        // An array: keys 1..n, all numeric.
        const size_t n = entries.size();
        bool array = n > 0;
        for (const Entry& e : entries)
            if (!e.numeric || e.n < 1 || e.n > static_cast<float>(n) || std::floor(e.n) != e.n) array = false;
        if (array) {
            std::sort(entries.begin(), entries.end(), [](const Entry& x, const Entry& y) { return x.n < y.n; });
            *out += '[';
            for (size_t i = 0; i < n; ++i) {
                if (i) *out += ',';
                *out += entries[i].text;
            }
            *out += ']';
            return true;
        }
        std::sort(entries.begin(), entries.end(), [](const Entry& x, const Entry& y) { return x.key < y.key; });
        for (size_t i = 1; i < n; ++i)
            if (entries[i].key == entries[i - 1].key) return Fail("two keys write the same JSON name");
        *out += '{';
        for (size_t i = 0; i < n; ++i) {
            if (i) *out += ',';
            Quote(entries[i].key.data(), entries[i].key.size(), out);
            *out += ':';
            *out += entries[i].text;
        }
        *out += '}';
        return true;
    }
};

void Freeze() {
    if (g_frozen) return;
    g_frozen = true;
    g_hints.clear();
    for (const auto& [id, text] : g_pending) {
        json::Value v;
        json::Error e;
        if (json::Parse(text, &v, &e)) g_hints[id] = std::move(v);
    }
}

void Push(l5::State* L, const json::Value& v) {
    const auto& a = l5::A();
    switch (v.type) {
        case json::Type::Bool: a.pushboolean(L, v.boolean ? 1 : 0); return;
        case json::Type::Number: a.pushnumber(L, static_cast<float>(v.number)); return;
        case json::Type::String: a.pushlstring(L, v.string.data(), v.string.size()); return;
        case json::Type::Array: {
            a.newtable(L);
            const int t = a.gettop(L);
            for (size_t i = 0; i < v.items.size(); ++i) {
                Push(L, v.items[i]);
                a.rawseti(L, t, static_cast<int>(i + 1));
            }
            return;
        }
        case json::Type::Object: {
            a.newtable(L);
            const int t = a.gettop(L);
            for (const auto& [k, x] : v.members) {
                a.pushlstring(L, k.data(), k.size());
                Push(L, x);
                a.rawset(L, t);
            }
            return;
        }
        default: a.pushnil(L); return;
    }
}

// What LNote decided, with no C++ object left alive when it raises.
enum class NoteRc { Ok, Same, Refused, Error };
NoteRc DoNote(l5::State* L) {
    const auto& a = l5::A();
    const char* mod = simbridge::ModIdAt(ModIndex(L));
    if (!mod) {
        snprintf(g_err, sizeof g_err, "wum.sim.note: no mod is running");
        return NoteRc::Error;
    }
    if (a.type(L, 1) != l5::kTString) {
        snprintf(g_err, sizeof g_err, "wum.sim.note: expected (key, value)");
        return NoteRc::Error;
    }
    const std::string key(a.tostring(L, 1), a.strlen(L, 1));
    if (!spice::ai::ValidNoteKey(key)) {
        snprintf(g_err, sizeof g_err, "wum.sim.note: a key is 1-48 of A-Z a-z 0-9 _ . - (not starting with . or -)");
        return NoteRc::Error;
    }
    std::string text;
    const int vt = a.type(L, 2);
    if (vt != l5::kTNone && vt != l5::kTNil) {
        Walk w{L};
        if (!w.Value(2, 0, &text)) {
            snprintf(g_err, sizeof g_err, "%s", w.why ? w.why : "the value cannot be noted");
            return NoteRc::Refused;
        }
        if (text.size() > kMaxValueBytes) {
            snprintf(g_err, sizeof g_err, "the value is over 1024 bytes as JSON");
            return NoteRc::Refused;
        }
    }
    Note n;
    Sink sink = nullptr;
    {
        std::lock_guard lk(g_mx);
        auto& keys = g_notes[mod];
        auto it = keys.find(key);
        if (text.empty()) {
            if (it == keys.end()) return NoteRc::Same;
            keys.erase(it);
        } else if (it != keys.end()) {
            if (it->second == text) return NoteRc::Same;
            it->second = text;
        } else {
            if (keys.size() >= kMaxKeysPerMod) {
                snprintf(g_err, sizeof g_err, "%s has 64 notes already (clear one with nil)", mod);
                return NoteRc::Refused;
            }
            keys.emplace(key, text);
        }
        n.mod = mod;
        n.key = key;
        n.json = std::move(text);
        n.seq = ++g_seq;
        sink = g_sink;
    }
    if (sink) sink(n);
    return NoteRc::Ok;
}
}  // namespace

void SetHints(std::vector<std::pair<std::string, std::string>> blocks) {
    std::lock_guard lk(g_mx);
    g_pending = std::move(blocks);
}

void SetSink(Sink s) {
    std::lock_guard lk(g_mx);
    g_sink = s;
}

std::vector<Note> Read(const char* mod) {
    std::lock_guard lk(g_mx);
    std::vector<Note> out;
    for (const auto& [m, keys] : g_notes) {
        if (mod && m != mod) continue;
        for (const auto& [k, text] : keys) out.push_back({m, k, text, 0});
    }
    return out;
}

void EndMatch() {
    std::lock_guard lk(g_mx);
    g_notes.clear();
    g_seq = 0;
    g_frozen = false;
    g_hints.clear();
}

bool ToJson(l5::State* L, int idx, std::string* out, const char** why) {
    Walk w{L};
    out->clear();
    const bool ok = w.Value(idx, 0, out);
    if (why) *why = w.why;
    return ok;
}

int __cdecl LHints(l5::State* L) {
    const auto& a = l5::A();
    const int t = a.type(L, 1);
    const char* id = nullptr;
    if (t == l5::kTNone || t == l5::kTNil) {
        id = simbridge::ModIdAt(ModIndex(L));
    } else if (t == l5::kTString) {
        id = a.tostring(L, 1);
    } else {
        snprintf(g_err, sizeof g_err, "wum.sim.hints: expected ([mod id])");
        return Raise(L);
    }
    const json::Value* v = nullptr;
    {
        std::lock_guard lk(g_mx);
        Freeze();
        if (id) {
            auto it = g_hints.find(id);
            if (it != g_hints.end()) v = &it->second;
        }
    }
    // g_hints changes only in EndMatch (VM closed) and Freeze (this thread): v stays valid while we push.
    if (!v) {
        a.pushnil(L);
        return 1;
    }
    Push(L, *v);
    return 1;
}

int __cdecl LNote(l5::State* L) {
    const auto& a = l5::A();
    switch (DoNote(L)) {
        case NoteRc::Ok:
        case NoteRc::Same: a.pushboolean(L, 1); return 1;
        case NoteRc::Refused:
            a.pushnil(L);
            a.pushstring(L, g_err);
            return 2;
        case NoteRc::Error: break;
    }
    return Raise(L);
}
}  // namespace melange::simnotes
