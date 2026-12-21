#include "rules/lobby_wire.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "rules/teams_plan.h"
#include "tools/json_read.h"

namespace melange::rules::wire {
namespace {
constexpr const char* kPublishing = "the latest rules edit is being published";
std::vector<std::string_view> SplitSemi(std::string_view v) {
    std::vector<std::string_view> out;
    size_t i = 0;
    while (true) {
        const size_t j = v.find(';', i);
        if (j == std::string_view::npos) {
            out.push_back(v.substr(i));
            return out;
        }
        out.push_back(v.substr(i, j - i));
        i = j + 1;
    }
}

bool ParseU64(std::string_view s, uint64_t* out) {
    if (s.empty() || s.size() > 20) return false;
    uint64_t v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        const uint64_t d = static_cast<uint64_t>(c - '0');
        if (v > (UINT64_MAX - d) / 10) return false;
        v = v * 10 + d;
    }
    *out = v;
    return true;
}

bool IsHex16(std::string_view s) {
    if (s.size() != 16) return false;
    for (char c : s)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}

bool IsCode(std::string_view s) {
    if (s.empty() || s.size() > 32) return false;
    for (char c : s)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return false;
    return true;
}

Lit FromJson(const json::Value& v) {
    if (v.IsBool()) return {Lit::Bool, v.boolean ? 1 : 0, {}};
    if (v.IsString()) return {Lit::Str, 0, v.string};
    return {Lit::Int, static_cast<int64_t>(v.number), {}};
}
}  // namespace

std::string BuildHeader(const Header& h) {
    return "1;" + std::to_string(h.owner) + ";" + h.hash16 + ";" + std::to_string(h.bytes) + ";" + std::to_string(h.chunks);
}

bool ParseHeader(std::string_view v, Header* out) {
    const auto p = SplitSemi(v);
    if (p.size() != 5 || p[0] != "1") return false;
    Header h;
    uint64_t bytes = 0, chunks = 0;
    if (!ParseU64(p[1], &h.owner) || !h.owner || !IsHex16(p[2]) || !ParseU64(p[3], &bytes) || !ParseU64(p[4], &chunks)) return false;
    if (!bytes || bytes > kMaxDocBytes || !chunks || chunks > kMaxChunks || chunks != (bytes + kChunkBytes - 1) / kChunkBytes) return false;
    h.hash16.assign(p[2]);
    h.bytes = static_cast<size_t>(bytes);
    h.chunks = static_cast<size_t>(chunks);
    if (out) *out = h;
    return true;
}

std::vector<std::string> Split(std::string_view canonical) {
    std::vector<std::string> out;
    for (size_t i = 0; i < canonical.size(); i += kChunkBytes) out.emplace_back(canonical.substr(i, kChunkBytes));
    if (out.empty()) out.emplace_back();
    return out;
}

bool Join(const Header& h, const std::vector<std::string>& chunks, std::string* canonical, std::string* why) {
    auto fail = [&](std::string w) {
        if (why) *why = std::move(w);
        return false;
    };
    if (chunks.size() != h.chunks) return fail("expected " + std::to_string(h.chunks) + " chunks, read " + std::to_string(chunks.size()));
    std::string s;
    for (const auto& c : chunks) s += c;
    if (s.size() != h.bytes) return fail("expected " + std::to_string(h.bytes) + " bytes, read " + std::to_string(s.size()));
    const std::string sha = Sha256Hex(s);
    if (Hash16(sha) != h.hash16) return fail("the document hashes to " + Hash16(sha) + ", not " + h.hash16);
    if (canonical) *canonical = std::move(s);
    return true;
}

std::string BuildAck(const Ack& a) {
    switch (a.kind) {
    case AckKind::Ok: return "1;" + a.hash16 + ";ok";
    case AckKind::Error: return "1;" + a.hash16 + ";err:" + (IsCode(a.code) ? a.code : std::string("invalid"));
    case AckKind::Off: return "1;;off";
    default: return "";
    }
}

std::string SlotsGate(std::string_view canonical, bool w32Ready) {
    if (w32Ready) return "";
    json::Value v;
    json::Error e;
    if (!json::Parse(std::string(canonical), &v, &e)) return "";
    const json::Value* t = v.Get("teams");
    const json::Value* s = t && t->IsObject() ? t->Get("slots") : nullptr;
    return s && s->IsInteger() && s->number == 32 ? kW32Unavailable : "";
}

