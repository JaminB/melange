// sandbox_selftest fakes for wum.ai (Melange 0.18): link-time stand-ins for ai:: (ai/ai.h), so wum_ai.cpp runs without
// Claude Code, Oasis or the game. Included inside namespace melange, after the other fakes. The fake host records what
// the binding passed (fake_ai::*) and delivers events on request. The real host's logic is tested by ai_selftest.
}  // namespace melange
#include "ai/ai.h"
namespace melange {
namespace fake_ai {
inline std::set<std::string> g_allowed = {"aimod"};
inline ai::Status g_status;
inline std::vector<ai::AskReq> g_asks;
inline std::string g_askReason;  // "" = the ask succeeds
inline uint32_t g_nextJob = 1;
inline std::vector<std::pair<std::string, uint32_t>> g_cancels;
inline uint32_t g_running = 0;  // the job Cancel accepts
inline ai::ConnectInfo g_connect;
inline std::vector<std::pair<std::string, bool>> g_registers;  // (mod, gesture)
inline std::string g_registerReason;
inline std::vector<std::pair<std::string, bool>> g_keyAsks;  // (mod, gesture)
inline std::string g_keyReason;
inline ai::Sink* g_sink = nullptr;
inline void Emit(const std::string& mod, const std::string& payload) {
    json::Value v;
    json::Error e;
    json::Parse(payload, &v, &e);
    if (g_sink) g_sink->Event(mod, v);
}
}  // namespace fake_ai
namespace ai {
bool PhoneAllowed() { return fake_ai::g_status.phone; }
bool ModAllowed(const std::string& mod) { return fake_ai::g_allowed.count(mod) != 0; }
Status GetStatus() { return fake_ai::g_status; }
uint32_t Ask(const AskReq& r, std::string* reason) {
    fake_ai::g_asks.push_back(r);
    if (!r.gesture) {
        *reason = "gesture";
        return 0;
    }
    if (!fake_ai::g_askReason.empty()) {
        *reason = fake_ai::g_askReason;
        return 0;
    }
    fake_ai::g_running = fake_ai::g_nextJob++;
    return fake_ai::g_running;
}
bool Cancel(const std::string& mod, uint32_t job) {
    fake_ai::g_cancels.emplace_back(mod, job);
    return job == fake_ai::g_running;
}
ConnectInfo GetConnectInfo() { return fake_ai::g_connect; }
bool RegisterClaude(const std::string& mod, bool gesture, std::string* reason) {
    fake_ai::g_registers.emplace_back(mod, gesture);
    if (!gesture) {
        *reason = "gesture";
        return false;
    }
    if (!fake_ai::g_registerReason.empty()) {
        *reason = fake_ai::g_registerReason;
        return false;
    }
    return true;
}
bool RequestKey(const std::string& mod, bool gesture, std::string* reason) {
    fake_ai::g_keyAsks.emplace_back(mod, gesture);
    if (!gesture) {
        *reason = "gesture";
        return false;
    }
    if (!fake_ai::g_keyReason.empty()) {
        *reason = fake_ai::g_keyReason;
        return false;
    }
    return true;
}
void SetSink(Sink* sink) { fake_ai::g_sink = sink; }
uint32_t ActiveJob() { return fake_ai::g_running; }
const char* Preamble() { return ""; }
std::string SystemPrompt(const std::string& s) { return s; }
}  // namespace ai
