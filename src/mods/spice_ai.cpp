// The spice.json "ai" block, version 1: validation and canonical form (spice_ai.h). Pure: no game state.
#include "mods/spice_ai.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>
#include <string_view>

#include "tools/json_read.h"

namespace melange::spice::ai {
namespace {
using json::Type;
using json::Value;

constexpr double kMaxMagnitude = 10000;   // distances, radii, ticks, burst offsets
constexpr int kMaxPassDepth = 4;          // pass-through values inside mechanics and levels
constexpr size_t kMaxPassItems = 32;      // members or items of one pass-through object or array

bool Lower(char c) { return c >= 'a' && c <= 'z'; }
bool Digit(char c) { return c >= '0' && c <= '9'; }
bool Alpha(char c) { return Lower(c) || (c >= 'A' && c <= 'Z'); }

// ^[a-z][a-z0-9-]{0,31}$: a role, a strike condition, an effect, a value key, a kind
bool Token(const std::string& s) {
    if (s.empty() || s.size() > 32 || !Lower(s[0])) return false;
    for (char c : s)
        if (!Lower(c) && !Digit(c) && c != '-') return false;
    return true;
}

// ^[A-Za-z][A-Za-z0-9_]{0,63}$: a weapon container name (kWeaponBazooka, kWeaponGraveSpade)
bool WeaponName(const std::string& s) {
    if (s.empty() || s.size() > 64 || !Alpha(s[0])) return false;
    for (char c : s)
        if (!Alpha(c) && !Digit(c) && c != '_') return false;
    return true;
}

// ^[a-z0-9][a-z0-9_-]{0,63}$: a level slug as "levels" declares it
bool Slug(const std::string& s) {
    if (s.empty() || s.size() > 64 || !(Lower(s[0]) || Digit(s[0]))) return false;
    for (char c : s)
        if (!Lower(c) && !Digit(c) && c != '_' && c != '-') return false;
    return true;
}

// ^[a-z0-9][a-z0-9_-]*(\.[A-Za-z0-9_-]+)+$, at most 64: a mechanic id ("sandtide.line")
bool MechanicId(const std::string& s) {
    if (s.empty() || s.size() > 64) return false;
    const size_t dot = s.find('.');
    if (dot == std::string::npos || dot == 0 || !Slug(s.substr(0, dot))) return false;
    bool segment = false;
    for (size_t i = dot + 1; i < s.size(); ++i) {
        const char c = s[i];
        if (c == '.') {
            if (!segment) return false;
            segment = false;
        } else if (Alpha(c) || Digit(c) || c == '_' || c == '-') {
            segment = true;
        } else {
            return false;
        }
    }
    return segment;
}

bool Utf8(const std::string& s) {
    for (size_t i = 0; i < s.size();) {
        const auto c = static_cast<unsigned char>(s[i]);
        size_t n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        if (!n || i + n > s.size()) return false;
        for (size_t k = 1; k < n; ++k)
            if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) return false;
        i += n;
    }
    return true;
}

Value Obj() {
    Value v;
    v.type = Type::Object;
    return v;
}
Value Arr() {
    Value v;
    v.type = Type::Array;
    return v;
}

struct Ctx {
    std::string err;
    std::vector<std::string>* ignored;
    bool Fail(const std::string& path, const std::string& why) {
        if (err.empty()) err = path + ": " + why;
        return false;
    }
    void Ignore(const std::string& path) { ignored->push_back(path + ": not a key ai version 1 knows (ignored)"); }
};

bool Number(Ctx& c, const std::string& path, const Value& v, double lo, double hi, bool integer = false) {
    if (!v.IsNumber() || !std::isfinite(v.number)) return c.Fail(path, "must be a number");
    if (integer && !v.IsInteger()) return c.Fail(path, "must be a whole number");
    if (v.number < lo || v.number > hi) {
        char b[96];
        snprintf(b, sizeof b, "must be %g to %g", lo, hi);
        return c.Fail(path, b);
    }
    return true;
}

bool Text(Ctx& c, const std::string& path, const Value& v, size_t max) {
    if (!v.IsString()) return c.Fail(path, "must be a string");
    if (v.string.empty() || v.string.size() > max) return c.Fail(path, "must be 1 to " + std::to_string(max) + " bytes");
    return true;
}

bool OneOf(Ctx& c, const std::string& path, const Value& v, std::initializer_list<const char*> options) {
    if (v.IsString())
        for (const char* o : options)
            if (v.string == o) return true;
    std::string list;
    for (const char* o : options) list += (list.empty() ? "" : ", ") + std::string(o);
    return c.Fail(path, "must be one of " + list);
}

bool NoteRefAt(Ctx& c, const std::string& path, const Value& v) {
    if (!v.IsString() || !ValidNoteRef(v.string)) return c.Fail(path, "must name a note as \"<mod>.<key>\"");
    return true;
}

// Data a mechanic or level hint passes through unchanged: no null, bounded depth, size and text.
bool Pass(Ctx& c, const std::string& path, const Value& v, int depth) {
    switch (v.type) {
        case Type::Null: return c.Fail(path, "null is not allowed");
        case Type::Bool: return true;
        case Type::Number: return std::isfinite(v.number) || c.Fail(path, "must be a finite number");
        case Type::String: return Text(c, path, v, kMaxText);
        case Type::Array:
        case Type::Object: {
            if (depth >= kMaxPassDepth) return c.Fail(path, "nested too deep");
            const size_t n = v.IsArray() ? v.items.size() : v.members.size();
            if (n > kMaxPassItems) return c.Fail(path, "more than " + std::to_string(kMaxPassItems) + " entries");
            if (v.IsArray()) {
                for (size_t i = 0; i < n; ++i)
                    if (!Pass(c, path + "[" + std::to_string(i) + "]", v.items[i], depth + 1)) return false;
            } else {
                for (const auto& [k, x] : v.members)
                    if (!Pass(c, path + "." + k, x, depth + 1)) return false;
            }
            return true;
        }
    }
    return false;
}

bool ObjectAt(Ctx& c, const std::string& path, const Value& v) { return v.IsObject() || c.Fail(path, "must be an object"); }

bool Weapon(Ctx& c, const std::string& path, const Value& w, Value* out) {
    if (!ObjectAt(c, path, w)) return false;
    *out = Obj();
    for (const auto& [k, v] : w.members) {
        const std::string p = path + "." + k;
        if (k == "roles") {
            if (!v.IsArray() || v.items.empty() || v.items.size() > 8) return c.Fail(p, "must be an array of 1 to 8 roles");
            std::set<std::string> seen;
            for (const Value& r : v.items) {
                if (!r.IsString() || !Token(r.string)) return c.Fail(p, "a role is 1-32 of a-z, 0-9 and '-', starting with a letter");
                if (!seen.insert(r.string).second) return c.Fail(p, "role '" + r.string + "' is listed twice");
            }
        } else if (k == "fire") {
            if (!OneOf(c, p, v, {"tap", "charge", "charge-auto", "hold", "press-again"})) return false;
        } else if (k == "strike") {
            if (!ObjectAt(c, p, v)) return false;
            const Value* when = v.Get("when");
            if (!when || !when->IsString() || !Token(when->string)) return c.Fail(p + ".when", "must be a condition token");
            for (const auto& [sk, sv] : v.members) {
                if (sk == "when") continue;
                if (sk == "reach") {
                    if (!Number(c, p + ".reach", sv, 0, kMaxMagnitude)) return false;
                } else {
                    return c.Fail(p + "." + sk, "is not a strike key (when, reach)");
                }
            }
        } else if (k == "dig") {
            if (!ObjectAt(c, p, v)) return false;
            for (const auto& [dk, dv] : v.members) {
                const std::string dp = p + "." + dk;
                if (dk == "reachMin" || dk == "reachMax" || dk == "radius") {
                    if (!Number(c, dp, dv, 0, kMaxMagnitude)) return false;
                } else if (dk == "strokeTicks") {
                    if (!Number(c, dp, dv, 0, kMaxMagnitude, true)) return false;
                } else if (dk == "endsTurn") {
                    if (!dv.IsBool()) return c.Fail(dp, "must be true or false");
                } else {
                    return c.Fail(dp, "is not a dig key (reachMin, reachMax, radius, strokeTicks, endsTurn)");
                }
            }
            const Value *lo = v.Get("reachMin"), *hi = v.Get("reachMax");
            if (lo && hi && lo->number > hi->number) return c.Fail(p + ".reachMin", "must not be above reachMax");
        } else if (k == "once") {
            if (!ObjectAt(c, p, v)) return false;
            const Value* per = v.Get("per");
            if (!per || !OneOf(c, p + ".per", *per, {"team", "worm", "match"})) return per ? false : c.Fail(p + ".per", "is required");
            const Value* eff = v.Get("effect");
            if (!eff || !eff->IsString() || !Token(eff->string)) return c.Fail(p + ".effect", "must be an effect token");
            for (const auto& [ok, ov] : v.members) {
                if (ok == "per" || ok == "effect") continue;
                if (ok == "note") {
                    if (!NoteRefAt(c, p + ".note", ov)) return false;
                } else {
                    return c.Fail(p + "." + ok, "is not a once key (per, effect, note)");
                }
            }
        } else if (k == "value") {
            if (!ObjectAt(c, p, v)) return false;
            if (v.members.empty() || v.members.size() > 16) return c.Fail(p, "must have 1 to 16 entries");
            for (const auto& [vk, vv] : v.members) {
                if (!Token(vk)) return c.Fail(p + "." + vk, "a value key is a token (a-z, 0-9, '-')");
                if (!Number(c, p + "." + vk, vv, 0, 100)) return false;
            }
        } else if (k == "extraBursts") {
            if (!v.IsArray() || v.items.empty() || v.items.size() > 16) return c.Fail(p, "must be an array of 1 to 16 [x, y, z] offsets");
            for (size_t i = 0; i < v.items.size(); ++i) {
                const Value& b = v.items[i];
                const std::string bp = p + "[" + std::to_string(i) + "]";
                if (!b.IsArray() || b.items.size() != 3) return c.Fail(bp, "must be [x, y, z]");
                for (const Value& n : b.items)
                    if (!Number(c, bp, n, -kMaxMagnitude, kMaxMagnitude)) return false;
            }
        } else if (k == "poison") {
            if (!v.IsBool()) return c.Fail(p, "must be true or false");
        } else if (k == "fuse") {
            if (v.IsNumber()) {
                if (!Number(c, p, v, 0, 60000)) return false;
            } else if (!OneOf(c, p, v, {"impact", "timed", "adjustable", "none"})) {
                return c.Fail(p, "must be impact, timed, adjustable, none or a time in ms (0 to 60000)");
            }
        } else if (k == "note") {
            if (!Text(c, p, v, kMaxText)) return false;
        } else {
            c.Ignore(p);
            continue;
        }
        out->members.emplace_back(k, v);
    }
    return true;
}

bool Mechanic(Ctx& c, const std::string& path, const Value& m, std::set<std::string>* ids, Value* out) {
    if (!ObjectAt(c, path, m)) return false;
    const Value* id = m.Get("id");
    if (!id || !id->IsString() || !MechanicId(id->string))
        return c.Fail(path + ".id", "must be \"<mod>.<name>\" (at most 64 characters)");
    if (!ids->insert(id->string).second) return c.Fail(path + ".id", "'" + id->string + "' is listed twice");
    const Value* kind = m.Get("kind");
    if (!kind || !kind->IsString() || !Token(kind->string)) return c.Fail(path + ".kind", "must be a kind token");
    for (const auto& [k, v] : m.members) {
        const std::string p = path + "." + k;
        if (k == "id" || k == "kind") continue;
        if (k == "mode") {
            if (!Text(c, p, v, 64)) return false;
        } else if (k == "note") {
            if (!NoteRefAt(c, p, v)) return false;
        } else if (k == "advice") {
            if (!Text(c, p, v, kMaxText)) return false;
        } else if (!Pass(c, p, v, 1)) {
            return false;
        }
    }
    *out = m;
    return true;
}

bool Level(Ctx& c, const std::string& path, const Value& l, Value* out) {
    if (!ObjectAt(c, path, l)) return false;
    for (const auto& [k, v] : l.members) {
        const std::string p = path + "." + k;
        if (k == "hazards") {
            if (!v.IsArray() || v.items.size() > kMaxHazards)
                return c.Fail(p, "must be an array of at most " + std::to_string(kMaxHazards) + " hazards");
            for (size_t i = 0; i < v.items.size(); ++i) {
                const Value& h = v.items[i];
                const std::string hp = p + "[" + std::to_string(i) + "]";
                if (!ObjectAt(c, hp, h)) return false;
                const Value* kind = h.Get("kind");
                if (!kind || !kind->IsString() || !Token(kind->string)) return c.Fail(hp + ".kind", "must be a kind token");
                for (const auto& [hk, hv] : h.members) {
                    if (hk == "kind") continue;
                    if (hk == "note") {
                        if (!NoteRefAt(c, hp + ".note", hv)) return false;
                    } else if (!Pass(c, hp + "." + hk, hv, 2)) {
                        return false;
                    }
                }
            }
        } else if (!Pass(c, p, v, 1)) {
            return false;
        }
    }
    *out = l;
    return true;
}

bool Strings(Ctx& c, const Value& v, const std::string& path) {
    switch (v.type) {
        case Type::String: return Utf8(v.string) || c.Fail(path, "is not valid UTF-8");
        case Type::Array:
            for (const Value& x : v.items)
                if (!Strings(c, x, path)) return false;
            return true;
        case Type::Object:
            for (const auto& [k, x] : v.members)
                if (!Utf8(k) || !Strings(c, x, path)) return c.Fail(path, "is not valid UTF-8");
            return true;
        default: return true;
    }
}

void Write(const Value& v, std::string* out) {
    switch (v.type) {
        case Type::Null: *out += "null"; return;
        case Type::Bool: *out += v.boolean ? "true" : "false"; return;
        case Type::Number: {
            char b[40];
            if (v.IsInteger()) snprintf(b, sizeof b, "%.0f", v.number);
            else snprintf(b, sizeof b, "%.17g", v.number);
            *out += b;
            return;
        }
        case Type::String: {
            *out += '"';
            for (unsigned char ch : v.string) {
                switch (ch) {
                    case '"': *out += "\\\""; break;
                    case '\\': *out += "\\\\"; break;
                    case '\b': *out += "\\b"; break;
                    case '\f': *out += "\\f"; break;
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
            return;
        }
        case Type::Array:
            *out += '[';
            for (size_t i = 0; i < v.items.size(); ++i) {
                if (i) *out += ',';
                Write(v.items[i], out);
            }
            *out += ']';
            return;
        case Type::Object: {
            std::vector<const std::pair<std::string, Value>*> m;
            for (const auto& kv : v.members) m.push_back(&kv);
            std::sort(m.begin(), m.end(), [](auto* a, auto* b) { return a->first < b->first; });
            *out += '{';
            for (size_t i = 0; i < m.size(); ++i) {
                if (i) *out += ',';
                Value key;
                key.type = Type::String;
                key.string = m[i]->first;
                Write(key, out);
                *out += ':';
                Write(m[i]->second, out);
            }
            *out += '}';
            return;
        }
    }
}
}  // namespace

bool ValidNoteKey(const std::string& s) {
    if (s.empty() || s.size() > 48 || s[0] == '.' || s[0] == '-') return false;
    for (char c : s)
        if (!Alpha(c) && !Digit(c) && c != '_' && c != '.' && c != '-') return false;
    return true;
}

bool ValidNoteRef(const std::string& s) {
    const size_t dot = s.find('.');
    return dot != std::string::npos && Slug(s.substr(0, dot)) && ValidNoteKey(s.substr(dot + 1));
}

std::string Canonical(const json::Value& v) {
    std::string out;
    Write(v, &out);
    return out;
}

Checked Check(const json::Value& block) {
    Checked r;
    r.present = true;
    Ctx c;
    c.ignored = &r.ignored;
    Value kept = Obj();
    auto drop = [&]() {
        r.dropped = c.err;
        r.ignored.clear();
        return r;
    };
    if (!block.IsObject()) {
        c.Fail("ai", "must be an object");
        return drop();
    }
    const Value* ver = block.Get("version");
    if (!ver || !ver->IsInteger() || ver->number != kVersion) {
        c.Fail("ai.version", "must be 1 (the ai block version this Melange reads)");
        return drop();
    }
    if (!Strings(c, block, "ai")) return drop();
    for (const auto& [k, v] : block.members) {
        const std::string p = "ai." + k;
        if (k == "version") {
            kept.members.emplace_back(k, v);
        } else if (k == "weapons") {
            if (!ObjectAt(c, p, v)) return drop();
            if (v.members.size() > kMaxWeapons) {
                c.Fail(p, "more than " + std::to_string(kMaxWeapons) + " weapons");
                return drop();
            }
            Value ws = Obj();
            for (const auto& [name, w] : v.members) {
                if (!WeaponName(name)) {
                    c.Fail(p + "." + name, "is not a weapon container name (kWeapon...)");
                    return drop();
                }
                Value one;
                if (!Weapon(c, p + "." + name, w, &one)) return drop();
                ws.members.emplace_back(name, std::move(one));
            }
            kept.members.emplace_back(k, std::move(ws));
        } else if (k == "mechanics") {
            if (!v.IsArray() || v.items.size() > kMaxMechanics) {
                c.Fail(p, "must be an array of at most " + std::to_string(kMaxMechanics) + " mechanics");
                return drop();
            }
            Value ms = Arr();
            std::set<std::string> ids;
            for (size_t i = 0; i < v.items.size(); ++i) {
                Value one;
                if (!Mechanic(c, p + "[" + std::to_string(i) + "]", v.items[i], &ids, &one)) return drop();
                ms.items.push_back(std::move(one));
            }
            kept.members.emplace_back(k, std::move(ms));
        } else if (k == "levels") {
            if (!ObjectAt(c, p, v)) return drop();
            if (v.members.size() > kMaxLevels) {
                c.Fail(p, "more than " + std::to_string(kMaxLevels) + " levels");
                return drop();
            }
            Value ls = Obj();
            for (const auto& [slug, l] : v.members) {
                if (!Slug(slug)) {
                    c.Fail(p + "." + slug, "is not a level slug");
                    return drop();
                }
                Value one;
                if (!Level(c, p + "." + slug, l, &one)) return drop();
                ls.members.emplace_back(slug, std::move(one));
            }
            kept.members.emplace_back(k, std::move(ls));
        } else {
            c.Ignore(p);
        }
    }
    std::string text = Canonical(kept);
    if (text.size() > kMaxBytes) {
        c.Fail("ai", "is " + std::to_string(text.size()) + " bytes; at most " + std::to_string(kMaxBytes));
        return drop();
    }
    r.canonical = std::move(text);
    return r;
}
}  // namespace melange::spice::ai