std::string PlayerKey(uint64_t steamId) {
    char buf[16];
    snprintf(buf, sizeof buf, "ST:%x", static_cast<unsigned>(steamId & 0xffffffffu));
    return buf;
}

std::string RosterGate(std::string_view canonical, const Registry& reg, const RosterCaps& caps, std::string* why) {
    auto fail = [&](const char* code, const std::string& text) {
        if (why) *why = text;
        return std::string(code);
    };
    if (canonical.find("\"teams\"") == std::string_view::npos) return "";
    json::Value v;
    json::Error e;
    if (!json::Parse(std::string(canonical), &v, &e) || !v.IsObject()) return "";
    const json::Value* tv = v.Get("teams");
    TeamsSpec t;
    std::vector<Problem> problems;
    if (!tv || !ParseTeams(*tv, &t, &problems) || !t.HasRoster()) return "";   // a bad member is the validation's to report
    if (t.NeedsBrain()) {
        if (!caps.aiReady) return fail(kAiUnavailable, "this machine can't run AI teams (no AI-team layer)");
        std::vector<std::string> brains;
        for (const AiEntry& a : t.ai) brains.push_back(a.Brain());
        if (t.takeover.on) brains.push_back(kDefaultBrain);
        const json::Value* deps = v.Get("deps");
        for (const std::string& b : brains) {
            const AiCatalog* c = reg.FindAi(b);
            if (!c) return fail(kAiUnavailable, "this machine can't run AI teams (" + b + " is not enabled here)");
            const json::Value* dv = deps && deps->IsObject() ? deps->Get(b) : nullptr;
            if (dv && (!dv->IsString() || dv->string != c->version))
                return fail(kAiUnavailable, "this machine can't run AI teams (" + b + " " + (dv->IsString() ? dv->string : std::string("?")) +
                                                " in the rules, " + c->version + " here)");
        }
    }
    if (t.max == 8 && !caps.teams8Ready) return fail(kTeams8Unavailable, "this machine can't hold more than 4 teams");
    if (!caps.online) return "";
    for (size_t i = 0; i < t.ai.size(); ++i) {
        const AiEntry& a = t.ai[i];
        if (a.owner.empty()) return fail(kAiOwner, "AI team " + std::to_string(i + 1) + " (" + a.name + ") has no owner");
        if (std::find(caps.members.begin(), caps.members.end(), a.owner) == caps.members.end())
            return fail(kAiOwner, "AI team " + std::to_string(i + 1) + " (" + a.name + "): its owner " + a.owner + " is not in the lobby");
        if (a.seat && !caps.me.empty() && a.owner == caps.me && !caps.phone)
            return fail(kSeatRefused, "this player's own team is given to a phone, and they don't play from one");
    }
    const size_t humans = caps.members.size(), added = ExtraAiTeams(t.ai), teams = humans + added;
    if (teams > static_cast<size_t>(t.max))
        return fail("too_many_teams", std::to_string(humans) + " players and " + std::to_string(added) + " AI teams are more than " +
                                          std::to_string(t.max) + " teams");
    if (teams > 4) {
        size_t sides = t.sides.size(), own = 0;
        std::vector<int> extra;
        for (const AiEntry& a : t.ai) {
            if (a.seat) continue;
            if (!a.side) ++own;
            else if (a.side > static_cast<int>(t.sides.size()) && std::find(extra.begin(), extra.end(), a.side) == extra.end()) extra.push_back(a.side);
        }
        for (const std::string& m : caps.members) {
            bool listed = false;
            for (const auto& s : t.sides) listed = listed || std::find(s.begin(), s.end(), m) != s.end();
            if (!listed) ++own;
        }
        sides += extra.size() + own;
        if (sides > static_cast<size_t>(kMaxSides))
            return fail("too_many_sides", std::to_string(sides) + " sides with " + std::to_string(teams) + " teams; at most 4");
    }
    return "";
}

