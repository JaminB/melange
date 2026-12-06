// SimEndTurn: wum.sim.endTurn for sim mods, its JSONL record and the "melange.endturn" Wormsign contributor.
// The logic is in endturn_core.cpp (shared with the offline sim self-test).
#include "lua/sim/endturn.h"

#include "core/log.h"
#include "core/module.h"
#include "lua/engine50.h"
#include "lua/sim/bridge_internal.h"
#include "melange/jlog.h"
#include "melange/wormsign.h"

namespace {
void Notify(const melange::endturn::Event& e, void*) {
    melange::jlog::Rec("sim", melange::jlog::Level::Info, "end turn")
        .Str("mod", e.mod)
        .Uint("turn", e.turn)
        .Uint("tick", e.tick)
        .Int("turnMsLeft", e.turnMsLeft);
}

int g_contrib = 0;

void Contrib(melange::wormsign::Hasher& h, uint32_t, void*) {
    uint8_t b[melange::endturn::kHashBytes];
    h.Bytes(b, melange::endturn::HashBytes(b, sizeof b));
}

class SimEndTurn final : public melange::Module {
public:
    const char* Name() const override { return "SimEndTurn"; }
    const char* Description() const override { return "sim mods end the turn playing now (wum.sim.endTurn)"; }
    bool RequiresKnownBuild() const override { return true; }
    int Order() const override { return 55; }
    bool Install() override {
        if (!melange::lua50::Check()) {
            LOG_WARN("[sim] engine Lua check failed: SimEndTurn stays inert");
            return true;
        }
        melange::endturn::SetNotify(&Notify, nullptr);
        if (!melange::simbridge::AddSimFunction("endTurn", &melange::endturn::LEndTurn))
            LOG_WARN("[sim] could not add wum.sim.endTurn");
        // The calls decide when turns end, so a diverging call is named by its own contributor instead of only by the
        // turn that ended early on one machine.
        g_contrib = melange::wormsign::AddContributor("melange.endturn", &Contrib, nullptr);
        return true;
    }
    void Uninstall() override {
        if (g_contrib) melange::wormsign::RemoveContributor(g_contrib);
        g_contrib = 0;
        melange::endturn::SetNotify(nullptr, nullptr);
    }
};
}  // namespace

MELANGE_MODULE(SimEndTurn);
