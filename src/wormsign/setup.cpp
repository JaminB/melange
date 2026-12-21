#include "wormsign/setup.h"

#include <cstdio>

#include "tools/json_mini.h"
#include "tools/json_read.h"
#include "wormsign/hash_engine.h"

namespace melange::wormsign::setup {
namespace {
int HexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

bool ParseHex64(const json::Value* v, uint64_t* out) {
    if (!v || !v->IsString() || v->string.size() != 16) return false;
    uint64_t x = 0;
    for (char c : v->string) {
        const int d = HexDigit(c);
        if (d < 0) return false;
        x = x << 4 | static_cast<uint64_t>(d);
    }
    *out = x;
    return true;
}

// A recording made before the padding byte was masked (setup.h) hashed whatever that byte held. Its scheme is the live
// one when its hash is the live head hash continued over its own raw settings (so the name and wind fields and every
// raw byte are what it shows) and those raw settings equal the live ones outside the padding byte.
bool SamePaddedScheme(const json::Value& r, const json::Value& l) {
    constexpr size_t kTail = 2 * (kSchemeSize - kSchemeSettings), kPad = 2 * (kSchemePad - kSchemeSettings);
    const json::Value *rr = r.Get("schemeRaw"), *lr = l.Get("schemeRaw");
    uint64_t recorded = 0, head = 0;
    if (!ParseHex64(r.Get("scheme"), &recorded) || !ParseHex64(l.Get("schemeHead"), &head)) return false;
    if (!rr || !lr || !rr->IsString() || !lr->IsString() || rr->string.size() != kTail || lr->string.size() != kTail)
        return false;
    uint64_t h = head;
    for (size_t i = 0; i < kTail; i += 2) {
        const int hi = HexDigit(rr->string[i]), lo = HexDigit(rr->string[i + 1]);
        if (hi < 0 || lo < 0) return false;
        if (i != kPad && (rr->string[i] != lr->string[i] || rr->string[i + 1] != lr->string[i + 1])) return false;
        const uint8_t b = static_cast<uint8_t>(hi << 4 | lo);
        h = Fnv(&b, 1, h);
    }
    return h == recorded;
}

std::string Hex(uint64_t v) {
    char b[17];
    snprintf(b, sizeof b, "%016llx", v);
    return b;
}

struct Field {
    const char* key;
    const char* label;
};
constexpr Field kFields[] = {
    {"level", "level"},         {"landFile", "land file"},     {"landTheme", "land theme"},
    {"dataBank", "data bank"},  {"timeOfDay", "time of day"},  {"levelDetails", "level details"},
    {"lastScheme", "scheme choice"}, {"schemeName", "scheme name"}, {"scheme", "scheme settings"},
    {"init", "team setup"}, {"levelSim", "level script"}, {"rulesHash", "match rules"}, {"rulesFnv", "match rules scheme"},
};

std::string Show(const json::Value* v) {
    if (!v) return "(none)";
    switch (v->type) {
        case json::Type::String: return "\"" + v->string + "\"";
        case json::Type::Number: {
            char b[32];
            snprintf(b, sizeof b, "%.0f", v->number);
            return b;
        }
        case json::Type::Bool: return v->boolean ? "true" : "false";
        case json::Type::Null: return "null";
        default: return "(value)";
    }
}

bool Same(const json::Value* a, const json::Value* b) {
    if (!a || !b || a->type != b->type) return false;
    switch (a->type) {
        case json::Type::String: return a->string == b->string;
        case json::Type::Number: return a->number == b->number;
        case json::Type::Bool: return a->boolean == b->boolean;
        case json::Type::Null: return true;
        default: return false;
    }
}
}  // namespace

uint64_t SchemeTailHash(const uint8_t* scheme, uint64_t h, std::string* raw) {
    static const char kHex[] = "0123456789abcdef";
    if (raw) raw->clear();
    for (uint32_t i = kSchemeSettings; i < kSchemeSize; ++i) {
        const uint8_t b = i == kSchemePad ? 0 : scheme[i];
        h = Fnv(&b, 1, h);
        if (raw) {
            raw->push_back(kHex[b >> 4]);
            raw->push_back(kHex[b & 15]);
        }
    }
    return h;
}

std::string ToJson(const Data& d) {
    jsonmini::Obj o;
    o.Int("v", kVersion)
        .Str("level", d.level)
        .Str("landFile", d.landFile)
        .Str("landTheme", d.landTheme)
        .Str("dataBank", d.dataBank)
        .Str("timeOfDay", d.timeOfDay)
        .Str("levelDetails", d.levelDetails)
        .Str("lastScheme", d.lastScheme)
        .Str("schemeName", d.schemeName)
        .Str("levelSim", d.levelSim);
    if (d.haveScheme) o.Str("scheme", Hex(d.scheme)).Str("schemeHead", Hex(d.schemeHead));
    if (!d.schemeRaw.empty()) o.Str("schemeRaw", d.schemeRaw);
    if (d.haveInit) o.Str("init", Hex(d.init));
    // Always written (empty: no rules), so a replay can tell "recorded without rules" from a recording that predates them.
    o.Str("rulesHash", d.rulesHash);
    if (!d.rules.empty()) o.Str("rules", d.rules);
    o.Str("rulesFnv", d.rulesFnv);
    jsonmini::Arr teams;
    for (const Team& t : d.teams) teams.Raw(jsonmini::Obj().Str("name", t.name).UInt("worms", t.worms).End());
    o.Raw("teams", teams.End());
    if (!d.roster.empty()) o.Raw("roster", d.roster);   // only with a roster: other recordings keep 0.20's bytes
    return o.End();
}

bool Compare(std::string_view recorded, std::string_view live, std::string* why) {
    json::Value r, l;
    json::Error e;
    if (!json::Parse(recorded, &r, &e) || !r.IsObject()) {
        *why = "the recorded setup is unreadable";
        return false;
    }
    if (!json::Parse(live, &l, &e) || !l.IsObject()) {
        *why = "the live setup is unreadable";
        return false;
    }
    const json::Value* v = r.Get("v");
    if (v && v->IsNumber() && v->number > kVersion) {
        *why = "the recording's setup fingerprint is newer than this build: not compared";
        return true;
    }
    for (const Field& f : kFields) {
        const json::Value* a = r.Get(f.key);
        if (!a) continue;
        const json::Value* b = l.Get(f.key);
        if (!Same(a, b) && !(b && std::string_view(f.key) == "scheme" && SamePaddedScheme(r, l))) {
            if (std::string_view(f.key) == "levelSim") *why = "level script differs";
            else *why = std::string(f.label) + ": recorded " + Show(a) + ", now " + Show(b);
            return false;
        }
    }
    if (const json::Value* rr = r.Get("roster"); rr && rr->IsObject()) {
        const json::Value* lr = l.Get("roster");
        for (const char* k : {"stock", "only", "fnv"}) {
            const json::Value* a = rr->Get(k);
            const json::Value* b = lr && lr->IsObject() ? lr->Get(k) : nullptr;
            if (a && !Same(a, b)) {
                *why = std::string("AI roster ") + k + ": recorded " + Show(a) + ", now " + Show(b);
                return false;
            }
        }
    }
    const json::Value* rt = r.Get("teams");
    if (rt && rt->IsArray()) {
        const json::Value* lt = l.Get("teams");
        const size_t ln = lt && lt->IsArray() ? lt->items.size() : 0;
        if (ln != rt->items.size()) {
            *why = "teams: recorded " + std::to_string(rt->items.size()) + ", now " + std::to_string(ln);
            return false;
        }
        for (size_t i = 0; i < ln; ++i) {
            for (const char* k : {"name", "worms"}) {
                const json::Value* a = rt->items[i].Get(k);
                if (!a) continue;
                const json::Value* b = lt->items[i].Get(k);
                if (!Same(a, b)) {
                    *why = "team " + std::to_string(i + 1) + " " + k + ": recorded " + Show(a) + ", now " + Show(b);
                    return false;
                }
            }
        }
    }
    why->clear();
    return true;
}
}  // namespace melange::wormsign::setup