namespace {
constexpr const char* kPhonePersona = "companion";
constexpr int kPhoneTurnMs = 120000, kPhoneLevel = 1, kPhoneWorms = 4;   // the worms of a seat are its team's own

json::Value Text(std::string_view s) {
    json::Value v;
    v.type = json::Type::String;
    v.string.assign(s);
    return v;
}
json::Value Number(double n) {
    json::Value v;
    v.type = json::Type::Number;
    v.number = n;
    return v;
}
// The member `key` of the object `o`, made (of `type`) when absent or of another type.
json::Value& Slot(json::Value& o, std::string_view key, json::Type type) {
    for (auto& [k, v] : o.members)
        if (k == key) {
            if (v.type != type) v = json::Value{}, v.type = type;
            return v;
        }
    o.members.emplace_back(std::string(key), json::Value{});
    o.members.back().second.type = type;
    return o.members.back().second;
}
void Drop(json::Value& o, std::string_view key) {
    std::erase_if(o.members, [&](const auto& m) { return m.first == key; });
}
int TurnTimeOf(const std::string& canonical) {
    json::Value v;
    json::Error e;
    if (!json::Parse(canonical, &v, &e)) return -1;
    const json::Value* s = v.Get("scheme");
    const json::Value* t = s ? s->Get("TurnTime") : nullptr;
    return t && t->IsNumber() ? static_cast<int>(t->number) : -1;
}
}  // namespace

bool ComposePhone(std::string_view base, std::string_view baseMode, const std::vector<std::string>& phones, const Registry& reg,
                  Resolved* out, std::string* why) {
    auto fail = [&](const std::string& text) {
        if (why) *why = text;
        return false;
    };
    const AiCatalog* mentat = reg.FindAi(kDefaultBrain);
    if (!mentat || !mentat->FindPersona(kPhonePersona)) return fail("this machine's Mentat does not play from a phone");

    json::Value plain;
    plain.type = json::Type::Object;
    plain.members.emplace_back("format", Text(kFormat));
    plain.members.emplace_back("mode", Text(baseMode));
    json::Value doc;
    json::Error e;
    Resolved r;
    if (base.empty() || !json::Parse(std::string(base), &doc, &e) || !doc.IsObject() || !Validate(doc, reg, &r).empty()) doc = plain;
    // a resolved document lists what it depends on: Mentat, for the entries added here
    if (const json::Value* m = doc.Get("resolved"); m && reg.FindMod(mentat->mod))
        Slot(Slot(doc, "deps", json::Type::Object), mentat->mod, json::Type::String).string = reg.FindMod(mentat->mod)->version;

    json::Value& teams = Slot(doc, "teams", json::Type::Object);
    json::Value& ai = Slot(teams, "ai", json::Type::Array);
    int n = 0;
    for (const std::string& key : phones) {
        ++n;
        const bool has = std::any_of(ai.items.begin(), ai.items.end(), [&](const json::Value& a) {
            const json::Value* p = a.Get("persona");
            const json::Value* o = a.Get("owner");
            return p && p->IsString() && p->string == kPhonePersona && o && o->IsString() && o->string == key;
        });
        if (has) continue;   // the owner set one up by hand
        uint32_t seed = 2166136261u;
        for (const char c : key) seed = (seed ^ static_cast<uint8_t>(c)) * 16777619u;
        json::Value a;
        a.type = json::Type::Object;
        a.members.emplace_back("level", Number(kPhoneLevel));
        a.members.emplace_back("name", Text("Phone " + std::to_string(n)));
        a.members.emplace_back("owner", Text(key));
        a.members.emplace_back("persona", Text(kPhonePersona));
        json::Value seat;
        seat.type = json::Type::Bool;
        seat.boolean = true;
        a.members.emplace_back("seat", seat);
        a.members.emplace_back("seed", Number(static_cast<double>(seed & kMaxAiSeed)));
        a.members.emplace_back("worms", Number(kPhoneWorms));
        ai.items.push_back(std::move(a));
    }
    if (ai.items.empty()) Drop(teams, "ai");
    const auto problems = Validate(doc, reg, &r);
    if (!problems.empty()) return fail(problems.front().path + ": " + problems.front().message);

    if (const int turn = TurnTimeOf(r.canonical); turn >= 0 && turn < kPhoneTurnMs) {
        json::Value longer = doc;
        json::Value& t = Slot(Slot(longer, "scheme", json::Type::Object), "TurnTime", json::Type::Number);
        t.number = kPhoneTurnMs;
        Resolved with;
        if (Validate(longer, reg, &with).empty()) r = with;   // else the mode pins the turn: the phone gets what there is
    }
    *out = std::move(r);
    return true;
}

