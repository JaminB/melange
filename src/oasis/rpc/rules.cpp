// rules.schema, rules.get, rules.validate, rules.set, rules.presets.list/get/save/delete and the `rules` channel: the
// rules of a match (src/rules, docs/rules.md) for the test harness and the erg-mcp planner. The same registry, validator,
// draft and presets folder wum.rules uses, so a document set here is the one a Lua mod reads with wum.rules.draft().
//
// Failures are JSON-RPC errors whose message is the code (the codes wum.rules returns) and whose `data` carries the
// detail: "invalid" {errors[]}, "conflict" {rev}, "not-host", "not-ready", "io", "not-found", "exists", "full",
// "bad-name". rules.set changes the draft only offline or on the lobby owner ("not-host" for a joiner), and raises the
// melange.rules event {type = "external", source} for mods and the `rules` channel.
#include <memory>
#include <string>
#include <vector>

#include "core/events.h"
#include "core/game.h"
#include "melange/oasis.h"
#include "oasis/providers.h"
#include "oasis/rpc/params.h"
#include "rules/apply.h"
#include "rules/draft.h"
#include "rules/lobby.h"
#include "rules/presets.h"
#include "rules/registry.h"
#include "rules/report.h"
#include "tools/json_mini.h"

namespace melange::oasis::providers {
namespace {
namespace R = melange::rules;
using rpc::Fail;

ChannelId g_channel = 0;

bool FailWith(Result& r, int code, const std::string& msg, std::string data = {}) {
    Fail(r, code, msg);
    r.data = std::move(data);
    return false;
}

std::shared_ptr<const R::Registry> Reg(Result& r) {
    auto reg = R::Current();
    if (!reg) FailWith(r, rpc::kRefused, "not-ready");
    return reg;
}

std::wstring PresetDir() { return R::Dir() + L"\\presets"; }

std::string ProblemData(const std::vector<R::Problem>& p) { return jsonmini::Obj().Raw("errors", R::ProblemsJson(p)).End(); }

bool IsWs(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

// The raw text of top-level member `key` of the JSON object `json`, so a `doc` object reaches the validator as it was
// sent (a number the canonical form refuses is then named by the validator instead of failing here).
bool RawMember(std::string_view json, std::string_view key, std::string* out) {
    size_t i = 0, depth = 0;
    const size_t n = json.size();
    while (i < n) {
        const char c = json[i];
        if (c == '"') {
            size_t j = i + 1;
            while (j < n && json[j] != '"') j += json[j] == '\\' ? 2 : 1;
            const std::string_view tok = j <= n ? json.substr(i + 1, j - i - 1) : std::string_view();
            i = j + 1;
            if (depth == 1 && tok == key) {
                size_t k = i;
                while (k < n && IsWs(json[k])) ++k;
                if (k >= n || json[k] != ':') continue;   // a string value that equals the key
                ++k;
                while (k < n && IsWs(json[k])) ++k;
                const size_t start = k;
                size_t d = 0;
                while (k < n) {
                    const char ch = json[k];
                    if (ch == '"') {
                        ++k;
                        while (k < n && json[k] != '"') k += json[k] == '\\' ? 2 : 1;
                    } else if (ch == '{' || ch == '[') {
                        ++d;
                    } else if (ch == '}' || ch == ']') {
                        if (d == 0) break;
                        if (--d == 0) {
                            ++k;
                            break;
                        }
                    } else if (ch == ',' && d == 0) {
                        break;
                    }
                    ++k;
                }
                out->assign(json.substr(start, k - start));
                return true;
            }
            continue;
        }
        if (c == '{' || c == '[') ++depth;
        else if (c == '}' || c == ']') --depth;
        ++i;
    }
    return false;
}

// The `doc` parameter: a JSON text, or an object.
bool DocParam(const Call& c, const json::Value& p, std::string* text, Result& r) {
    const json::Value* d = p.Get("doc");
    if (!d || d->IsNull()) return Fail(r, rpc::kBadParams, "doc is required");
    if (d->IsString()) {
        *text = d->string;
        return true;
    }
    if (!d->IsObject()) return Fail(r, rpc::kBadParams, "doc must be a rules document (an object or its JSON text)");
    if (RawMember(c.paramsJson, "doc", text) && !text->empty()) return true;
    if (!R::Canonical(*d, text)) return Fail(r, rpc::kBadParams, "doc has a number the canonical form cannot hold");
    return true;
}

std::string SettingJson(const R::SettingDecl& d) {
    jsonmini::Obj o;
    o.Str("key", d.key).Str("type", d.type == R::SettingType::Int ? "int" : d.type == R::SettingType::Bool ? "bool" : "enum");
    o.Raw("default", R::LitJson(d.def));
    if (d.type == R::SettingType::Int) o.Int("min", d.min).Int("max", d.max).Int("step", d.step);
    if (!d.unit.empty()) o.Str("unit", d.unit);
    if (d.type == R::SettingType::Enum) {
        jsonmini::Arr a;
        for (const auto& s : d.options) a.Str(s);
        o.Raw("options", a.End());
    }
    o.Str("label", d.label);
    if (!d.help.empty()) o.Str("help", d.help);
    return o.End();
}

std::string RegistryJson(const R::Registry& reg) {
    jsonmini::Arr modes;
    for (const R::Mode& m : reg.modes) {
        jsonmini::Obj o;
        o.Str("id", m.id).Str("title", m.title).Str("blurb", m.blurb).Str("scheme", m.scheme).Str("mod", m.mod);
        o.Str("kind", m.kind == R::Mode::Vanilla ? "vanilla" : m.kind == R::Mode::Scheme ? "scheme" : "declared");
        o.Bool("available", m.available);
        if (!m.why.empty()) o.Str("why", m.why);
        jsonmini::Arr req;
        for (const auto& s : m.requiresMods) req.Str(s);
        o.Raw("requires", req.End());
        jsonmini::Arr st;
        for (const R::SettingDecl& d : m.settings) st.Raw(SettingJson(d));
        o.Raw("settings", st.End());
        modes.Raw(o.End());
    }
    jsonmini::Arr mods;
    for (const R::ModEntry& me : reg.mods) {
        jsonmini::Arr match;
        for (const R::SettingDecl* d : reg.MatchSettings(me.id)) match.Raw(SettingJson(*d));
        mods.Raw(jsonmini::Obj()
                     .Str("id", me.id)
                     .Str("name", me.name)
                     .Str("version", me.version)
                     .Bool("enabled", me.enabled)
                     .Raw("match", match.End())
                     .End());
    }
    return jsonmini::Obj().Raw("modes", modes.End()).Raw("mods", mods.End()).End();
}

std::string LobbyJson() {
    const R::lobby::State s = R::lobby::Snapshot();
    jsonmini::Arr members;
    for (const R::lobby::Member& m : s.members) {
        members.Raw(jsonmini::Obj()
                        .Str("id", std::to_string(m.id))
                        .Str("name", m.name)
                        .Bool("self", m.self)
                        .Bool("owner", m.owner)
                        .Str("ack", m.ack)
                        .Str("applied", m.applied)
                        .End());
    }
    jsonmini::Obj o;
    o.Bool("inLobby", s.inLobby).Bool("owner", s.owner).Str("hash16", s.hash16).Str("mode", s.mode).Str("modeTitle", s.modeTitle);
    if (s.changes >= 0) o.Int("changes", s.changes);
    if (!s.canonical.empty()) o.Raw("doc", s.canonical);
    o.Str("ourAck", s.ourAck).Bool("pending", s.pending).Bool("holding", s.holding).Str("why", s.why).Str("status", s.status);
    o.UInt("mismatches", s.mismatches).Raw("members", members.End());
    return o.End();
}

// ---- methods
void Schema(const Call&, Result& r, void*) {
    const auto reg = Reg(r);
    if (!reg) return;
    r.json = jsonmini::Obj().Raw("schema", R::Schema(*reg)).Raw("registry", RegistryJson(*reg)).End();
}

// {rev, draft, resolved, hash16, valid, errors?, active, lobby, match}
void Get(const Call&, Result& r, void*) {
    const auto reg = R::Current();
    const R::DraftFile d = R::Draft();
    jsonmini::Obj o;
    o.UInt("rev", d.rev).Raw("draft", d.doc.empty() ? "null" : d.doc);
    std::string resolved = "null", hash, errors;
    bool valid = false;
    if (!d.doc.empty() && reg) {
        R::Resolved res;
        const auto p = R::ValidateText(d.doc, *reg, &res);
        if (p.empty()) valid = true, resolved = res.canonical, hash = res.hash16;
        else errors = R::ProblemsJson(p);
    }
    o.Raw("resolved", resolved).Str("hash16", hash).Bool("valid", valid);
    if (!errors.empty()) o.Raw("errors", errors);
    o.Bool("active", R::LocalActive()).Raw("lobby", LobbyJson());
    if (const auto m = R::Frozen())
        o.Raw("match", jsonmini::Obj().Str("hash16", m->hash16).Str("source", m->source).Str("mode", m->mode).Raw("doc", m->canonical).End());
    else o.Raw("match", "null");
    r.json = o.End();
}

void Validate(const Call& c, Result& r, void*) {
    json::Value p;
    std::string text;
    if (!rpc::ParseParams(c, &p, r) || !DocParam(c, p, &text, r)) return;
    const auto reg = Reg(r);
    if (!reg) return;
    R::Resolved res;
    const auto problems = R::ValidateText(text, *reg, &res);
    if (!problems.empty()) {
        r.json = jsonmini::Obj().Bool("ok", false).Raw("errors", R::ProblemsJson(problems)).Raw("resolved", "null").Str("hash16", "").End();
        return;
    }
    r.json = jsonmini::Obj().Bool("ok", true).Raw("errors", "[]").Raw("resolved", res.canonical).Str("hash16", res.hash16).End();
}

std::string CleanSource(const std::string& s) {
    std::string o;
    for (unsigned char ch : s)
        if (ch >= 0x20 && ch < 0x7f && o.size() < 40) o += static_cast<char>(ch);
    return o.empty() ? "rpc" : o;
}

void Set(const Call& c, Result& r, void*) {
    json::Value p;
    std::string text, source;
    if (!rpc::ParseParams(c, &p, r) || !DocParam(c, p, &text, r) || !rpc::Str(p, "source", &source, r, false)) return;
    source = CleanSource(source);
    const R::lobby::State ls = R::lobby::Snapshot();
    if (ls.inLobby && !ls.owner) {
        FailWith(r, rpc::kRefused, "not-host");
        return;
    }
    uint64_t base = R::Draft().rev;
    if (const json::Value* b = p.Get("baseRev"); b && !b->IsNull()) {
        if (!b->IsNumber() || b->number < 0) {
            Fail(r, rpc::kBadParams, "baseRev must be a revision number");
            return;
        }
        base = static_cast<uint64_t>(b->number);
    }
    std::vector<R::Problem> problems;
    R::DraftFile now;
    switch (R::SetDraft(text, base, &problems, &now)) {
        case R::SetDraftResult::Ok: {
            std::string hash;
            if (const auto reg = R::Current()) {
                R::Resolved res;
                if (R::ValidateText(text, *reg, &res).empty()) hash = res.hash16;
            }
            R::NoteExternal(source, now.rev);
            r.json = jsonmini::Obj().Bool("ok", true).UInt("rev", now.rev).Str("hash16", hash).Str("source", source).End();
            return;
        }
        case R::SetDraftResult::Conflict:
            FailWith(r, rpc::kRefused, "conflict", jsonmini::Obj().UInt("rev", now.rev).End());
            return;
        case R::SetDraftResult::Invalid:
            FailWith(r, rpc::kBadParams, "invalid", ProblemData(problems));
            return;
        case R::SetDraftResult::NotReady:
            FailWith(r, rpc::kRefused, "not-ready");
            return;
        case R::SetDraftResult::WriteFailed:
            FailWith(r, rpc::kRefused, "io", jsonmini::Obj().Str("detail", problems.empty() ? "" : problems[0].message).End());
            return;
    }
}

void PresetsList(const Call&, Result& r, void*) {
    const auto reg = Reg(r);
    if (!reg) return;
    jsonmini::Arr a;
    for (const R::presets::Info& p : R::presets::List(PresetDir(), *reg)) {
        jsonmini::Obj o;
        o.Str("slug", p.slug).Str("name", p.name).Str("mode", p.mode);
        if (p.changes >= 0) o.Int("changes", p.changes);
        o.Int("modified", p.modified).UInt("bytes", p.bytes).Bool("valid", p.valid);
        if (!p.valid) o.Raw("errors", R::ProblemsJson(p.problems));
        a.Raw(o.End());
    }
    r.json = a.End();
}

void PresetFail(Result& r, R::presets::Result res, const std::vector<R::Problem>& problems) {
    const int code = res == R::presets::Result::Invalid || res == R::presets::Result::BadName ? rpc::kBadParams : rpc::kRefused;
    FailWith(r, code, R::presets::ResultName(res), problems.empty() ? std::string() : ProblemData(problems));
}

void PresetsGet(const Call& c, Result& r, void*) {
    json::Value p;
    std::string slug;
    if (!rpc::ParseParams(c, &p, r) || !rpc::Str(p, "slug", &slug, r)) return;
    const auto reg = Reg(r);
    if (!reg) return;
    std::string text;
    std::vector<R::Problem> problems;
    const R::presets::Result res = R::presets::Load(PresetDir(), slug, *reg, &text, &problems);
    if (res != R::presets::Result::Ok) {
        PresetFail(r, res, problems);
        return;
    }
    std::string name;
    json::Value v;
    json::Error e;
    if (json::Parse(text, &v, &e, R::kMaxDocBytes))
        if (const json::Value* n = v.Get("name"); n && n->IsString()) name = n->string;
    r.json = jsonmini::Obj().Str("slug", slug).Str("name", name).Raw("doc", text).End();
}

void PresetsSave(const Call& c, Result& r, void*) {
    json::Value p;
    std::string name, text;
    bool overwrite = false;
    if (!rpc::ParseParams(c, &p, r) || !rpc::Str(p, "name", &name, r) || !DocParam(c, p, &text, r)) return;
    if (const json::Value* o = p.Get("overwrite"); o && o->IsBool()) overwrite = o->boolean;
    const auto reg = Reg(r);
    if (!reg) return;
    std::string slug;
    std::vector<R::Problem> problems;
    const R::presets::Result res = R::presets::Save(PresetDir(), name, text, overwrite, *reg, &slug, &problems);
    if (res != R::presets::Result::Ok) {
        PresetFail(r, res, problems);
        return;
    }
    r.json = jsonmini::Obj().Bool("ok", true).Str("slug", slug).End();
}

void PresetsDelete(const Call& c, Result& r, void*) {
    json::Value p;
    std::string slug;
    if (!rpc::ParseParams(c, &p, r) || !rpc::Str(p, "slug", &slug, r)) return;
    const R::presets::Result res = R::presets::Delete(PresetDir(), slug);
    if (res != R::presets::Result::Ok) {
        PresetFail(r, res, {});
        return;
    }
    r.json = jsonmini::Obj().Bool("ok", true).End();
}

// ---- the `rules` channel: the events of melange.rules, polled about every 6 frames while someone listens. A new
// subscriber first gets {"type":"snapshot", ...}.
struct Seen {
    bool primed = false;
    uint64_t rev = 0;
    std::string lobbyKey;
    bool holding = false;
    std::string why;
    uint32_t applySerial = 0, mismatches = 0, extSerial = 0, frame = 0;
} g_seen;

std::string Snapshot() {
    const R::DraftFile d = R::Draft();
    const R::lobby::State s = R::lobby::Snapshot();
    return jsonmini::Obj()
        .Str("type", "snapshot")
        .UInt("rev", d.rev)
        .Bool("inLobby", s.inLobby)
        .Bool("owner", s.owner)
        .Str("hash16", s.hash16)
        .Str("status", s.status)
        .Bool("holding", s.holding)
        .Bool("active", R::LocalActive())
        .End();
}

void OnSub(ChannelId ch, int client, std::string_view, bool subscribed, void*) {
    if (subscribed) PublishTo(ch, client, Snapshot());
}

void OnFrame() {
    if (!HasSubscribers(g_channel)) {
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
    const R::ExternalChange& ex = R::LastExternal();
    if (!g_seen.primed) {
        g_seen = {};
        g_seen.primed = true;
        g_seen.rev = d.rev;
        g_seen.lobbyKey = key;
        g_seen.holding = s.holding;
        g_seen.why = s.why;
        g_seen.applySerial = ap.serial;
        g_seen.mismatches = s.mismatches;
        g_seen.extSerial = ex.serial;
        return;
    }
    if (d.rev != g_seen.rev) {
        g_seen.rev = d.rev;
        Publish(g_channel, jsonmini::Obj().Str("type", "draft").UInt("rev", d.rev).End());
    }
    if (ex.serial != g_seen.extSerial) {
        g_seen.extSerial = ex.serial;
        Publish(g_channel, jsonmini::Obj().Str("type", "external").Str("source", ex.source).UInt("rev", ex.rev).End());
    }
    if (key != g_seen.lobbyKey) {
        g_seen.lobbyKey = key;
        Publish(g_channel, jsonmini::Obj()
                               .Str("type", "lobby")
                               .Bool("inLobby", s.inLobby)
                               .Str("hash16", s.hash16)
                               .Str("status", s.status)
                               .Str("ourAck", s.ourAck)
                               .End());
    }
    if (s.holding != g_seen.holding || s.why != g_seen.why) {
        g_seen.holding = s.holding;
        g_seen.why = s.why;
        Publish(g_channel, jsonmini::Obj().Str("type", "hold").Bool("holding", s.holding).Str("why", s.why).End());
    }
    if (ap.serial != g_seen.applySerial) {
        g_seen.applySerial = ap.serial;
        Publish(g_channel, jsonmini::Obj()
                               .Str("type", "applied")
                               .Bool("ok", ap.ok)
                               .Str("hash16", ap.hash16)
                               .Str("mode", ap.mode)
                               .UInt("round", ap.round)
                               .End());
    }
    if (s.mismatches != g_seen.mismatches) {
        g_seen.mismatches = s.mismatches;
        Publish(g_channel, jsonmini::Obj().Str("type", "mismatch").UInt("count", s.mismatches).End());
    }
}
}  // namespace

void InstallRules() {
    ChannelOptions o;
    o.mainThreadSubscribe = true;
    g_channel = AddChannel("rules", o);
    OnSubscribe(g_channel, &OnSub, nullptr);
    events::Subscribe(events::Event::Frame, &OnFrame);
    AddMethod("rules.schema", &Schema, nullptr, kRpcGameOnly);
    AddMethod("rules.get", &Get, nullptr, kRpcGameOnly);
    AddMethod("rules.validate", &Validate, nullptr, kRpcGameOnly);
    AddMethod("rules.set", &Set, nullptr, kRpcMutating | kRpcGameOnly);
    AddMethod("rules.presets.list", &PresetsList, nullptr, kRpcGameOnly);
    AddMethod("rules.presets.get", &PresetsGet, nullptr, kRpcGameOnly);
    AddMethod("rules.presets.save", &PresetsSave, nullptr, kRpcMutating | kRpcGameOnly);
    AddMethod("rules.presets.delete", &PresetsDelete, nullptr, kRpcMutating | kRpcGameOnly);
}
}  // namespace melange::oasis::providers
