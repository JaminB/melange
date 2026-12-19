// wum.rules (Melange 0.18): the rules of a match for client mods. The registry of modes and match settings, the host's
// draft (with a revision, so two writers never overwrite each other), validate / resolve / diff / explain, the lobby's
// agreement, the frozen document of the match, presets, the generated schema, and the event melange.rules. The rules
// themselves are src/rules (docs/rules.md); this file only binds them.
//
// Permissions (spice.json): reading is free. Writing the draft, the local "use these rules" switch, the lobby status and
// the presets folder needs permissions.rules = "edit"; a call without it raises. Only the lobby owner writes the draft
// or the status while in a lobby ("not-host"); offline, anyone with the permission does.
//
// Failures are values, not errors: `false, code[, detail]` (or `nil, code[, detail]`), with the codes
//   conflict | not-host | invalid | not-ready | io | not-in-lobby | not-found | exists | full | bad-name | undeclared
#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include "lua/sandbox_core.h"
#include "rules/apply.h"
#include "rules/draft.h"
#include "rules/fields.h"
#include "rules/lobby.h"
#include "rules/presets.h"
#include "rules/registry.h"
#include "rules/report.h"
#include "rules/roster_caps.h"
#include "levels/engine.h"
#include "rules/teams_plan.h"

namespace melange::sandbox {
namespace {
namespace R = melange::rules;

// ---------------------------------------------------------------- small pushers
void SetS(lua_State* L, const char* k, const std::string& v) {
    lua_pushlstring(L, v.data(), v.size());
    lua_setfield(L, -2, k);
}
void SetI(lua_State* L, const char* k, int64_t v) {
    lua_pushinteger(L, static_cast<lua_Integer>(v));
    lua_setfield(L, -2, k);
}
void SetB(lua_State* L, const char* k, bool v) {
    lua_pushboolean(L, v ? 1 : 0);
    lua_setfield(L, -2, k);
}
void PushLit(lua_State* L, const R::Lit& l) {
    if (l.kind == R::Lit::Bool) lua_pushboolean(L, l.i != 0);
    else if (l.kind == R::Lit::Str) lua_pushstring(L, l.s.c_str());
    else lua_pushinteger(L, static_cast<lua_Integer>(l.i));
}
void PushStrings(lua_State* L, const std::vector<std::string>& v) {
    lua_createtable(L, static_cast<int>(v.size()), 0);
    for (size_t i = 0; i < v.size(); ++i) {
        lua_pushlstring(L, v[i].data(), v[i].size());
        lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
    }
}
void PushLitMap(lua_State* L, const std::vector<std::pair<std::string, R::Lit>>& v) {
    lua_createtable(L, 0, static_cast<int>(v.size()));
    for (const auto& kv : v) {
        PushLit(L, kv.second);
        lua_setfield(L, -2, kv.first.c_str());
    }
}

void PushProblems(lua_State* L, const std::vector<R::Problem>& ps) {
    lua_createtable(L, static_cast<int>(ps.size()), 0);
    int i = 0;
    for (const R::Problem& p : ps) {
        lua_createtable(L, 0, 6);
        SetS(L, "path", p.path);
        SetS(L, "code", p.code);
        SetS(L, "message", p.message);
        if (p.hasRange) SetI(L, "min", p.min), SetI(L, "max", p.max);
        if (!p.allowed.empty()) {
            PushStrings(L, p.allowed);
            lua_setfield(L, -2, "allowed");
        }
        lua_rawseti(L, -2, ++i);
    }
}

void PushOneProblem(lua_State* L, const char* code, const std::string& message) {
    PushProblems(L, {{"", code, message, false, 0, 0, {}}});
}

void PushSettingDecl(lua_State* L, const R::SettingDecl& d) {
    lua_createtable(L, 0, 14);
    SetS(L, "key", d.key);
    SetS(L, "type", d.type == R::SettingType::Int ? "int" : d.type == R::SettingType::Bool ? "bool" : "enum");
    PushLit(L, d.def);
    lua_setfield(L, -2, "default");
    if (d.type == R::SettingType::Int) SetI(L, "min", d.min), SetI(L, "max", d.max), SetI(L, "step", d.step);
    if (!d.unit.empty()) SetS(L, "unit", d.unit);
    if (d.type == R::SettingType::Enum) {
        PushStrings(L, d.options);
        lua_setfield(L, -2, "options");
        if (!d.labels.empty()) PushStrings(L, d.labels), lua_setfield(L, -2, "labels");
    }
    SetS(L, "label", d.label);
    if (!d.help.empty()) SetS(L, "help", d.help);
    if (!d.group.empty()) SetS(L, "group", d.group);
    if (!d.when.empty()) PushLitMap(L, d.when), lua_setfield(L, -2, "when");
}

void PushSettings(lua_State* L, const std::vector<const R::SettingDecl*>& v) {
    lua_createtable(L, static_cast<int>(v.size()), 0);
    for (size_t i = 0; i < v.size(); ++i) {
        PushSettingDecl(L, *v[i]);
        lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
    }
}

void PushPlayerSettings(lua_State* L, const std::string& modId) {
    ModRec* m = FindMod(modId);
    lua_createtable(L, 0, 0);
    if (!m) return;
    int i = 0;
    for (const SettingDecl& d : m->settings) {
        lua_createtable(L, 0, 6);
        SetS(L, "key", d.key);
        SetS(L, "type", d.type);
        SetS(L, "default", d.def);
        if (!d.label.empty()) SetS(L, "label", d.label);  // the spice label; absent when the mod gave none
        if (d.hasMin) lua_pushnumber(L, d.min), lua_setfield(L, -2, "min");
        if (d.hasMax) lua_pushnumber(L, d.max), lua_setfield(L, -2, "max");
        if (!d.options.empty()) PushStrings(L, d.options), lua_setfield(L, -2, "options");
        lua_rawseti(L, -2, ++i);
    }
}

// ---------------------------------------------------------------- inputs
ModRec* Caller(lua_State* L) {
    ModRec* m = Current();
    if (!m) luaL_error(L, "wum.rules is only available to a mod");
    return m;
}
void NeedEdit(lua_State* L, const char* fn) {
    if (!Caller(L)->rulesEdit) luaL_error(L, "wum.rules.%s needs permissions.rules \"edit\" in spice.json", fn);
}

std::shared_ptr<const R::Registry> Reg() { return R::Current(); }

// A document argument: a JSON text, or a table. False (with `err`) when it is neither or has no JSON form.
bool DocText(lua_State* L, int idx, std::string* text, std::string* err) {
    idx = lua_absindex(L, idx);
    if (lua_type(L, idx) == LUA_TSTRING) {
        size_t n;
        const char* s = lua_tolstring(L, idx, &n);
        text->assign(s, n);
        return true;
    }
    if (lua_type(L, idx) != LUA_TTABLE) {
        *err = "a rules document is a table or a JSON text";
        return false;
    }
    json::Value v;
    if (!ToJson(L, idx, &v, err)) return false;
    // A number with a fraction has no canonical form: hand the validator the plain text, which names it (code "type").
    if (!R::Canonical(v, text)) *text = WriteJson(v);
    return true;
}

void PushDoc(lua_State* L, const std::string& jsonText) {
    json::Value v;
    json::Error e;
    if (json::Parse(jsonText, &v, &e, 1 << 20)) PushJson(L, v);
    else lua_pushnil(L);
}

// Validates arg `idx`; on a problem pushes `nil, "invalid", problems` (returns 3) through `*rc`.
bool Resolve(lua_State* L, int idx, const R::Registry& reg, R::Resolved* out, std::string* authoringName, int* rc) {
    std::string text, err;
    std::vector<R::Problem> problems;
    if (!DocText(L, idx, &text, &err)) {
        lua_pushnil(L);
        lua_pushstring(L, "invalid");
        PushOneProblem(L, "format", err);
        *rc = 3;
        return false;
    }
    problems = R::ValidateText(text, reg, out);
    if (problems.empty()) {
        if (authoringName) {
            json::Value v;
            json::Error e;
            authoringName->clear();
            if (json::Parse(text, &v, &e, R::kMaxDocBytes))
                if (const json::Value* n = v.Get("name"); n && n->IsString()) *authoringName = n->string;
        }
        return true;
    }
    lua_pushnil(L);
    lua_pushstring(L, "invalid");
    PushProblems(L, problems);
    *rc = 3;
    return false;
}

int NotReady(lua_State* L) {
    lua_pushnil(L);
    lua_pushstring(L, "not-ready");
    return 2;
}

// ---------------------------------------------------------------- registry, schema, frontend
int RulesRegistry(lua_State* L) {
    Caller(L);
    const auto reg = Reg();
    if (!reg) return NotReady(L);
    lua_createtable(L, 0, 3);
    lua_createtable(L, static_cast<int>(reg->modes.size()), 0);
    int i = 0;
    for (const R::Mode& m : reg->modes) {
        lua_createtable(L, 0, 16);
        SetS(L, "id", m.id);
        SetS(L, "title", m.title);
        SetS(L, "blurb", m.blurb);
        SetS(L, "scheme", m.scheme);
        SetS(L, "mod", m.mod);
        SetS(L, "kind", m.kind == R::Mode::Vanilla ? "vanilla" : m.kind == R::Mode::Scheme ? "scheme" : "declared");
        SetB(L, "hasCard", !m.card.empty());
        if (!m.card.empty()) SetS(L, "card", m.card);
        SetB(L, "available", m.available);
        if (!m.why.empty()) SetS(L, "why", m.why);
        lua_createtable(L, static_cast<int>(m.featured.size()), 0);
        for (size_t k = 0; k < m.featured.size(); ++k) {
            lua_createtable(L, 0, 2);
            SetS(L, "field", m.featured[k].field);
            if (!m.featured[k].label.empty()) SetS(L, "label", m.featured[k].label);
            lua_rawseti(L, -2, static_cast<lua_Integer>(k + 1));
        }
        lua_setfield(L, -2, "featured");
        PushLitMap(L, m.lock);
        lua_setfield(L, -2, "lock");
        PushStrings(L, m.requiresMods);
        lua_setfield(L, -2, "requires");
        std::vector<const R::SettingDecl*> sp;
        for (const R::SettingDecl& d : m.settings) sp.push_back(&d);
        PushSettings(L, sp);
        lua_setfield(L, -2, "settings");
        lua_createtable(L, static_cast<int>(m.presets.size()), 0);
        for (size_t k = 0; k < m.presets.size(); ++k) {
            lua_createtable(L, 0, 3);
            SetS(L, "id", m.presets[k].id);
            SetS(L, "label", m.presets[k].label);
            PushLitMap(L, m.presets[k].values);
            lua_setfield(L, -2, "values");
            lua_rawseti(L, -2, static_cast<lua_Integer>(k + 1));
        }
        lua_setfield(L, -2, "presets");
        lua_rawseti(L, -2, ++i);
    }
    lua_setfield(L, -2, "modes");

    size_t nf = 0;
    const R::Field* fields = R::Fields(&nf);
    lua_createtable(L, static_cast<int>(nf), 0);
    for (size_t k = 0; k < nf; ++k) {
        const R::Field& f = fields[k];
        lua_createtable(L, 0, 12);
        SetS(L, "name", f.name);
        SetS(L, "type", f.type == R::FieldType::Int ? "int" : f.type == R::FieldType::Bool ? "bool" : f.type == R::FieldType::Enum ? "enum" : "strenum");
        SetI(L, "min", f.min), SetI(L, "max", f.max), SetI(L, "step", f.step);
        SetS(L, "unit", f.unit ? f.unit : "");
        SetS(L, "group", f.group ? f.group : "");
        SetS(L, "label", f.label ? f.label : "");
        SetS(L, "help", f.help ? f.help : "");
        SetB(L, "earlyRead", f.earlyRead);
        SetB(L, "editable", f.editable);
        if (f.nOptions > 0) {
            lua_createtable(L, f.nOptions, 0);
            for (int o = 0; o < f.nOptions; ++o) {
                lua_createtable(L, 0, 3);
                SetI(L, "value", f.options[o].value);
                if (f.options[o].key) SetS(L, "key", f.options[o].key);
                SetS(L, "label", f.options[o].label ? f.options[o].label : "");
                lua_rawseti(L, -2, o + 1);
            }
            lua_setfield(L, -2, "options");
        }
        lua_rawseti(L, -2, static_cast<lua_Integer>(k + 1));
    }
    lua_setfield(L, -2, "fields");

    lua_createtable(L, static_cast<int>(reg->mods.size()), 0);
    i = 0;
    for (const R::ModEntry& me : reg->mods) {
        lua_createtable(L, 0, 6);
        SetS(L, "id", me.id);
        SetS(L, "name", me.name);
        SetS(L, "version", me.version);
        SetB(L, "enabled", me.enabled);
        PushSettings(L, reg->MatchSettings(me.id));
        lua_setfield(L, -2, "match");
        PushPlayerSettings(L, me.id);
        lua_setfield(L, -2, "player");
        if (!me.ai.empty()) {   // Melange 0.21: the spice.json "ai" block, a fresh copy per call (read-only to the mod)
            PushDoc(L, me.ai);
            lua_setfield(L, -2, "ai");
        }
        lua_rawseti(L, -2, ++i);
    }
    lua_setfield(L, -2, "mods");

    // ai (Melange 0.21): the enabled brain mods' catalogues (spice.json "aiCatalog").
    lua_createtable(L, static_cast<int>(reg->ai.size()), 0);
    i = 0;
    for (const R::AiCatalog& c : reg->ai) {
        lua_createtable(L, 0, 4);
        SetS(L, "mod", c.mod);
        SetS(L, "version", c.version);
        lua_createtable(L, static_cast<int>(c.decl.levels.size()), 0);
        for (size_t k = 0; k < c.decl.levels.size(); ++k) {
            lua_createtable(L, 0, 3);
            SetI(L, "level", c.decl.levels[k].level);
            SetS(L, "label", c.decl.levels[k].label);
            SetB(L, "god", c.decl.levels[k].level == R::kAiMaxLevel);
            lua_rawseti(L, -2, static_cast<lua_Integer>(k + 1));
        }
        lua_setfield(L, -2, "levels");
        lua_createtable(L, static_cast<int>(c.decl.personas.size()), 0);
        for (size_t k = 0; k < c.decl.personas.size(); ++k) {
            const R::AiPersonaDecl& pd = c.decl.personas[k];
            lua_createtable(L, 0, 7);
            SetS(L, "id", pd.id);
            SetS(L, "label", pd.label);
            if (!pd.speech.empty()) SetS(L, "speech", pd.speech);
            PushStrings(L, pd.teamNames);
            lua_setfield(L, -2, "teamNames");
            PushStrings(L, pd.wormNames);
            lua_setfield(L, -2, "wormNames");
            lua_createtable(L, 0, static_cast<int>(pd.cosmetics.size()));
            for (const auto& kv : pd.cosmetics) SetS(L, kv.first.c_str(), kv.second);
            lua_setfield(L, -2, "cosmetics");
            SetB(L, "hidden", pd.hidden);
            lua_rawseti(L, -2, static_cast<lua_Integer>(k + 1));
        }
        lua_setfield(L, -2, "personas");
        lua_rawseti(L, -2, ++i);
    }
    lua_setfield(L, -2, "ai");

    lua_createtable(L, 0, 9);   // teams: the limits of the worms-per-team member and the roster's
    SetI(L, "maxPerTeam", melange::teams::kMaxPerTeam);
    SetI(L, "maxTotal", melange::teams::kMaxTotal);
    SetI(L, "maxTeams", R::roster::MaxTeams());   // 0.21: 8 with the 8-team layer, else 4
    SetB(L, "aiReady", R::roster::AiLayerReady());   // 0.21: the AI-team layer is installed here
    SetI(L, "maxSlots", melange::teams::kMaxSlots);   // 0.20: the cap with teams.slots 32 (maxTotal stays the default cap)
    {
        lua_createtable(L, 2, 0);   // slots: the values of the key
        lua_pushinteger(L, 16);
        lua_rawseti(L, -2, 1);
        lua_pushinteger(L, melange::teams::kMaxSlots);
        lua_rawseti(L, -2, 2);
        lua_setfield(L, -2, "slots");
    }
    {
        const std::vector<std::string> sp = {"safe", "engine"};
        PushStrings(L, sp);
        lua_setfield(L, -2, "spawns");
    }
    lua_setfield(L, -2, "teams");
    return 1;
}

// teamPlan(docOrTeams, nTeams[, lobbyCounts]) -> {counts, requested, clamped, total, cap, humans, ai} | nil, "invalid", problems.
// docOrTeams is a rules document (table or JSON text; its "teams" member, if any) or a teams table itself. nTeams is the
// human teams (1..8); the document's teams.ai entries start after them with their own worms (Melange 0.21), at most 8
// teams in all and at most teams.max (4 unless max 8). The same teams::Plan the match apply uses, so a preview shows what
// will play (including the cap: 16, or 32 with the document's teams.slots). `refused` (only then set): why the level picked on
// this machine can't be played with that many teams (Fort, Statue Defend, Destruction and Survivor take 4).
int RulesTeamPlan(lua_State* L) {
    Caller(L);
    const lua_Integer n = luaL_checkinteger(L, 2);
    if (n < 1 || n > melange::teams::kMaxTeams) luaL_error(L, "nTeams must be 1 to %d", melange::teams::kMaxTeams);
    int lobby[melange::teams::kMaxTeams] = {};
    if (lua_istable(L, 3))
        for (int i = 0; i < melange::teams::kMaxTeams; ++i) {
            lua_rawgeti(L, 3, i + 1);
            if (lua_isinteger(L, -1)) lobby[i] = static_cast<int>(lua_tointeger(L, -1));
            lua_pop(L, 1);
        }
    std::string text, err;
    if (!DocText(L, 1, &text, &err)) {
        lua_pushnil(L);
        lua_pushstring(L, "invalid");
        PushOneProblem(L, "teams", err);
        return 3;
    }
    json::Value v;
    json::Error e;
    if (!json::Parse(text, &v, &e, R::kMaxDocBytes) || !v.IsObject()) {
        lua_pushnil(L);
        lua_pushstring(L, "invalid");
        PushOneProblem(L, "teams", "not a JSON object");
        return 3;
    }
    json::Value none;
    none.type = json::Type::Object;
    const json::Value* tv = v.Get("teams");
    if (!tv) tv = v.Get("mode") || v.Get("format") ? &none : &v;
    R::TeamsSpec t;
    std::vector<R::Problem> problems;
    if (!R::ParseTeams(*tv, &t, &problems)) {
        lua_pushnil(L);
        lua_pushstring(L, "invalid");
        PushProblems(L, problems);
        return 3;
    }
    // a `seat` entry plays one of the humans' teams, so it adds none
    const int humans = static_cast<int>(n), nai = static_cast<int>(R::ExtraAiTeams(t.ai)), total = humans + nai;
    if (total > t.max || total > melange::teams::kMaxTeams) {
        lua_pushnil(L);
        lua_pushstring(L, "invalid");
        std::vector<R::Problem> p = {{"teams.ai", "too_many_teams",
                                      std::to_string(humans) + " human team(s) and " + std::to_string(nai) + " AI team(s) are more than teams.max (" +
                                          std::to_string(t.max) + ")",
                                      false, 0, 0, {}}};
        PushProblems(L, p);
        return 3;
    }
    // Start order: the humans (the document's worms entries 1..4, then the lobby's counts), then the AI teams.
    int worms[melange::teams::kMaxTeams] = {};
    for (int i = 0; i < humans && i < 4; ++i) worms[i] = t.worms[i];
    int at = humans;
    for (const R::AiEntry& a : t.ai)
        if (!a.seat) worms[at++] = a.worms;
    const melange::teams::PlanResult r = melange::teams::Plan(worms, lobby, total, t.slots);
    lua_createtable(L, 0, 7);
    for (const char* key : {"counts", "requested"}) {
        const int* a = key[0] == 'c' ? r.counts : r.requested;
        lua_createtable(L, total, 0);
        for (int i = 0; i < total; ++i) {
            lua_pushinteger(L, a[i]);
            lua_rawseti(L, -2, i + 1);
        }
        lua_setfield(L, -2, key);
    }
    SetB(L, "clamped", r.clamped);
    SetI(L, "total", r.total);
    SetI(L, "cap", t.slots);
    SetI(L, "humans", humans);
    SetI(L, "ai", nai);
    melange::levels::engine::Details d;
    const std::string level = melange::levels::engine::CurrentLevelKey();
    if (!level.empty() && melange::levels::engine::LevelDetails(level.c_str(), &d))
        if (const char* no = melange::teams::LevelRefusal(d.levelType, total)) {
            lua_pushstring(L, no);
            lua_setfield(L, -2, "refused");
        }
    return 1;
}

int RulesSchema(lua_State* L) {
    Caller(L);
    const auto reg = Reg();
    if (!reg) return NotReady(L);
    const std::string s = R::Schema(*reg);
    lua_pushlstring(L, s.data(), s.size());
    return 1;
}

int RulesFrontendScheme(lua_State* L) {
    Caller(L);
    const std::string s = R::FrontendScheme();
    if (s.empty()) lua_pushnil(L);
    else lua_pushlstring(L, s.data(), s.size());
    return 1;
}

// ---------------------------------------------------------------- the draft
int RulesDraft(lua_State* L) {
    Caller(L);
    const R::DraftFile d = R::Draft();
    if (d.doc.empty()) lua_pushnil(L);
    else PushDoc(L, d.doc);
    lua_pushinteger(L, static_cast<lua_Integer>(d.rev));
    return 2;
}

// setDraft(doc[, {baseRev = n}]) -> true, rev, hash16 | false, "conflict", {rev} | false, "not-host" | false, "invalid", problems
int RulesSetDraft(lua_State* L) {
    NeedEdit(L, "setDraft");
    uint64_t baseRev = 0;
    bool haveBase = false;
    if (!lua_isnoneornil(L, 2)) {
        luaL_checktype(L, 2, LUA_TTABLE);
        lua_getfield(L, 2, "baseRev");
        if (!lua_isnil(L, -1)) {
            if (!lua_isinteger(L, -1) || lua_tointeger(L, -1) < 0) return luaL_error(L, "wum.rules.setDraft: baseRev must be a revision number");
            baseRev = static_cast<uint64_t>(lua_tointeger(L, -1));
            haveBase = true;
        }
        lua_pop(L, 1);
    }
    std::string text, err;
    if (!DocText(L, 1, &text, &err)) {
        lua_pushboolean(L, 0);
        lua_pushstring(L, "invalid");
        PushOneProblem(L, "format", err);
        return 3;
    }
    const R::lobby::State ls = R::lobby::Snapshot();
    if (ls.inLobby && !ls.owner) {
        lua_pushboolean(L, 0);
        lua_pushstring(L, "not-host");
        return 2;
    }
    if (!haveBase) baseRev = R::Draft().rev;
    std::vector<R::Problem> problems;
    R::DraftFile now;
    switch (R::SetDraft(text, baseRev, &problems, &now)) {
        case R::SetDraftResult::Ok: {
            std::string hash;
            if (const auto reg = Reg()) {
                R::Resolved r;
                if (R::ValidateText(text, *reg, &r).empty()) hash = r.hash16;
            }
            lua_pushboolean(L, 1);
            lua_pushinteger(L, static_cast<lua_Integer>(now.rev));
            lua_pushstring(L, hash.c_str());
            return 3;
        }
        case R::SetDraftResult::Conflict:
            lua_pushboolean(L, 0);
            lua_pushstring(L, "conflict");
            lua_createtable(L, 0, 1);
            SetI(L, "rev", static_cast<int64_t>(now.rev));
            return 3;
        case R::SetDraftResult::Invalid:
            lua_pushboolean(L, 0);
            lua_pushstring(L, "invalid");
            PushProblems(L, problems);
            return 3;
        case R::SetDraftResult::NotReady:
            lua_pushboolean(L, 0);
            lua_pushstring(L, "not-ready");
            return 2;
        case R::SetDraftResult::WriteFailed:
            lua_pushboolean(L, 0);
            lua_pushstring(L, "io");
            lua_pushstring(L, problems.empty() ? "the draft file was not written" : problems[0].message.c_str());
            return 3;
    }
    return 0;
}

// ---------------------------------------------------------------- validate, resolve, diff, explain
int RulesValidate(lua_State* L) {
    Caller(L);
    const auto reg = Reg();
    if (!reg) return NotReady(L);
    std::string text, err;
    if (!DocText(L, 1, &text, &err)) {
        lua_pushboolean(L, 0);
        PushOneProblem(L, "format", err);
        return 2;
    }
    R::Resolved r;
    const auto problems = R::ValidateText(text, *reg, &r);
    if (!problems.empty()) {
        lua_pushboolean(L, 0);
        PushProblems(L, problems);
        return 2;
    }
    lua_pushboolean(L, 1);
    lua_createtable(L, 0, 0);
    PushDoc(L, r.canonical);
    lua_pushstring(L, r.hash16.c_str());
    return 4;
}

// resolve(doc) -> resolved table, hash16, canonical text | nil, "invalid", problems
int RulesResolve(lua_State* L) {
    Caller(L);
    const auto reg = Reg();
    if (!reg) return NotReady(L);
    R::Resolved r;
    int rc = 0;
    if (!Resolve(L, 1, *reg, &r, nullptr, &rc)) return rc;
    PushDoc(L, r.canonical);
    lua_pushstring(L, r.hash16.c_str());
    lua_pushlstring(L, r.canonical.data(), r.canonical.size());
    return 3;
}

void PushScalar(lua_State* L, const std::string& jsonText) {
    if (jsonText.empty()) {
        lua_pushnil(L);
        return;
    }
    PushDoc(L, "[" + jsonText + "]");   // a one-element array, so a bare scalar parses
    lua_rawgeti(L, -1, 1);
    lua_remove(L, -2);
}

// diff(a[, b]) -> {changes}, count | nil, "invalid", problems. Without b, a is compared with its mode's own defaults.
int RulesDiff(lua_State* L) {
    Caller(L);
    const auto reg = Reg();
    if (!reg) return NotReady(L);
    R::Resolved a, b;
    int rc = 0;
    if (!Resolve(L, 1, *reg, &a, nullptr, &rc)) return rc;
    std::string from;
    if (lua_isnoneornil(L, 2)) {
        from = R::BaseOf(a.mode, *reg);
        b = a;
    } else {
        if (!Resolve(L, 2, *reg, &b, nullptr, &rc)) return rc;
        from = a.canonical;
    }
    const std::string to = lua_isnoneornil(L, 2) ? a.canonical : b.canonical;
    std::vector<R::Change> ch;
    std::string why;
    if (from.empty() || !R::DiffResolved(from, to, &ch, &why)) {
        lua_pushnil(L);
        lua_pushstring(L, "invalid");
        PushOneProblem(L, "mode", "the mode does not resolve here");
        return 3;
    }
    lua_createtable(L, static_cast<int>(ch.size()), 0);
    int i = 0;
    for (const R::Change& c : ch) {
        lua_createtable(L, 0, 7);
        SetS(L, "kind", c.kind);
        SetS(L, "path", c.path);
        SetS(L, "key", c.key);
        if (!c.mod.empty()) SetS(L, "mod", c.mod);
        if (!c.field.empty()) SetS(L, "field", c.field);
        PushScalar(L, c.from);
        lua_setfield(L, -2, "from");
        PushScalar(L, c.to);
        lua_setfield(L, -2, "to");
        lua_rawseti(L, -2, ++i);
    }
    lua_pushinteger(L, static_cast<lua_Integer>(ch.size()));
    return 2;
}

// explain(doc) -> text | nil, "invalid", problems. Deterministic plain text: the same document gives the same bytes on every
// machine, so a lobby can show the host's rules to everyone alike.
int RulesExplain(lua_State* L) {
    Caller(L);
    const auto reg = Reg();
    if (!reg) return NotReady(L);
    R::Resolved r;
    std::string name;
    int rc = 0;
    if (!Resolve(L, 1, *reg, &r, &name, &rc)) return rc;
    const std::string t = R::ExplainResolved(r.canonical, name, *reg);
    if (t.empty()) {
        lua_pushnil(L);
        lua_pushstring(L, "invalid");
        PushOneProblem(L, "mode", "the mode does not resolve here");
        return 3;
    }
    lua_pushlstring(L, t.data(), t.size());
    return 1;
}

// ---------------------------------------------------------------- active, lobby, match, setting, status
int RulesActive(lua_State* L) {
    if (!lua_isnoneornil(L, 1)) {
        NeedEdit(L, "active");
        luaL_checktype(L, 1, LUA_TBOOLEAN);
        R::SetLocalActive(lua_toboolean(L, 1) != 0);
    } else {
        Caller(L);
    }
    lua_pushboolean(L, R::LocalActive());
    return 1;
}

int RulesIsActive(lua_State* L) {
    Caller(L);
    lua_pushboolean(L, R::LocalActive());
    return 1;
}

int RulesLobby(lua_State* L) {
    Caller(L);
    const R::lobby::State s = R::lobby::Snapshot();
    lua_createtable(L, 0, 16);
    SetB(L, "inLobby", s.inLobby);
    SetB(L, "owner", s.owner);
    SetS(L, "hash16", s.hash16);
    SetS(L, "mode", s.mode);
    SetS(L, "modeTitle", s.modeTitle);
    if (s.changes >= 0) SetI(L, "changes", s.changes);
    if (!s.canonical.empty()) {
        PushDoc(L, s.canonical);
        lua_setfield(L, -2, "doc");
    }
    SetS(L, "ourAck", s.ourAck);
    SetB(L, "pending", s.pending);
    SetB(L, "holding", s.holding);
    SetS(L, "why", s.why);
    SetI(L, "heldFrames", s.heldFrames);
    SetS(L, "status", s.status);
    SetI(L, "mismatches", s.mismatches);
    lua_createtable(L, static_cast<int>(s.members.size()), 0);
    int i = 0;
    for (const R::lobby::Member& m : s.members) {
        lua_createtable(L, 0, 6);
        SetS(L, "id", std::to_string(m.id));
        SetS(L, "name", m.name);
        SetB(L, "self", m.self);
        SetB(L, "owner", m.owner);
        SetS(L, "ack", m.ack);
        SetS(L, "applied", m.applied);
        lua_rawseti(L, -2, ++i);
    }
    lua_setfield(L, -2, "members");
    return 1;
}

R::DocCache g_matchDoc;
const json::Value* MatchDoc(std::shared_ptr<const R::MatchRules>* keep) {
    *keep = R::Frozen();
    return *keep ? g_matchDoc.Get((*keep)->sha256, (*keep)->canonical) : nullptr;
}

// match() -> the frozen document (read only), hash16, source | nil
int RulesMatch(lua_State* L) {
    Caller(L);
    std::shared_ptr<const R::MatchRules> m;
    const json::Value* d = MatchDoc(&m);
    if (!d) {
        lua_pushnil(L);
        return 1;
    }
    PushJson(L, *d);
    PushFrozen(L, -1);
    lua_remove(L, -2);
    lua_pushstring(L, m->hash16.c_str());
    lua_pushstring(L, m->source.c_str());
    return 3;
}

// setting(key) -> the calling mod's match setting: the frozen value, else the declared default; nil, "undeclared"
int RulesSetting(lua_State* L) {
    ModRec* mod = Caller(L);
    const std::string key = luaL_checkstring(L, 1);
    const auto reg = Reg();
    std::shared_ptr<const R::MatchRules> m;
    const json::Value* d = MatchDoc(&m);
    R::SettingValue v;
    if (!reg || !R::ReadSetting(d, *reg, mod->id, key, &v)) {
        lua_pushnil(L);
        lua_pushstring(L, "undeclared");
        return 2;
    }
    switch (v.kind) {
        case R::SettingValue::Number: lua_pushinteger(L, static_cast<lua_Integer>(v.number)); break;
        case R::SettingValue::Bool: lua_pushboolean(L, v.boolean ? 1 : 0); break;
        case R::SettingValue::String: lua_pushstring(L, v.text.c_str()); break;
        default: lua_pushnil(L); break;
    }
    return 1;
}

// setStatus("drafting" | "proposed" | "" or nil) -> true | false, code. Lobby owner only.
int RulesSetStatus(lua_State* L) {
    NeedEdit(L, "setStatus");
    const std::string status = lua_isnoneornil(L, 1) ? std::string() : std::string(luaL_checkstring(L, 1));
    const R::lobby::State ls = R::lobby::Snapshot();
    const char* code = !ls.inLobby ? "not-in-lobby" : !ls.owner ? "not-host" : nullptr;
    std::string why;
    if (!code && R::lobby::SetStatus(status, &why)) {
        lua_pushboolean(L, 1);
        return 1;
    }
    lua_pushboolean(L, 0);
    lua_pushstring(L, code ? code : "invalid");
    if (!code) lua_pushstring(L, why.c_str());
    return code ? 2 : 3;
}

// ---------------------------------------------------------------- presets
std::wstring PresetDir() { return R::Dir() + L"\\presets"; }

int PresetFail(lua_State* L, R::presets::Result r, const std::vector<R::Problem>* problems = nullptr) {
    lua_pushnil(L);
    lua_pushstring(L, R::presets::ResultName(r));
    if (problems && !problems->empty()) {
        PushProblems(L, *problems);
        return 3;
    }
    return 2;
}

int PresetsList(lua_State* L) {
    Caller(L);
    const auto reg = Reg();
    if (!reg) return NotReady(L);
    const auto list = R::presets::List(PresetDir(), *reg);
    lua_createtable(L, static_cast<int>(list.size()), 0);
    int i = 0;
    for (const R::presets::Info& p : list) {
        lua_createtable(L, 0, 8);
        SetS(L, "slug", p.slug);
        SetS(L, "name", p.name);
        SetS(L, "mode", p.mode);
        if (p.changes >= 0) SetI(L, "changes", p.changes);
        SetI(L, "modified", p.modified);
        SetI(L, "bytes", static_cast<int64_t>(p.bytes));
        SetB(L, "valid", p.valid);
        if (!p.valid) {
            PushProblems(L, p.problems);
            lua_setfield(L, -2, "errors");
        }
        lua_rawseti(L, -2, ++i);
    }
    return 1;
}

// load(slug) -> doc table, name | nil, "not-found" | nil, "invalid", problems
int PresetsLoad(lua_State* L) {
    Caller(L);
    const auto reg = Reg();
    if (!reg) return NotReady(L);
    std::string text;
    std::vector<R::Problem> problems;
    const R::presets::Result r = R::presets::Load(PresetDir(), luaL_checkstring(L, 1), *reg, &text, &problems);
    if (r != R::presets::Result::Ok) return PresetFail(L, r, &problems);
    PushDoc(L, text);
    json::Value v;
    json::Error e;
    std::string name;
    if (json::Parse(text, &v, &e, R::kMaxDocBytes))
        if (const json::Value* n = v.Get("name"); n && n->IsString()) name = n->string;
    lua_pushstring(L, name.c_str());
    return 2;
}

// save(name, doc[, overwrite]) -> true, slug | false, code[, problems]
int PresetsSave(lua_State* L) {
    NeedEdit(L, "presets.save");
    const auto reg = Reg();
    if (!reg) return NotReady(L);
    const std::string name = luaL_checkstring(L, 1);
    std::string text, err;
    if (!DocText(L, 2, &text, &err)) {
        lua_pushboolean(L, 0);
        lua_pushstring(L, "invalid");
        PushOneProblem(L, "format", err);
        return 3;
    }
    const bool overwrite = lua_toboolean(L, 3) != 0;
    std::string slug;
    std::vector<R::Problem> problems;
    const R::presets::Result r = R::presets::Save(PresetDir(), name, text, overwrite, *reg, &slug, &problems);
    if (r != R::presets::Result::Ok) {
        lua_pushboolean(L, 0);
        lua_pushstring(L, R::presets::ResultName(r));
        if (!problems.empty()) return PushProblems(L, problems), 3;
        return 2;
    }
    lua_pushboolean(L, 1);
    lua_pushstring(L, slug.c_str());
    return 2;
}

int PresetsDelete(lua_State* L) {
    NeedEdit(L, "presets.delete");
    const R::presets::Result r = R::presets::Delete(PresetDir(), luaL_checkstring(L, 1));
    lua_pushboolean(L, r == R::presets::Result::Ok);
    if (r == R::presets::Result::Ok) return 1;
    lua_pushstring(L, R::presets::ResultName(r));
    return 2;
}

int PresetsRename(lua_State* L) {
    NeedEdit(L, "presets.rename");
    std::string slug;
    const R::presets::Result r = R::presets::Rename(PresetDir(), luaL_checkstring(L, 1), luaL_checkstring(L, 2), &slug);
    lua_pushboolean(L, r == R::presets::Result::Ok);
    if (r == R::presets::Result::Ok) {
        lua_pushstring(L, slug.c_str());
        return 2;
    }
    lua_pushstring(L, R::presets::ResultName(r));
    return 2;
}

// ---------------------------------------------------------------- registration
void Shared(lua_State* L, int wum) {
    static const luaL_Reg kRules[] = {{"registry", RulesRegistry},   {"draft", RulesDraft},   {"setDraft", RulesSetDraft},
                                      {"validate", RulesValidate},   {"resolve", RulesResolve}, {"diff", RulesDiff},
                                      {"explain", RulesExplain},     {"active", RulesActive},  {"isActive", RulesIsActive},
                                      {"lobby", RulesLobby},         {"match", RulesMatch},    {"setting", RulesSetting},
                                      {"setStatus", RulesSetStatus}, {"schema", RulesSchema},       {"teamPlan", RulesTeamPlan},
                                      {"frontendScheme", RulesFrontendScheme}, {nullptr, nullptr}};
    static const luaL_Reg kPresets[] = {{"list", PresetsList}, {"load", PresetsLoad},     {"save", PresetsSave},
                                        {"delete", PresetsDelete}, {"rename", PresetsRename}, {nullptr, nullptr}};
    // Get or create: wum_rules_weapons.cpp adds weapons and cardTexture to the same table, in either order.
    if (lua_getfield(L, wum, "rules") != LUA_TTABLE) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushvalue(L, -1);
        lua_setfield(L, wum, "rules");
    }
    RegisterFunctions(L, -1, kRules);
    lua_newtable(L);
    RegisterFunctions(L, -1, kPresets);
    lua_setfield(L, -2, "presets");
    lua_pop(L, 1);
}
const LibRegistrar g_reg(&Shared, nullptr);

// ---------------------------------------------------------------- the event melange.rules
json::Value Str(const std::string& s) {
    json::Value v;
    v.type = json::Type::String;
    v.string = s;
    return v;
}
json::Value Num(double n) {
    json::Value v;
    v.type = json::Type::Number;
    v.number = n;
    return v;
}
json::Value Bool(bool b) {
    json::Value v;
    v.type = json::Type::Bool;
    v.boolean = b;
    return v;
}
json::Value Event(const char* type) {
    json::Value v;
    v.type = json::Type::Object;
    v.members.emplace_back("type", Str(type));
    return v;
}
void Add(json::Value& o, const char* k, json::Value v) { o.members.emplace_back(k, std::move(v)); }

struct Seen {
    bool primed = false;
    uint64_t rev = 0;
    std::string lobbyKey;
    bool holding = false;
    std::string why;
    uint32_t applySerial = 0, mismatches = 0, extSerial = 0;
    uint32_t frame = 0;
};
Seen g_seen;
}  // namespace