Ack ParseAck(std::string_view v) {
    Ack a;
    const auto p = SplitSemi(v);
    if (p.size() != 3 || p[0] != "1") return a;
    if (p[2] == "off" && p[1].empty()) {
        a.kind = AckKind::Off;
        return a;
    }
    if (!IsHex16(p[1])) return a;
    if (p[2] == "ok") {
        a.kind = AckKind::Ok;
        a.hash16.assign(p[1]);
    } else if (p[2].rfind("err:", 0) == 0 && IsCode(p[2].substr(4))) {
        a.kind = AckKind::Error;
        a.hash16.assign(p[1]);
        a.code.assign(p[2].substr(4));
    }
    return a;
}

std::string BuildApplied(const Applied& a) {
    std::string s = "1;" + a.hash16 + ";" + a.fnv16;
    if (a.hasTeams) s += ";" + a.teams16;
    return s;
}

bool ParseApplied(std::string_view v, Applied* out) {
    const auto p = SplitSemi(v);
    if ((p.size() != 3 && p.size() != 4) || p[0] != "1") return false;
    if (p[1] != "-" && !IsHex16(p[1])) return false;
    if (!p[2].empty() && !IsHex16(p[2])) return false;
    if (p.size() == 4 && (p[1] == "-" || !IsHex16(p[3]))) return false;
    if (out) {
        out->hash16.assign(p[1]);
        out->fnv16.assign(p[2]);
        out->hasTeams = p.size() == 4;
        out->teams16.assign(p.size() == 4 ? p[3] : std::string_view());
    }
    return true;
}

bool ValidStatus(std::string_view s) { return s.empty() || s == "drafting" || s == "proposed"; }

std::string BuildStatus(uint64_t owner, std::string_view status) {
    if (status.empty() || !ValidStatus(status) || !owner) return "";
    return "1;" + std::to_string(owner) + ";" + std::string(status);
}

std::string StatusFor(std::string_view v, uint64_t currentOwner) {
    const auto p = SplitSemi(v);
    uint64_t by = 0;
    if (p.size() != 3 || p[0] != "1" || !ParseU64(p[1], &by) || !currentOwner || by != currentOwner) return "";
    if (p[2].empty() || !ValidStatus(p[2])) return "";
    return std::string(p[2]);
}

bool VersionAtLeast(std::string_view version, int major, int minor, int patch) {
    int part[3] = {0, 0, 0};
    size_t i = 0;
    for (int k = 0; k < 3; ++k) {
        if (i >= version.size() || version[i] < '0' || version[i] > '9') {
            if (k == 0) return false;
            break;
        }
        int v = 0;
        while (i < version.size() && version[i] >= '0' && version[i] <= '9' && v < 100000) v = v * 10 + (version[i++] - '0');
        part[k] = v;
        if (i < version.size() && version[i] == '.') ++i;
        else break;
    }
    if (part[0] != major) return part[0] > major;
    if (part[1] != minor) return part[1] > minor;
    return part[2] >= patch;
}

HoldVerdict EvaluateHold(const std::string& hash16, bool pending, const std::vector<Member>& members) {
    HoldVerdict v;
    v.total = members.size();
    if (hash16.empty() && !pending) return v;
    if (pending) v.lines.push_back(kPublishing);
    for (const Member& m : members) {
        const std::string who = m.self ? std::string("this machine") : m.name;
        std::string reason;
        const Ack a = ParseAck(m.ack);
        if (!m.hasMlg) reason = "has no Melange: the rules can't apply. Clear the rules, or ask them to install Melange 0.18";
        else if (!VersionAtLeast(m.version, kMinMajor, kMinMinor, kMinPatch))
            reason = "runs Melange " + m.version + ", which can't apply rules: it needs Melange 0.18 or later";
        else if (a.kind == AckKind::Off) reason = "has the rules turned off ([Rules] Enabled=0 in Melange.ini)";
        else if (hash16.empty()) continue;   // pending only: nothing to ack yet
        else if (a.kind == AckKind::Error && a.hash16 == hash16) reason = "can't use these rules (" + a.code + ")";
        else if (a.kind != AckKind::Ok || a.hash16 != hash16) reason = "has not confirmed these rules yet";
        if (reason.empty()) {
            ++v.agreed;
            continue;
        }
        v.lines.push_back(who + " " + reason);
    }
    v.hold = !v.lines.empty();
    for (const auto& l : v.lines) v.why += (v.why.empty() ? "" : "; ") + l;
    return v;
}

