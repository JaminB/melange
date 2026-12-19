// Applying the rules at match VM creation (Melange 0.18, task ld-04; docs/rules.md "Applying the rules"). The method
// comes from ld-01's research (docs/rules-re.md on the rules-re branch):
// - the VM-creation callback runs after the frontend's FE.LoadScheme / the joiner's GameDataSetupMsg filled
//   GM.SchemeData and before the level's Initialise copies it into the clocks and inventories; nothing writes it after;
// - CopyFrom (0x6c42e2) is shallow for refs, so GM.SchemeData's 58 WeaponSettingsData objects may be shared (with a
//   GameDataSetupMsg, or with whatever a later style load copies from). The applier never writes a shared object: it
//   deep-clones GM.SchemeData twice with the engine's own XCloneAction (as FE.LoadScheme does): one clone is the backup
//   it restores from, the other is copied in so GM.SchemeData owns fresh weapon objects, which are then written;
// - the restore waits for the match's end (back at the frontend), not each VM close, so a multi-round match keeps its
//   rules between rounds; each round's new VM gets the document again. Wins (read by the round loop, maybe between
//   rounds) stays applied until the frozen document is dropped.
#include "rules/apply.h"

#include <windows.h>

#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "core/events.h"
#include "core/game.h"
#include "core/log.h"
#include "core/mem.h"
#include "levels/engine.h"
#include "lua/engine50.h"
#include "melange/jlog.h"
#include "melange/sim.h"
#include "melange/testcmd.h"
#include "net/net.h"
#include "rules/apply_plan.h"
#include "rules/draft.h"
#include "rules/local_match.h"
#include "rules/registry.h"
#include "spawns/spawns.h"
#include "teams/apply.h"
#include "weapons/engine.h"

