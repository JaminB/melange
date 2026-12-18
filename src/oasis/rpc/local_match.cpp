// local.*: an offline match started and ended from the phone (local/control.h, docs/phone-protocol.md sections 14 and 15).
#include <windows.h>

#include <string>
#include <vector>

#include "local/control.h"
#include "oasis/providers.h"
#include "oasis/rpc/params.h"
#include "tools/json_mini.h"

namespace melange::oasis::providers {
namespace {
namespace jm = melange::jsonmini;
using rpc::Fail;

std::string StatusJson() {
    const local::Status s = local::Read();
    jm::Obj o;
    o.Int("v", 1).Str("state", s.state).Str("match", s.match).Bool("ours", s.ours).Bool("online", s.online).Bool("played", s.played);
    if (s.op.name.empty()) {
        o.Raw("op", "null");
    } else {
        jm::Obj op;
        op.Str("name", s.op.name).UInt("seq", s.op.seq).Bool("pending", s.op.pending);
        if (s.op.error.empty()) op.Raw("error", "null");
        else op.Str("error", s.op.error);
        op.Str("detail", s.op.detail);
        o.Raw("op", op.End());
    }
    return o.End();
}

void Reply(Result& r, const std::string& code, const std::string& why) {
    if (code.empty()) {
        r.json = StatusJson();
        return;
    }
    Fail(r, code == "busy" ? rpc::kBusy : rpc::kRefused, why);
    r.data = jm::Obj().Str("code", code).End();
}

void Options(const Call&, Result& r, void*) {
    const local::Options o = local::ReadOptions();
    jm::Arr modes, left, maps;
    for (const auto& m : o.modes.modes) modes.Raw(jm::Obj().Str("id", m.id).Str("title", m.title).Str("blurb", m.blurb).End());
    for (const auto& m : o.modes.left) left.Raw(jm::Obj().Str("title", m.title).Str("why", m.why).End());
    for (const auto& m : o.maps) maps.Raw(jm::Obj().Str("id", m.id).Str("title", m.title).Bool("mod", m.mod).End());
    r.json = jm::Obj().Int("v", 1).Bool("ready", o.ready).Str("code", o.code).Raw("modes", modes.End()).Raw("left", left.End())
                 .Raw("maps", maps.End()).Int("wormsMax", rules::local::kMaxWorms).Int("wormsTotal", rules::local::kMaxWormsTotal)
                 .Int("peopleMax", rules::local::kMaxHumans).End();
}

void Status(const Call&, Result& r, void*) { r.json = StatusJson(); }

bool Whole(const json::Value& p, const char* key, int lo, int hi, int* out, Result& r) {
    const json::Value* v = p.Get(key);
    if (!v || !v->IsInteger() || v->number < lo || v->number > hi) {
        Fail(r, rpc::kBadParams, std::string(key) + " must be a whole number from " + std::to_string(lo) + " to " + std::to_string(hi));
        return false;
    }
    *out = static_cast<int>(v->number);
    return true;
}
bool Text(const json::Value& p, const char* key, std::string* out, Result& r) {   // may be left out
    const json::Value* v = p.Get(key);
    if (!v || v->IsNull()) return true;
    if (!v->IsString() || v->string.size() > 128) {
        Fail(r, rpc::kBadParams, std::string(key) + " must be a text of at most 128 bytes");
        return false;
    }
    *out = v->string;
    return true;
}

// `people`: the names of those who play from a phone, "" for one without; left out: one person.
bool People(const json::Value& p, std::vector<std::string>* out, Result& r) {
    const json::Value* v = p.Get("people");
    if (!v || v->IsNull()) return true;
    bool ok = v->IsArray() && !v->items.empty() && v->items.size() <= static_cast<size_t>(rules::local::kMaxHumans);
    std::vector<std::string> names;
    if (ok)
        for (const json::Value& n : v->items) {
            ok = ok && n.IsString() && n.string.size() <= 128;
            names.push_back(n.string);
        }
    if (!ok) return Fail(r, rpc::kBadParams, "people must be a list of 1 to " + std::to_string(rules::local::kMaxHumans) + " names of at most 128 bytes");
    *out = std::move(names);
    return true;
}

void Start(const Call& c, Result& r, void*) {
    json::Value p;
    rules::local::Ask a;
    std::string map, replace;
    if (!rpc::ParseParams(c, &p, r) || !People(p, &a.people, r) ||
        !Whole(p, "opponents", a.people.size() > 1 ? 0 : 1, rules::local::kMaxOpponents, &a.opponents, r) || !Whole(p, "skill", 1, 3, &a.skill, r) ||
        !Whole(p, "worms", 1, rules::local::kMaxWorms, &a.worms, r) || !Text(p, "mode", &a.mode, r) || !Text(p, "map", &map, r) ||
        !Text(p, "replace", &replace, r))
        return;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    a.seed = static_cast<uint32_t>(now.QuadPart) ^ static_cast<uint32_t>(now.QuadPart >> 32) ^ (GetCurrentProcessId() << 16);
    std::string why;
    const std::string code = local::Start(a, map, replace, &why);
    Reply(r, code, why);
}

void End(const Call& c, Result& r, void*) {
    json::Value p;
    std::string match, why;
    if (!rpc::ParseParams(c, &p, r) || !rpc::Str(p, "match", &match, r)) return;
    const std::string code = local::End(match, &why);
    Reply(r, code, why);
}
}  // namespace

void InstallLocalMatch() {
    local::Install();
    AddMethod("local.options", &Options, nullptr, kRpcGameOnly);
    AddMethod("local.status", &Status, nullptr, kRpcGameOnly);
    AddMethod("local.start", &Start, nullptr, kRpcMutating | kRpcGameOnly);
    AddMethod("local.end", &End, nullptr, kRpcMutating | kRpcGameOnly);
}
}  // namespace melange::oasis::providers
