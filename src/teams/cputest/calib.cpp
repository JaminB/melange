#include "teams/cputest/calib.h"

#include <cstdint>

#include "core/config.h"
#include "core/log.h"
#include "melange/bus.h"
#include "net/net.h"
#include "wormsign/rngtap.h"

namespace melange::teams::cputest {
namespace {
uint32_t g_seed = 0;

bool Force(int kind, uint32_t caller, uint32_t* value) {
    if (wum::Phase() != wum::SessionPhase::None) return false;   // one machine with it would desync an online match
    uint32_t x = g_seed * 2 + static_cast<uint32_t>(kind) + 1;   // splitmix32
    x *= 0x9e3779b9u;
    x = (x ^ (x >> 16)) * 0x85ebca6bu;
    x = (x ^ (x >> 13)) * 0xc2b2ae35u;
    *value = x ^ (x >> 16);
    LOG_INFO("[teams] ai: [CpuTest] Seed=%u: the %s seed is %08x (caller %08x)", g_seed, kind ? "second" : "logic", *value, caller);
    return true;
}

void Hold(const bus::MessageView& m, void*) {
    if (wum::Phase() != wum::SessionPhase::None) return;
    LOG_WARN("[teams] ai: [CpuTest] HoldEnd=1: the match is decided; %s is held back", m.name);
    bus::DropCurrent();
}
}  // namespace

void InstallCalib() {
    // test-only keys: read, never written to the ini
    const int n = config::GetInt("CpuTest", "Seed", 0);
    const bool hold = config::GetBool("CpuTest", "HoldEnd", false);
    if (n <= 0 && !hold) return;
    if (!config::GetBool("Testing", "Enabled", false)) {
        LOG_ERROR("[teams] ai: [CpuTest] Seed and HoldEnd are IGNORED: they need [Testing] Enabled=1");
        return;
    }
    if (n > 0) {
        g_seed = static_cast<uint32_t>(n);
        wormsign::rngtap::SetTestSeed(&Force);
        LOG_WARN("[teams] ai: [CpuTest] Seed=%d (test only): the game's random seeds are fixed", n);
    }
    if (hold) {
        for (const char* name : {"GameLogic.Win", "GameLogic.Draw", "GameLogic.DrawImmediately"})
            bus::SubscribeName(name, bus::Path::Post, &Hold);
        LOG_WARN("[teams] ai: [CpuTest] HoldEnd=1 (test only): a decided match does not end");
    }
}
}  // namespace melange::teams::cputest