void HoldForLevel(HoldVerdict* v, std::string_view canonical, int players, int levelType) {
    if (canonical.find("\"ai\":[") == std::string_view::npos) return;
    json::Value d;
    json::Error e;
    if (!json::Parse(std::string(canonical), &d, &e) || !d.IsObject()) return;
    const json::Value* tv = d.Get("teams");
    TeamsSpec t;
    std::vector<Problem> problems;
    if (!tv || !ParseTeams(*tv, &t, &problems)) return;
    const char* no = teams::LevelRefusal(levelType, players + static_cast<int>(ExtraAiTeams(t.ai)));
    if (!no) return;
    v->hold = true;
    v->lines.push_back(no);
    v->why += (v->why.empty() ? "" : "; ") + std::string(no);
}

HoldVerdict HoldNow(const std::string& wantHash, const std::string& pubHash, const HoldVerdict& polled) {
    if (wantHash == pubHash) return polled;
    HoldVerdict v = polled;
    if (std::find(v.lines.begin(), v.lines.end(), kPublishing) == v.lines.end()) v.lines.insert(v.lines.begin(), kPublishing);
    v.hold = true;
    v.why.clear();
    for (const auto& l : v.lines) v.why += (v.why.empty() ? "" : "; ") + l;
    return v;
}

std::string CompareApplied(const Applied& ours, const Applied& theirs) {
    if (theirs.hash16 != ours.hash16)
        return theirs.hash16 == "-" ? "applied no rules (ours " + ours.hash16 + ")"
                                    : "applied rules " + theirs.hash16 + " (ours " + ours.hash16 + ")";
    if (theirs.fnv16 != ours.fnv16) return "scheme fnv " + theirs.fnv16 + " (ours " + ours.fnv16 + ")";
    if (theirs.hasTeams != ours.hasTeams)
        return theirs.hasTeams ? "applied teams " + theirs.teams16 + " (ours none)" : "applied no teams (ours " + ours.teams16 + ")";
    if (theirs.teams16 != ours.teams16) return "teams fnv " + theirs.teams16 + " (ours " + ours.teams16 + ")";
    return "";
}

int CountChanges(std::string_view canonical, const Registry& reg) {
    json::Value doc;
    json::Error e;
    if (!json::Parse(canonical, &doc, &e) || !doc.IsObject()) return -1;
    const json::Value* mv = doc.Get("mode");
    const Mode* mode = mv && mv->IsString() ? reg.FindMode(mv->string) : nullptr;
    const Style* style = mode ? reg.FindStyle(mode->scheme) : nullptr;
    if (!style) return -1;
    std::map<std::string, Lit> base = style->fields;
    for (const auto& [k, v] : mode->lock) base[k] = v;
    int n = 0;
    if (const json::Value* s = doc.Get("scheme"); s && s->IsObject())
        for (const auto& [k, v] : s->members) {
            auto it = base.find(k);
            if (it == base.end() || !(it->second == FromJson(v))) ++n;
        }
    if (const json::Value* w = doc.Get("weapons"); w && w->IsObject())
        for (const auto& [k, v] : w->members) {
            auto it = style->weapons.find(k);
            if (!v.IsArray() || v.items.size() != 3) continue;
            for (size_t i = 0; i < 3; ++i)
                if (it == style->weapons.end() || it->second[i] != static_cast<int64_t>(v.items[i].number)) ++n;
        }
    if (const json::Value* m = doc.Get("mods"); m && m->IsObject())
        for (const auto& [id, settings] : m->members) {
            if (!settings.IsObject()) continue;
            const auto decls = reg.MatchSettings(id);
            for (const auto& [k, v] : settings.members) {
                const SettingDecl* d = nullptr;
                for (const SettingDecl* x : decls)
                    if (x->key == k) d = x;
                if (!d || !(d->def == FromJson(v))) ++n;
            }
        }
    return n;
}

}  // namespace melange::rules::wire
