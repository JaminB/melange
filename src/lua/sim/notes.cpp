// SimNotes (Melange 0.21): wum.sim.hints and wum.sim.note for sim mods, wum.game.notes and the melange.note event for
// client mods (lua/sim/sim_notes.h). Presentation only: nothing here touches the match state, the Wormsign hashes or a
// replay, so it adds no engine hook.
#include <string>
#include <vector>

#include "core/log.h"
#include "core/module.h"
#include "lua/event_names.h"
#include "lua/engine50.h"
#include "lua/sandbox_core.h"
#include "lua/sim/bridge_internal.h"
#include "lua/sim/sim_notes.h"
#include "melange/lua.h"
#include "tools/json_mini.h"

namespace {
namespace l5 = melange::lua50;
namespace sn = melange::simnotes;

int g_match = 0;

void Deliver(const sn::Note& n) {
    std::string p = "{\"mod\":\"" + melange::jsonmini::Escape(n.mod) + "\",\"key\":\"" + melange::jsonmini::Escape(n.key) +
                    "\",\"seq\":" + std::to_string(n.seq);
    if (!n.json.empty()) p += ",\"value\":" + n.json;
    p += "}";
    if (!melange::lua::PostEvent(melange::sandbox::ev::kNote, p.c_str()))
        LOG_WARN("[sim] note %s.%s (seq %u) could not be queued for the client", n.mod.c_str(), n.key.c_str(), n.seq);
}

std::vector<melange::sandbox::NoteView> Provide(const char* mod) {
    std::vector<melange::sandbox::NoteView> out;
    for (sn::Note& n : sn::Read(mod)) out.push_back({std::move(n.mod), std::move(n.key), std::move(n.json)});
    return out;
}

void OnMatch(bool begin, void*) {
    if (!begin) sn::EndMatch();
}

class SimNotes final : public melange::Module {
public:
    const char* Name() const override { return "SimNotes"; }
    const char* Description() const override { return "AI hints and notes between sim and client mods (wum.sim.hints, wum.sim.note)"; }
    bool RequiresKnownBuild() const override { return true; }
    int Order() const override { return 57; }  // after SimBridge (52)
    bool Install() override {
        melange::sandbox::SetNotesProvider(&Provide);
        sn::SetSink(&Deliver);
        if (!l5::Check()) {
            LOG_WARN("[sim] engine Lua check failed: wum.sim.hints and wum.sim.note are not added");
            return true;
        }
        bool ok = melange::simbridge::AddSimFunction("hints", &sn::LHints);
        ok = melange::simbridge::AddSimFunction("note", &sn::LNote) && ok;
        if (!ok) LOG_WARN("[sim] could not add wum.sim.hints / wum.sim.note");
        g_match = melange::simbridge::OnMatch(&OnMatch, nullptr);
        return true;
    }
    void Uninstall() override {
        if (g_match) melange::simbridge::RemoveOnMatch(g_match);
        g_match = 0;
        sn::SetSink(nullptr);
        melange::sandbox::SetNotesProvider(nullptr);
        sn::EndMatch();
    }
};
}  // namespace

MELANGE_MODULE(SimNotes);