namespace melange::rules {
namespace {
namespace weng = melange::weapons::engine;
namespace l5 = melange::lua50;

// Engine entry points (build #1077): 0x639b83 creates an object from a class record (refcount 0); 0x893580 is the
// XCloneAction record (vtbl+0x30 mode, +0x10 source, +0x38 result; FE.LoadScheme at 0x7520f2 uses mode 2);
// 0x6c42e2 is XContainer::CopyFrom(this = dst, src), thiscall, ret 4. AddRef is vtbl+4, Release vtbl+8 (stdcall).
constexpr uintptr_t kCreate = 0x639b83, kCloneAction = 0x893580, kCopyFrom = 0x6c42e2;
constexpr int kFrontendFrames = 120;   // frames at the frontend (no match VM, Game.Scope 0) before the restore

struct Undo {
    bool active = false;     // GM.SchemeData holds what we wrote (or, winsHeld, only the frozen Wins)
    uintptr_t obj = 0;       // the GM.SchemeData object
    uintptr_t backup = 0;    // our deep clone of it from before the first apply (one reference held)
    uint64_t ptrs = 0;       // fnv of its 58 ref pointers after our last write: a style load since gives new objects
    bool winsHeld = false;   // the rest is restored; Wins keeps the frozen value until the document is dropped
    int32_t winsOrig = 0, winsApplied = 0;
};

std::mutex g_mx;   // guards the shared_ptrs and g_last (readers on other threads)
std::shared_ptr<const MatchRules> g_frozen, g_applied;
ApplyResult g_last;
// main thread only
Plan g_plan;
std::shared_ptr<const MatchRules> g_local;  // ArmLocal: one-shot, frozen at the next local StartGame
std::shared_ptr<const MatchRules> g_test;   // rules.test: one-shot, frozen at the next local StartGame
bool g_testAnyVm = false;                   // rules.test demo: frozen at the next match VM instead (the attract demo too)
bool g_localActive = false;
Undo g_undo;
uint32_t g_round = 0;
uint32_t g_frozenAtVm = 0;   // lua50::ContextSerial() when an offline document was frozen (the frontend may post StartGame twice)
int g_frontendFrames = 0;
bool g_ready = false, g_ctx = false;
bool g_warnedOnline = false;
uint32_t g_serial = 0;
VmHook g_vmHook = nullptr;

uintptr_t Rd(uintptr_t a) {
    uintptr_t v = 0;
    mem::SafeRead(a, &v, 4);
    return v;
}

bool Poke32(uintptr_t addr, int32_t v) {
    __try {
        *reinterpret_cast<int32_t*>(addr) = v;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool AddRefRaw(uintptr_t o) {
    __try {
        reinterpret_cast<unsigned long(__stdcall*)(uintptr_t)>(*reinterpret_cast<uintptr_t*>(*reinterpret_cast<uintptr_t*>(o) + 4))(o);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool ReleaseRaw(uintptr_t o) {
    if (!o) return true;
    __try {
        reinterpret_cast<unsigned long(__stdcall*)(uintptr_t)>(*reinterpret_cast<uintptr_t*>(*reinterpret_cast<uintptr_t*>(o) + 8))(o);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool CopyFromRaw(uintptr_t dst, uintptr_t src) {
    __try {
        reinterpret_cast<void(__thiscall*)(uintptr_t, uintptr_t)>(kCopyFrom)(dst, src);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// A deep clone of a XOM container (its refs cloned too), as FE.LoadScheme makes of a bank style. One reference held.
uintptr_t DeepCloneRaw(uintptr_t src) {
    __try {
        const uintptr_t act = reinterpret_cast<uintptr_t(__cdecl*)(uintptr_t)>(kCreate)(kCloneAction);
        if (!act) return 0;
        const uintptr_t vt = *reinterpret_cast<uintptr_t*>(act);
        reinterpret_cast<unsigned long(__stdcall*)(uintptr_t)>(*reinterpret_cast<uintptr_t*>(vt + 4))(act);
        reinterpret_cast<void(__stdcall*)(uintptr_t, int)>(*reinterpret_cast<uintptr_t*>(vt + 0x30))(act, 2);
        reinterpret_cast<void(__stdcall*)(uintptr_t, uintptr_t)>(*reinterpret_cast<uintptr_t*>(vt + 0x10))(act, src);
        const uintptr_t res = reinterpret_cast<uintptr_t(__stdcall*)(uintptr_t)>(*reinterpret_cast<uintptr_t*>(vt + 0x38))(act);
        if (res) reinterpret_cast<unsigned long(__stdcall*)(uintptr_t)>(*reinterpret_cast<uintptr_t*>(*reinterpret_cast<uintptr_t*>(res) + 4))(res);
        reinterpret_cast<unsigned long(__stdcall*)(uintptr_t)>(*reinterpret_cast<uintptr_t*>(vt + 8))(act);
        return res;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

uintptr_t SchemeObj() { return weng::Lookup("GM.SchemeData"); }

struct Read {
    bool ok = false;
    SchemeImage img;
    uintptr_t refs[kWeaponCount] = {};
    uint64_t ptrs = 0;
};

uint64_t PtrFnv(const uintptr_t* refs) {
    uint64_t h = 0xcbf29ce484222325ull;
    const auto* b = reinterpret_cast<const uint8_t*>(refs);
    for (size_t i = 0; i < sizeof(uintptr_t) * kWeaponCount; ++i) h = (h ^ b[i]) * 0x100000001b3ull;
    return h;
}

Read ReadScheme(uintptr_t obj) {
    Read r;
    if (!obj || !mem::SafeRead(obj, r.img.raw.data(), kSchemeSize)) return r;
    for (int i = 0; i < kWeaponCount; ++i) {
        memcpy(&r.refs[i], r.img.raw.data() + kSchemeRef0 + 4 * i, 4);
        r.img.has[i] = r.refs[i] != 0 && mem::SafeRead(r.refs[i] + kWsdAmmo, r.img.w[i].data(), 12);
    }
    uintptr_t p = 0;
    memcpy(&p, r.img.raw.data() + kSchemeName, 4);
    r.img.name = p ? weng::ReadCString(p, 96) : "";
    memcpy(&p, r.img.raw.data() + kSchemeAssisted, 4);
    r.img.assisted = p ? weng::ReadCString(p, 96) : "";
    r.ptrs = PtrFnv(r.refs);
    r.ok = true;
    return r;
}

bool RunChunk(l5::State* L, const std::string& chunk, std::string* err) {
    const auto& a = l5::A();
    const int top = a.gettop(L);
    bool ok = true;
    if (a.loadbuffer(L, chunk.data(), chunk.size(), "=rulesApply") || a.pcall(L, 0, 0, 0)) {
        const char* e = a.tostring(L, -1);
        *err = e ? e : "the chunk failed";
        ok = false;
    }
    a.settop(L, top);
    return ok;
}

std::string Join(const std::vector<std::string>& v, size_t max) {
    std::string s;
    for (size_t i = 0; i < v.size() && i < max; ++i) s += (i ? ", " : "") + v[i];
    if (v.size() > max) s += ", ... (" + std::to_string(v.size() - max) + " more)";
    return s;
}

void SetApplied(std::shared_ptr<const MatchRules> m) {
    std::lock_guard lk(g_mx);
    g_applied = std::move(m);
}

std::shared_ptr<const MatchRules> MakeRules(const Resolved& r, const char* source, int keep = -1) {
    auto m = std::make_shared<MatchRules>();
    m->canonical = r.canonical;
    m->sha256 = r.sha256;
    m->hash16 = r.hash16;
    m->mode = r.mode;
    m->schemeName = r.schemeName;
    m->source = source ? source : "";
    m->keep = keep;
    return m;
}

// The worms per team (teams/apply.h): the frozen document decides whether the Init hook stays on; after the scheme
// apply, the applied document's teams member is written (or, with none, a missed restore is made up).
void NoteFrozen() {
    const std::shared_ptr<const MatchRules> f = Frozen();
    teams::OnFrozen(f ? &f->canonical : nullptr);
}

void ApplyTeams(l5::State* L) {
    const std::shared_ptr<const MatchRules> a = Applied();
    teams::OnVmCreated(L, a ? &a->canonical : nullptr);
}

// ---------------------------------------------------------------- restore
// Puts GM.SchemeData back from the backup if it still holds what we wrote (its ref pointers unchanged since). With
// `keepWins` the frozen Wins stays (a round may still read it); it goes back when the document is dropped.
void Restore(const char* why, bool keepWins) {
    if (!g_undo.active) return;
    const uintptr_t obj = SchemeObj();
    const Read cur = ReadScheme(obj);
    const bool ours = cur.ok && obj == g_undo.obj && cur.ptrs == g_undo.ptrs;
    if (g_undo.winsHeld) {
        if (ours && cur.img.I32(kSchemeWins) == g_undo.winsApplied) {
            Poke32(obj + kSchemeWins, g_undo.winsOrig);
            LOG_INFO("[rules] Wins put back to %d (%s)", g_undo.winsOrig, why);
        }
        g_undo = Undo{};
        return;
    }
    if (!ours) {
        LOG_INFO("[rules] GM.SchemeData was loaded again by the game since the rules were applied (%s): nothing to put back", why);
        ReleaseRaw(g_undo.backup);
        g_undo = Undo{};
        return;
    }
    const bool copied = CopyFromRaw(obj, g_undo.backup);
    ReleaseRaw(g_undo.backup);
    g_undo.backup = 0;
    Read after = ReadScheme(obj);
    if (!copied || !after.ok) {
        LOG_ERROR("[rules] putting GM.SchemeData back FAILED (%s)", why);
        jlog::Rec("rules", jlog::Level::Error, "restore_failed").Str("why", why);
        g_undo = Undo{};
        return;
    }
    const std::string fnv = Hex16(SchemeFnv(after.img));
    if (keepWins && g_undo.winsApplied != g_undo.winsOrig) {
        Poke32(obj + kSchemeWins, g_undo.winsApplied);
        g_undo.winsHeld = true;
        g_undo.ptrs = after.ptrs;
        LOG_INFO("[rules] GM.SchemeData put back (%s): scheme fnv %s; Wins stays %d while the rules are frozen", why, fnv.c_str(),
                 g_undo.winsApplied);
    } else {
        g_undo = Undo{};
        LOG_INFO("[rules] GM.SchemeData put back (%s): '%s' TurnTime %d WormHealth %d; scheme fnv %s", why, after.img.name.c_str(),
                 after.img.I32(0x124), after.img.I32(0x11c), fnv.c_str());
    }
    jlog::Rec("rules", jlog::Level::Info, "restored").Str("why", why).Str("fnv", fnv).Bool("winsHeld", g_undo.winsHeld);
}

// ---------------------------------------------------------------- apply
void Fail(const MatchRules& m, const std::string& err) {
    LOG_ERROR("[rules] NOT applied %s (%s): %s", m.hash16.c_str(), m.mode.c_str(), err.c_str());
    jlog::Rec("rules", jlog::Level::Error, "apply_failed").Str("hash16", m.hash16).Str("mode", m.mode).Str("error", err);
    std::lock_guard lk(g_mx);
    g_last = ApplyResult{};
    g_last.hash16 = m.hash16;
    g_last.mode = m.mode;
    g_last.error = err;
    g_last.round = g_round;
    g_last.serial = ++g_serial;
}

void Apply(l5::State* L, const std::shared_ptr<const MatchRules>& m) {
    ++g_round;
    std::string why;
    if (!MakePlan(m->canonical, &g_plan, &why)) return Fail(*m, "the document: " + why);
    const uintptr_t obj = SchemeObj();
    Read before = ReadScheme(obj);
    if (!before.ok) return Fail(*m, "GM.SchemeData was not found");
    for (int i = 0; i < kWeaponCount; ++i)
        if (!before.refs[i]) return Fail(*m, "GM.SchemeData has a null weapon ref");

    // Still ours from an earlier round (nothing loaded the style since): write again, in place.
    bool reuse = g_undo.active && !g_undo.winsHeld && g_undo.obj == obj && g_undo.ptrs == before.ptrs && g_undo.backup;
    if (g_undo.active && !reuse) {
        if (g_undo.winsHeld && g_undo.obj == obj && g_undo.ptrs == before.ptrs && before.img.I32(kSchemeWins) == g_undo.winsApplied) {
            Poke32(obj + kSchemeWins, g_undo.winsOrig);   // the base of this apply is the style's own Wins
            before.img.SetI32(kSchemeWins, g_undo.winsOrig);
        } else if (!g_undo.winsHeld) {
            LOG_INFO("[rules] GM.SchemeData was loaded again since the last apply; taking a new copy");
            ReleaseRaw(g_undo.backup);
        }
        g_undo = Undo{};
    }
    uint32_t sharedAfter = 0;
    if (!reuse) {
        const uintptr_t backup = DeepCloneRaw(obj);
        if (!backup) return Fail(*m, "copying GM.SchemeData (XCloneAction) failed");
        const uintptr_t fresh = DeepCloneRaw(obj);
        if (!fresh) {
            ReleaseRaw(backup);
            return Fail(*m, "copying GM.SchemeData (XCloneAction) failed");
        }
        const bool copied = CopyFromRaw(obj, fresh);
        ReleaseRaw(fresh);
        const Read swapped = ReadScheme(obj);
        for (int i = 0; i < kWeaponCount; ++i)
            for (int j = 0; j < kWeaponCount; ++j) sharedAfter += swapped.refs[i] && swapped.refs[i] == before.refs[j];
        // The swap must change no value and leave no weapon object of before in place.
        if (!copied || !swapped.ok || SchemeFnv(swapped.img) != SchemeFnv(before.img) || sharedAfter) {
            if (copied) CopyFromRaw(obj, backup);
            ReleaseRaw(backup);
            char b[160];
            snprintf(b, sizeof b, "the private copy of the weapon objects failed (copied %d, %u refs still shared, fnv %s -> %s)", copied,
                     sharedAfter, Hex16(SchemeFnv(before.img)).c_str(), swapped.ok ? Hex16(SchemeFnv(swapped.img)).c_str() : "?");
            return Fail(*m, b);
        }
        g_undo = Undo{};
        g_undo.active = true;
        g_undo.obj = obj;
        g_undo.backup = backup;
        g_undo.ptrs = swapped.ptrs;
        g_undo.winsOrig = before.img.I32(kSchemeWins);
    }

    std::string err;
    if (!L || !l5::Check() || !RunChunk(L, ScalarChunk(g_plan), &err)) {
        Restore("the apply failed", false);
        return Fail(*m, "EditContainer(GM.SchemeData): " + (err.empty() ? std::string("the engine's Lua is not available") : err));
    }
    const Read mid = ReadScheme(obj);
    int written = 0;
    for (int i = 0; i < kWeaponCount && mid.ok; ++i) {
        const uintptr_t w = mid.refs[i];
        bool ok = w != 0;
        for (int k = 0; k < 3 && ok; ++k) ok = Poke32(w + kWsdAmmo + 4 * k, g_plan.weapons[i][k]);
        written += ok;
    }
    const Read after = ReadScheme(obj);
    const SchemeImage expect = Expected(before.img, g_plan);
    const uint64_t fnv = after.ok ? SchemeFnv(after.img) : 0;
    const bool ok = after.ok && written == kWeaponCount && fnv == SchemeFnv(expect);
    g_undo.ptrs = after.ptrs;
    g_undo.winsApplied = after.img.I32(kSchemeWins);

    const std::vector<std::string> changes = after.ok ? Changes(before.img, after.img) : std::vector<std::string>{};
    const std::vector<std::string> early = EarlyReadChanges(before.img, g_plan);
    if (ok) {
        LOG_INFO("[rules] applied %s (%s, %u overrides) to GM.SchemeData; scheme fnv %s%s", m->hash16.c_str(), m->mode.c_str(),
                 static_cast<unsigned>(changes.size()), Hex16(fnv).c_str(), g_round > 1 ? (" (round " + std::to_string(g_round) + ")").c_str() : "");
    } else {
        const std::vector<std::string> wrong = after.ok ? Changes(expect, after.img) : std::vector<std::string>{"unreadable"};
        LOG_ERROR("[rules] applied %s (%s) with ERRORS: %d/58 weapons written; read back differs from the document: %s",
                  m->hash16.c_str(), m->mode.c_str(), written, Join(wrong, 12).c_str());
    }
    if (!changes.empty()) LOG_INFO("[rules]   changed: %s", Join(changes, 40).c_str());
    if (!early.empty())
        LOG_WARN("[rules]   early-read fields changed (the game read them before the match VM existed; not supported yet): %s",
                 Join(early, 8).c_str());
    if (g_round == 1 || !reuse)
        LOG_INFO("[rules]   weapon objects: GM.SchemeData owns %s copies (0 shared with what the game loaded)", reuse ? "the same" : "fresh");
    jlog::Rec("rules", ok ? jlog::Level::Info : jlog::Level::Error, "applied")
        .Str("hash16", m->hash16).Str("mode", m->mode).Str("source", m->source).Str("scheme", g_plan.schemeName)
        .Str("fnv", Hex16(fnv)).Uint("overrides", changes.size()).Uint("round", g_round).Bool("ok", ok)
        .Str("earlyRead", Join(early, 8)).Uint("weapons", static_cast<uint64_t>(written));
    {
        std::lock_guard lk(g_mx);
        g_last = ApplyResult{};
        g_last.ok = ok;
        g_last.hash16 = m->hash16;
        g_last.mode = m->mode;
        g_last.fnv16 = Hex16(fnv);
        g_last.round = g_round;
        g_last.overrides = static_cast<uint32_t>(changes.size());
        if (!ok) g_last.error = "the read-back differs from the document";
        g_last.serial = ++g_serial;
        g_applied = m;
    }
}

// ---------------------------------------------------------------- events
bool Offline() { return wum::Phase() == wum::SessionPhase::None; }

bool OfflineSource(const MatchRules& m) { return m.source == "test" || m.source == "draft" || m.source == "replay" || m.source == kSourcePhone; }

void OnStartGame(const char* text, void*) {
    Restore("a new match started", false);
    const std::shared_ptr<const MatchRules> local = std::move(g_local);
    g_local.reset();
    if (!Offline()) return;   // an online match's rules are the lobby's (ld-06)
    std::string type;
    levels::engine::GetString("GameOver.GameType", &type);
    const bool plays = rules::local::PlaysDraft(text ? text : "", type);
    std::shared_ptr<const MatchRules> next;
    std::shared_ptr<const MatchRules> cur = Frozen();
    if (cur && cur->source == "replay") {
        // A replay of a recording with rules: its document is frozen already (FreezeReplay), nothing else may replace it.
    } else if (local) {
        next = local;
    } else if (cur && cur->keep >= 0 && rules::local::SecondPost(text, l5::ContextSerial(), g_frozenAtVm)) {
        // The game's second message of the start Melange armed: the draft must not take its place, it knows no `keep`.
    } else if (g_test && !g_testAnyVm) {
        next = g_test;
        g_test.reset();
    } else if (g_localActive && plays) {
        const DraftFile d = Draft();
        std::shared_ptr<const Registry> reg = Current();
        Resolved r;
        if (d.doc.empty() || !reg) {
            LOG_WARN("[rules] the local rules switch is on but there is %s; the match plays the style it was given",
                     d.doc.empty() ? "no draft" : "no registry yet");
        } else if (const auto problems = ValidateText(d.doc, *reg, &r); !problems.empty()) {
            LOG_WARN("[rules] the draft (rev %llu) is not valid now (%s); the match plays the style it was given",
                     static_cast<unsigned long long>(d.rev), ProblemsJson(problems).c_str());
        } else {
            next = MakeRules(r, "draft");
        }
    } else if (g_localActive) {
        LOG_INFO("[rules] the draft is for matches between teams: '%s' ('%s') keeps its own rules", text ? text : "", type.c_str());
    }
    const uint32_t vm = l5::ContextSerial();
    bool dropped = false;
    {
        std::lock_guard lk(g_mx);
        // A second StartGame of the same start (no match VM since the freeze) keeps the document. A mission never takes over
        // the draft of a start that came to nothing.
        if (!next && g_frozen && OfflineSource(*g_frozen) && g_frozen->source != "replay" &&
            (vm != g_frozenAtVm || (!plays && g_frozen->source == kSourceDraft))) {
            g_frozen.reset();
            dropped = true;
        }
        if (next) {
            g_frozen = next;
            g_frozenAtVm = vm;
        }
    }
    if (next || dropped) g_round = 0;
    if (next || dropped) NoteFrozen();
    if (dropped) LOG_INFO("[rules] the local rules of the last match are dropped: the match '%s' has none", text ? text : "");
    if (next)
        LOG_INFO("[rules] frozen %s (%s, style %s) for the local match '%s' (from %s)", next->hash16.c_str(), next->mode.c_str(),
                 next->schemeName.c_str(), text ? text : "", next->source.c_str());
}

void OnVmCreated(l5::State* L);

void OnContext(bool created, l5::State* L, void*) {
    if (!created) {
        SetApplied(nullptr);
        teams::OnVmClosed();   // every match VM close: the worm counts go back (teams/apply.h)
        return;
    }
    if (g_vmHook) g_vmHook(true);
    OnVmCreated(L);
    if (g_vmHook) g_vmHook(false);
}

void OnVmCreated(l5::State* L) {
    g_frontendFrames = 0;
    const levels::engine::FrontendState fs = levels::engine::ReadFrontend();
    const bool attract = fs.valid && fs.attractRunning;
    if (g_test && g_testAnyVm && Offline()) {   // a test aid: this VM gets the armed document whatever started it
        {
            std::lock_guard lk(g_mx);
            g_frozen = g_test;
        }
        LOG_INFO("[rules] frozen %s (%s) for this match VM (rules.test demo; attract demo %s)", g_test->hash16.c_str(), g_test->mode.c_str(),
                 attract ? "yes" : "no");
        g_test.reset();
        g_testAnyVm = false;
        g_round = 0;
        SetApplied(nullptr);
        NoteFrozen();
        Apply(L, Frozen());
        ApplyTeams(L);
        return;
    }
    std::shared_ptr<const MatchRules> m = Frozen();
    if (m && OfflineSource(*m) && !Offline()) {
        if (!g_warnedOnline) LOG_WARN("[rules] local rules %s are not applied to an online match", m->hash16.c_str());
        g_warnedOnline = true;
        m.reset();
    }
    if (m && attract) {
        LOG_INFO("[rules] the attract demo started: no rules for it");
        m.reset();
    }
    SetApplied(nullptr);
    if (!m) {
        LOG_INFO("[rules] match VM %u: no rules", static_cast<unsigned>(l5::ContextSerial()));
        Restore("a match without rules started", false);
        ApplyTeams(L);
        return;
    }
    Apply(L, m);
    ApplyTeams(L);
}

void OnFrame() {
    if (!g_ctx && l5::Check() && l5::Track()) {
        g_ctx = l5::OnContext(&OnContext, nullptr) != 0;
        LOG_INFO("[rules] applying at match VM creation: %s", g_ctx ? "on" : "FAILED (no VM observer)");
    }
    if (!g_undo.active || g_undo.winsHeld) {
        g_frontendFrames = 0;
        return;
    }
    // Back at the frontend for a while (no match VM, Game.Scope 0): the match is over.
    if (!sim::InMatch() && levels::engine::AtFrontend()) {
        if (++g_frontendFrames >= kFrontendFrames) {
            g_frontendFrames = 0;
            Restore("back at the frontend", Frozen() != nullptr);
        }
    } else {
        g_frontendFrames = 0;
    }
}

// ---------------------------------------------------------------- verbs
// rules.test <doc>: validates and resolves an authoring (or resolved) document and freezes it at the next local
// StartGame, for that match only. "rules.test demo <doc>" freezes it at the next match VM instead, whatever starts it
// (the attract demo too: a match that can be left with a key, to check the next match of the same session).
// "rules.test clear" disarms; "rules.test" alone reports.
bool VerbTest(std::string_view args, void*) {
    while (!args.empty() && (args.front() == ' ' || args.front() == '\t')) args.remove_prefix(1);
    bool anyVm = false;
    if (args.rfind("demo ", 0) == 0) {
        anyVm = true;
        args.remove_prefix(5);
    }
    if (args.empty() || args == "status") {
        const auto f = Frozen();
        const ApplyResult a = LastApply();
        LOG_INFO("[rules] test: armed %s; frozen %s; local switch %s; last apply %s %s round %u fnv %s; GM.SchemeData fnv %s",
                 g_test ? g_test->hash16.c_str() : "-", f ? (f->hash16 + " (" + f->source + ")").c_str() : "-",
                 g_localActive ? "on" : "off", a.hash16.empty() ? "-" : a.hash16.c_str(), a.ok ? "ok" : a.error.c_str(), a.round,
                 a.fnv16.c_str(), CurrentSchemeFnv().c_str());
        return true;
    }
    if (args == "clear") {
        g_test.reset();
        g_testAnyVm = false;
        LOG_INFO("[rules] test: disarmed");
        return true;
    }
    std::shared_ptr<const Registry> reg = Current();
    if (!reg) {
        LOG_INFO("[rules] test: no registry yet");
        return false;
    }
    Resolved r;
    const auto problems = ValidateText(args, *reg, &r);
    if (!problems.empty()) {
        LOG_INFO("[rules] test: %u problem(s) %s", static_cast<unsigned>(problems.size()), ProblemsJson(problems).c_str());
        return false;
    }
    Plan p;
    std::string why;
    if (!MakePlan(r.canonical, &p, &why)) {
        LOG_INFO("[rules] test: the resolved document cannot be applied: %s", why.c_str());
        return false;
    }
    g_test = MakeRules(r, "test");
    g_testAnyVm = anyVm;
    LOG_INFO("[rules] test: armed %s (%s, style %s, %u bytes); it applies to the next %s", r.hash16.c_str(), r.mode.c_str(),
             r.schemeName.c_str(), static_cast<unsigned>(r.canonical.size()), anyVm ? "match VM (the attract demo too)" : "local match");
    return true;
}

bool VerbLocal(std::string_view args, void*) {
    if (args == "on" || args == "1") SetLocalActive(true);
    else if (args == "off" || args == "0") SetLocalActive(false);
    else if (!args.empty()) return false;
    LOG_INFO("[rules] local rules switch %s", g_localActive ? "on" : "off");
    return true;
}

bool VerbApplied(std::string_view, void*) {
    const ApplyResult a = LastApply();
    const auto ap = Applied();
    LOG_INFO("[rules] applied: %s %s mode %s round %u overrides %u fnv %s%s%s; live VM %s; GM.SchemeData fnv now %s",
             a.hash16.empty() ? "-" : a.hash16.c_str(), a.ok ? "ok" : "FAILED", a.mode.c_str(), a.round, a.overrides, a.fnv16.c_str(),
             a.error.empty() ? "" : " error: ", a.error.c_str(), ap ? ap->hash16.c_str() : "-", CurrentSchemeFnv().c_str());
    return true;
}
}  // namespace

void Freeze(const Resolved& r, const char* source) {
    auto m = MakeRules(r, source);
    {
        std::lock_guard lk(g_mx);
        g_frozen = m;
    }
    g_round = 0;
    LOG_INFO("[rules] frozen %s (%s) from %s", r.hash16.c_str(), r.mode.c_str(), m->source.c_str());
    NoteFrozen();
}

void Unfreeze(const char* why) {
    {
        std::lock_guard lk(g_mx);
        if (!g_frozen) return;
        g_frozen.reset();
    }
    g_round = 0;
    LOG_INFO("[rules] the frozen rules are dropped (%s)", why);
    NoteFrozen();
    if (sim::InMatch()) return;   // the live match keeps them; the restore follows at the frontend
    Restore(why, false);
}

std::shared_ptr<const MatchRules> Frozen() {
    std::lock_guard lk(g_mx);
    return g_frozen;
}

std::shared_ptr<const MatchRules> Applied() {
    std::lock_guard lk(g_mx);
    return g_applied;
}

void SetLocalActive(bool on) { g_localActive = on; }
bool LocalActive() { return g_localActive; }

ApplyResult LastApply() {
    std::lock_guard lk(g_mx);
    return g_last;
}

void SetVmHook(VmHook fn) { g_vmHook = fn; }

bool CurrentSchemeFnv64(uint64_t* out) {
    const Read r = ReadScheme(SchemeObj());
    if (!r.ok) return false;
    *out = SchemeFnv(r.img);
    return true;
}

bool ApplyReady() { return g_ready; }

bool FreezeReplay(std::string_view canonical, std::string_view sha256, std::string* why) {
    if (!g_ready) {
        *why = "this build does not apply match rules (the Rules module is off or the exe is not build #1077)";
        return false;
    }
    const std::shared_ptr<const Registry> reg = Current();
    if (!reg) {
        *why = "the rules registry is not ready yet";
        return false;
    }
    if (Sha256Hex(canonical) != sha256) {
        *why = "the recorded rules do not match their hash";
        return false;
    }
    Resolved r;
    const auto problems = ValidateText(canonical, *reg, &r);
    if (!problems.empty()) {
        *why = "the recorded rules are not valid here (" + problems[0].path + ": " + problems[0].message + ")";
        return false;
    }
    if (r.sha256 != sha256) {
        *why = "the recorded rules resolve differently here (the style or mode changed)";
        return false;
    }
    Freeze(r, "replay");
    return true;
}

void ArmLocal(const Resolved& r, const char* source, int keep) {
    g_local = MakeRules(r, source, keep);
    LOG_INFO("[rules] armed %s (%s, from %s) for the match Melange starts", r.hash16.c_str(), r.mode.c_str(), source);
}

void DisarmLocal() { g_local.reset(); }

void DropLocal(const Resolved& r, const char* source, bool cameUp) {
    const std::shared_ptr<const MatchRules> f = Frozen();
    if (f && rules::local::LeftOver(f->keep, f->source, f->hash16, source, r.hash16, cameUp)) Unfreeze("the start came to nothing");
}

void UnfreezeReplay() {
    const std::shared_ptr<const MatchRules> f = Frozen();
    if (f && f->source == "replay") Unfreeze("the replay ended");
}

std::string CurrentSchemeFnv() {
    const Read r = ReadScheme(SchemeObj());
    return r.ok ? Hex16(SchemeFnv(r.img)) : "";
}

namespace apply {
bool Install() {
    if (g_ready) return true;
    if (!game::IsKnownBuild() || !mem::Expect(kCopyFrom, {0x53, 0x55, 0x56, 0x57, 0x8b, 0xf9, 0x8b, 0x07}) ||
        !mem::Expect(kCreate, {0xE8, 0x95, 0xFF, 0xFF, 0xFF})) {
        LOG_WARN("[rules] applying rules is off: the exe is not build #1077");
        return false;
    }
    g_ready = true;
    teams::Install();
    spawns::Install();   // the safe-spawn solver on the teams hooks (spawns/spawns.h)
    levels::engine::OnStartGame(&OnStartGame, nullptr);
    events::Subscribe(events::Event::Frame, [] { OnFrame(); });
    events::Subscribe(events::Event::LobbyEnter, [] {
        std::shared_ptr<const MatchRules> f = Frozen();
        if (f && OfflineSource(*f)) Unfreeze("a lobby was entered");
        Restore("a lobby was entered", false);
    });
    testcmd::Register("rules.test", &VerbTest);
    testcmd::Register("rules.local", &VerbLocal);
    testcmd::Register("rules.applied", &VerbApplied);
    return true;
}
}  // namespace apply
}  // namespace melange::rules
