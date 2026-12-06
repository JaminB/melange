#pragma once
// wum.ai's Messages API backend (Melange 0.18): one job's tool loop over POST /v1/messages with the player's own API key
// ([AI] ApiKey, through melange::secrets), on a worker thread. The loop itself is ai/api_logic.h's Machine; this file is
// its I/O: store::fetch::Send for the requests (no SDK, raw HTTPS to the one fixed host) and melange::mcp::CallAsync for
// the tools, which run on the main thread with ctx.caller "lobby-prompt" and ctx.job = the job id. No Oasis round trip,
// no process, no file. The key is sent only in the x-api-key header and is never logged.
#include <cstdint>
#include <memory>
#include <string>

#include "ai/api_logic.h"
#include "ai/backend_claude.h"

namespace melange::ai::apibackend {
struct JobSpec {
    uint32_t id = 0;
    api::Spec spec;                  // base, key, model, effort, limits, tools, system texts, prompt
    uint32_t totalMs = 240000;       // one request may take this long at most ([AI] TimeoutSec)
    bool allowLoopbackHttp = false;  // a private build's [AI] DevApiBase (http://127.0.0.1:<port>)
};
// The worker's body: runs the machine to its one "done" or "error" out (pushed to `st` with every step before it) and
// sets `exited`. st->stop is set to end the request in flight (JobState::Kill calls it).
void RunJob(JobSpec spec, std::shared_ptr<claude::JobState> st);

// [AI] DevApiBase, accepted only by builds with the private modules (MELANGE_PRIVATE_BUILD) and only as
// http://127.0.0.1:<port> or http://localhost:<port>. "" otherwise (a public build always talks to api.anthropic.com).
std::string DevApiBase(const std::string& configured);
bool PrivateBuild();
}  // namespace melange::ai::apibackend
