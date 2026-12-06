// mcp.tools, mcp.call and the `mcp` channel: the MCP tool registry (mcp/registry.h) over Oasis. Melange.exe --mcp and any
// raw Oasis client list and call the tools of mods and of core modules through these two methods.
#include <algorithm>
#include <string>

#include "ai/ai.h"
#include "core/config.h"
#include "core/config_schema.h"
#include "core/events.h"
#include "core/log.h"
#include "lua/sandbox_core.h"
#include "mcp/registry.h"
#include "net/net.h"
#include "oasis/core/router.h"
#include "oasis/providers.h"
#include "oasis/rpc/params.h"
#include "tools/json_mini.h"

namespace melange::oasis::providers {
namespace {
using rpc::Fail;
namespace reg = melange::mcp::registry;

ChannelId g_channel = 0;

std::string Phase() {
    if (sandbox::Game().inMatch || wum::Phase() == wum::SessionPhase::Match) return "match";
    if (wum::Phase() == wum::SessionPhase::Lobby) return "lobby";
    return "menu";
}

// [AI] ToolMods: ids separated by commas, semicolons or spaces; "*" allows every mod.
bool ModAllowed(const std::string& modId) {
    const std::string list = config::GetString("AI", "ToolMods", "landsraad");
    size_t i = 0;
    while (i < list.size()) {
        while (i < list.size() && (list[i] == ',' || list[i] == ';' || list[i] == ' ' || list[i] == '\t')) ++i;
        size_t j = i;
        while (j < list.size() && list[j] != ',' && list[j] != ';' && list[j] != ' ' && list[j] != '\t') ++j;
        if (j > i) {
            const std::string id = list.substr(i, j - i);
            if (id == "*" || id == modId) return true;
        }
        i = j;
    }
    return false;
}

bool TestingEnabled() { return config::GetBool("Testing", "Enabled", false); }

std::string g_lastSig;  // phase|testing|toolmods as last published

void Announce() {
    if (HasSubscribers(g_channel)) Publish(g_channel, jsonmini::Obj().UInt("rev", reg::Rev()).End());
}

void OnChanged(void*) { Announce(); }

// Availability depends on three things the registry cannot watch; a change bumps the revision like a mod load does.
void OnFrame() {
    reg::PumpMain();
    static uint64_t s_frame = 0;
    if ((++s_frame % 15) != 0) return;  // four times a second is plenty for a phase change
    const std::string sig = Phase() + "|" + (TestingEnabled() ? "1" : "0") + "|" + config::GetString("AI", "ToolMods", "landsraad");
    if (sig == g_lastSig) return;
    const bool first = g_lastSig.empty();
    g_lastSig = sig;
    if (!first) reg::Touch();
}

void OnSub(ChannelId ch, int client, std::string_view, bool subscribed, void*) {
    if (subscribed) PublishTo(ch, client, jsonmini::Obj().UInt("rev", reg::Rev()).End());
}

void Tools(const Call&, Result& r, void*) { r.json = reg::ListJson(); }

void CallTool(const Call& c, Result& r, void*) {
    json::Value p;
    std::string name;
    if (!rpc::ParseParams(c, &p, r) || !rpc::Str(p, "name", &name, r)) return;
    std::string args = "{}";
    if (const json::Value* a = p.Get("arguments"); a && !a->IsNull()) {
        if (!a->IsObject()) return (void)Fail(r, rpc::kBadParams, "arguments must be an object");
        args = sandbox::WriteJson(*a);  // exact for integers up to 2^53 and every string
    }
    reg::CallCtx ctx;
    ctx.client = "mcp";
    ctx.caller = "external";
    if (const json::Value* j = p.Get("job"); j && j->IsString()) ctx.job = j->string;
    // The in-game prompt's own Claude Code passes its job id (Melange.exe --mcp --job <id>): its calls are the lobby
    // prompt's while that job runs. Any other job value is only passed through.
    if (const uint32_t active = ai::ActiveJob(); active && ctx.job == std::to_string(active)) ctx.caller = "lobby-prompt";
    // Mutating tools are refused when [Oasis] ReadOnly=1, like a kRpcMutating method (a flag is per method, not per tool).
    if (reg::IsMutating(name) && core::router::ReadOnly()) {
        r.ok = false;
        r.code = core::kErrReadOnly;
        r.message = "Oasis is read-only ([Oasis] ReadOnly=1)";
        return;
    }
    const melange::mcp::ToolResult res = reg::Call(name, args, ctx);
    r.json = reg::ResultJson(res);
}
}  // namespace

void InstallMcp() {
    config::EnsureKey("AI", "ToolMods", "landsraad");
    config::schema::MarkLive("AI", "ToolMods");
    config::EnsureKey("Testing", "Enabled", "0");
    config::schema::MarkLive("Testing", "Enabled");
    reg::Env env;
    env.phase = &Phase;
    env.modAllowed = &ModAllowed;
    env.testingEnabled = &TestingEnabled;
    reg::SetEnv(env);
    ChannelOptions o;
    o.overflow = Overflow::Coalesce;
    o.mainThreadSubscribe = true;
    g_channel = AddChannel("mcp", o);
    OnSubscribe(g_channel, &OnSub, nullptr);
    reg::OnChange(&OnChanged, nullptr);
    events::Subscribe(events::Event::Frame, [] { OnFrame(); });
    AddMethod("mcp.tools", &Tools, nullptr);
    AddMethod("mcp.call", &CallTool, nullptr);
}
}  // namespace melange::oasis::providers