// Called once per frame (sandbox.cpp). Checks the rules state a few times a second while some mod listens, and queues
// melange.rules {type = "draft" | "external" | "lobby" | "hold" | "applied" | "mismatch", ...}. The first check only records the state.
void RulesFrame() {
    static const std::string kName = "melange.rules";
    if (!HasListeners(kName)) {
        g_seen.primed = false;
        return;
    }
    if (g_seen.primed && ++g_seen.frame % 6 != 0) return;
    const R::DraftFile d = R::Draft();
    const R::lobby::State s = R::lobby::Snapshot();
    std::string key = std::string(s.inLobby ? "1" : "0") + (s.owner ? "o" : "m") + "|" + s.hash16 + "|" + s.ourAck + "|" + s.status + "|" +
                      (s.pending ? "p" : "-");
    for (const R::lobby::Member& m : s.members) key += "|" + std::to_string(m.id) + ":" + m.ack + ":" + m.applied;
    const R::ApplyResult ap = R::LastApply();
    if (!g_seen.primed) {
        g_seen = {};
        g_seen.primed = true;
        g_seen.rev = d.rev;
        g_seen.lobbyKey = key;
        g_seen.holding = s.holding;
        g_seen.why = s.why;
        g_seen.applySerial = ap.serial;
        g_seen.mismatches = s.mismatches;
        g_seen.extSerial = R::LastExternal().serial;
        return;
    }
    if (d.rev != g_seen.rev) {
        g_seen.rev = d.rev;
        json::Value e = Event("draft");
        Add(e, "rev", Num(static_cast<double>(d.rev)));
        QueueEvent(kName, std::move(e));
    }
    if (const R::ExternalChange& ex = R::LastExternal(); ex.serial != g_seen.extSerial) {
        g_seen.extSerial = ex.serial;
        json::Value e = Event("external");
        Add(e, "source", Str(ex.source));
        Add(e, "rev", Num(static_cast<double>(ex.rev)));
        QueueEvent(kName, std::move(e));
    }
    if (key != g_seen.lobbyKey) {
        g_seen.lobbyKey = key;
        json::Value e = Event("lobby");
        Add(e, "inLobby", Bool(s.inLobby));
        Add(e, "hash16", Str(s.hash16));
        Add(e, "status", Str(s.status));
        Add(e, "ourAck", Str(s.ourAck));
        QueueEvent(kName, std::move(e));
    }
    if (s.holding != g_seen.holding || s.why != g_seen.why) {
        g_seen.holding = s.holding;
        g_seen.why = s.why;
        json::Value e = Event("hold");
        Add(e, "holding", Bool(s.holding));
        Add(e, "why", Str(s.why));
        QueueEvent(kName, std::move(e));
    }
    if (ap.serial != g_seen.applySerial) {
        g_seen.applySerial = ap.serial;
        json::Value e = Event("applied");
        Add(e, "ok", Bool(ap.ok));
        Add(e, "hash16", Str(ap.hash16));
        Add(e, "mode", Str(ap.mode));
        Add(e, "round", Num(ap.round));
        QueueEvent(kName, std::move(e));
    }
    if (s.mismatches != g_seen.mismatches) {
        g_seen.mismatches = s.mismatches;
        json::Value e = Event("mismatch");
        Add(e, "count", Num(s.mismatches));
        QueueEvent(kName, std::move(e));
    }
}
}  // namespace melange::sandbox
