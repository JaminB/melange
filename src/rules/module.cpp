// Rules (Melange 0.18): the registry of modes and match settings, built from LOCAL.XOM, the enabled mods' game styles
// and every installed mod's spice.json "modes" / "matchSettings", rebuilt when the mods change and listed in
// Melange.log; the host's rules draft in [Rules] Dir; and applying the frozen rules at match VM creation (apply.cpp,
// known exe builds only), with the lobby agreement on them (lobby.cpp). Lua (ld-07) and RPC (ld-09) build on this.
// [Rules] Enabled=0 turns all of it off: no registry, no draft, nothing applied, no ack (the Handshake then publishes
// mlg.rules.ack "1;;off", so a host's start hold names the reason).
#include <shlobj.h>
#include <windows.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "core/config.h"
#include "core/events.h"
#include "core/game.h"
#include "core/log.h"
#include "core/module.h"
#include "lua/sim/bridge_internal.h"
#include "melange/gamestate.h"
#include "melange/jlog.h"
#include "melange/mods.h"
#include "melange/testcmd.h"
#include "mods/thumper_internal.h"
#include "rules/apply.h"
#include "rules/draft.h"
#include "rules/lobby.h"
#include "rules/registry.h"
#include "teams/apply.h"
#include "rules/report.h"
#include "schemes/builder.h"
#include "xom/xom.h"

namespace melange::rules {
namespace {
namespace fs = std::filesystem;
namespace sc = melange::schemes;

std::mutex g_mu;
std::shared_ptr<const Registry> g_reg;
std::vector<std::string> g_lastDescribe;
std::atomic<bool> g_dirty{true};
bool g_draftLoaded = false;
DraftFile g_draft;

std::wstring Documents() {
    PWSTR p = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &p)) && p) out = p;
    if (p) CoTaskMemFree(p);
    return out;
}

bool ReadFileBytes(const fs::path& p, std::vector<uint8_t>* out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    out->assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return true;
}

// The catalog key a clone's base names ("kWeaponBazooka" -> "Bazooka").
std::string BaseKey(const std::string& base) {
    const std::string k = base.rfind("kWeapon", 0) == 0 ? base.substr(7) : base;
    return FindWeapon(k) ? k : std::string();
}

void Build() {
    g_dirty = false;
    const auto t0 = std::chrono::steady_clock::now();
    const std::vector<thumper::Entry> entries = thumper::Snapshot();
    std::vector<ModInput> ins;
    std::vector<sc::Source> sources;
    std::vector<std::wstring> dirs;
    for (const thumper::Entry& e : entries) {
        const spice::Manifest& m = e.manifest;
        ModInput in;
        in.id = m.id;
        in.name = m.name;
        in.version = m.version;
        in.enabled = e.state == mods::State::Enabled;
        if (!in.enabled) in.why = e.reason.empty() ? "disabled" : e.reason;
        in.modes = m.modes;
        in.matchSettings = m.matchSettings;
        in.hasAi = m.hasAiCatalog;
        in.ai = m.aiCatalog;
        in.aiHints = m.ai;
        for (const spice::Weapon& w : m.weapons) {
            const std::string base = BaseKey(w.base);
            if (!base.empty()) in.clones.push_back({w.name, w.textName, base, m.id});
        }
        if (in.enabled && !m.schemes.empty()) {
            sc::Source s{m.id, fs::path(e.dir), {}};
            for (const auto& f : m.schemes) s.files.push_back(f.file);
            sources.push_back(std::move(s));
        }
        ins.push_back(std::move(in));
        dirs.push_back(e.dir);
    }

    // LOCAL.XOM is read once per session (the game never changes it).
    static std::unique_ptr<xom::Document> s_local;
    static bool s_localTried = false;
    std::string why;
    if (!s_local && !s_localTried) {
        s_localTried = true;
        std::vector<uint8_t> bytes;
        auto doc = std::make_unique<xom::Document>();
        const fs::path localPath = fs::path(game::GameDir()) / L"Data" / L"Tweak" / L"LOCAL.XOM";
        if (ReadFileBytes(localPath, &bytes) && !bytes.empty() && xom::parse(bytes.data(), bytes.size(), *doc, &why)) s_local = std::move(doc);
        else LOG_ERROR("[rules] Data/Tweak/LOCAL.XOM could not be read%s%s; no registry", why.empty() ? "" : ": ", why.c_str());
    }
    if (!s_local) return;
    const xom::Document& local = *s_local;
    std::vector<Style> styles = ReadStyles(local, &why);
    if (styles.empty()) {
        LOG_ERROR("[rules] LOCAL.XOM: no game styles (%s); no registry", why.c_str());
        return;
    }
    if (!sources.empty()) {
        // The same bank the Schemes module loads: LOCAL.XOM's list with the enabled mods' styles appended.
        const sc::Built built = sc::BuildSchemes(local, sources, false);
        xom::Document bank;
        std::string e2;
        if (!built.bank.empty() && xom::parse(built.bank.data(), built.bank.size(), bank, &e2)) {
            std::vector<Style> all = ReadStyles(bank, &e2);
            for (size_t i = static_cast<size_t>(built.builtIn); i < all.size(); ++i) {
                Style s = std::move(all[i]);
                for (const sc::Text& t : built.added)
                    if (t.key == s.key) {
                        s.mod = t.mod;
                        s.title = t.title;
                        for (ModInput& in : ins)
                            if (in.id == t.mod) in.schemeKeys.push_back(t.key);
                    }
                styles.push_back(std::move(s));
            }
        }
    }
    auto card = [&](const std::string& mod, const std::string& rel, std::string* w) {
        for (size_t i = 0; i < ins.size(); ++i) {
            if (ins[i].id != mod) continue;
            std::wstring wrel(rel.begin(), rel.end());
            std::vector<uint8_t> png;
            int cw = 0, ch = 0;
            std::ifstream f(fs::path(dirs[i]) / fs::path(wrel), std::ios::binary);
            png.resize(24);
            if (!f || !f.read(reinterpret_cast<char*>(png.data()), 24)) return *w = rel + " was not found", false;
            if (!PngSize(png.data(), png.size(), &cw, &ch)) return *w = rel + " is not a PNG", false;
            if (cw < 1 || ch < 1 || cw > 512 || ch > 256) return *w = rel + " is " + std::to_string(cw) + "x" + std::to_string(ch) + "; at most 512x256", false;
            return true;
        }
        return *w = "unknown mod", false;
    };
    std::vector<RegistryError> errors;
    auto reg = std::make_shared<Registry>(BuildRegistry(std::move(styles), ins, card, &errors));
    reg->aiWaived = teams::StockRosterWaiver();
    for (const RegistryError& e : errors) {
        LOG_ERROR("[rules] %s: %s: %s", e.mod.c_str(), e.path.c_str(), e.text.c_str());
        jlog::Rec("rules", jlog::Level::Error, "registry_error").Str("mod", e.mod).Str("path", e.path).Str("why", e.text);
    }
    std::vector<std::string> lines = Describe(*reg);
    size_t declared = 0, schemeModes = 0;
    for (const Mode& m : reg->modes) declared += m.kind == Mode::Declared, schemeModes += m.kind == Mode::Scheme;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_reg = reg;
        if (lines == g_lastDescribe) return;
        g_lastDescribe = lines;
    }
    LOG_INFO("[rules] registry: %u modes (%u declared, %u from mod schemes), %u styles, built in %.1f ms", static_cast<unsigned>(reg->modes.size()),
             static_cast<unsigned>(declared), static_cast<unsigned>(schemeModes), static_cast<unsigned>(reg->styles.size()),
             std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    for (const std::string& l : lines) LOG_INFO("[rules] mode %s", l.c_str());
    jlog::Rec("rules", jlog::Level::Info, "registry")
        .Uint("modes", reg->modes.size()).Uint("declared", declared).Uint("schemes", schemeModes).Uint("errors", errors.size());
}

bool VerbModes(std::string_view, void*) {
    std::shared_ptr<const Registry> reg = Current();
    if (!reg) {
        LOG_INFO("[rules] modes: no registry yet");
        return false;
    }
    for (const std::string& l : Describe(*reg)) LOG_INFO("[rules] mode %s", l.c_str());
    return true;
}

// rules.validate <json>: the problems, or the hash16 and size of the resolved document.
bool VerbValidate(std::string_view args, void*) {
    std::shared_ptr<const Registry> reg = Current();
    if (!reg) return false;
    Resolved r;
    const auto problems = ValidateText(args, *reg, &r);
    if (!problems.empty()) {
        LOG_INFO("[rules] validate: %u problem(s) %s", static_cast<unsigned>(problems.size()), ProblemsJson(problems).c_str());
        return true;
    }
    LOG_INFO("[rules] validate: ok mode=%s hash16=%s bytes=%u", r.mode.c_str(), r.hash16.c_str(), static_cast<unsigned>(r.canonical.size()));
    return true;
}

bool VerbDraft(std::string_view, void*) {
    const DraftFile d = Draft();
    LOG_INFO("[rules] draft rev=%llu in %s: %s", static_cast<unsigned long long>(d.rev), game::Narrow(Dir()).c_str(),
             d.doc.empty() ? "(none)" : d.doc.c_str());
    return true;
}

// ---- wum.sim.setting / settings / mode / rulesHash: the frozen document the match VM was given, else the declared defaults.
DocCache g_simDoc;

const json::Value* SimDoc() {
    const std::shared_ptr<const MatchRules> m = Applied();
    return m ? g_simDoc.Get(m->sha256, m->canonical) : nullptr;
}

simbridge::RulesValue ToSim(const SettingValue& v) {
    simbridge::RulesValue o;
    o.kind = v.kind == SettingValue::Number ? simbridge::RulesValue::Number
           : v.kind == SettingValue::Bool   ? simbridge::RulesValue::Bool
           : v.kind == SettingValue::String ? simbridge::RulesValue::String
                                            : simbridge::RulesValue::None;
    o.number = v.number, o.boolean = v.boolean, o.text = v.text;
    return o;
}

bool SimSetting(const char* mod, const char* key, simbridge::RulesValue* out) {
    const std::shared_ptr<const Registry> reg = Current();
    SettingValue v;
    if (!reg || !ReadSetting(SimDoc(), *reg, mod, key, &v)) return false;
    *out = ToSim(v);
    return true;
}

void SimSettings(const char* mod, std::vector<std::pair<std::string, simbridge::RulesValue>>* out) {
    const std::shared_ptr<const Registry> reg = Current();
    if (!reg) return;
    for (auto& kv : ReadSettings(SimDoc(), *reg, mod)) out->emplace_back(kv.first, ToSim(kv.second));
}

bool SimMode(std::string* out) {
    const std::shared_ptr<const MatchRules> m = Applied();
    if (!m) return false;
    *out = m->mode;
    return true;
}

bool SimHash(std::string* out) {
    const std::shared_ptr<const MatchRules> m = Applied();
    if (!m) return false;
    *out = m->hash16;
    return true;
}

const simbridge::RulesProvider kSimProvider = {&SimSetting, &SimSettings, &SimMode, &SimHash};

class Rules final : public melange::Module {
public:
    const char* Name() const override { return "Rules"; }
    const char* Description() const override { return "rules registry (modes, match settings), the host's rules draft, applying rules at match start"; }
    int Order() const override { return 59; }   // after Schemes (57): the same style bank
    bool Install() override {
        config::EnsureKey("Rules", "Dir", "");
        mods::OnChange([](void*) { g_dirty = true; }, nullptr);
        events::Subscribe(events::Event::Frame, [] {
            if (g_dirty) Build();
        });
        testcmd::Register("rules.modes", &VerbModes);
        testcmd::Register("rules.validate", &VerbValidate);
        testcmd::Register("rules.draft", &VerbDraft);
        simbridge::SetRulesProvider(&kSimProvider);
        // The lobby agreement needs the apply (known exe builds): a machine that can't apply never acks.
        if (apply::Install()) {
            lobby::Install();
            contrib::Register();
        }
        LOG_INFO("[rules] installed; folder %s", game::Narrow(Dir()).c_str());
        return true;
    }
    void Uninstall() override { contrib::Unregister(); }
};
MELANGE_MODULE(Rules);
}  // namespace

std::shared_ptr<const Registry> Current() {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_reg;
}

std::string FrontendScheme() {
    gamestate::Var v;
    if (!gamestate::Var1("FE.LastSchemeUserSelected", &v) || v.type != gamestate::VarType::String) return "";
    json::Value j;
    json::Error e;
    return json::Parse(v.value, &j, &e) && j.IsString() ? j.string : "";
}

std::wstring Dir() { return ResolveDir(config::GetString("Rules", "Dir", ""), game::GameDir(), Documents()); }

DraftFile Draft() {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_draftLoaded) {
        g_draftLoaded = true;
        std::string why;
        if (!ReadDraft(Dir(), &g_draft, &why)) {
            LOG_WARN("[rules] draft.json was not read (%s); starting with no draft", why.c_str());
            g_draft = {};
        }
    }
    return g_draft;
}

SetDraftResult SetDraft(std::string_view docText, uint64_t baseRev, std::vector<Problem>* problems, DraftFile* now) {
    const DraftFile cur = Draft();
    std::shared_ptr<const Registry> reg = Current();
    auto one = [&](const char* code, std::string msg) {
        if (problems) problems->push_back({"", code, std::move(msg), false, 0, 0, {}});
    };
    if (now) *now = cur;
    if (!reg) return one("format", "the rules registry is not built yet"), SetDraftResult::NotReady;
    if (baseRev != cur.rev) return one("conflict", "the draft is at rev " + std::to_string(cur.rev)), SetDraftResult::Conflict;
    auto found = ValidateText(docText, *reg, nullptr);
    if (!found.empty()) {
        if (problems) *problems = std::move(found);
        return SetDraftResult::Invalid;
    }
    json::Value v;
    json::Error e;
    DraftFile next;
    if (!json::Parse(docText, &v, &e) || !Canonical(v, &next.doc)) return one("format", "not canonical JSON"), SetDraftResult::Invalid;
    next.rev = cur.rev + 1;
    std::string why;
    if (!WriteDraft(Dir(), next, &why)) return one("io", why), SetDraftResult::WriteFailed;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_draft.rev != cur.rev) return one("conflict", "the draft changed meanwhile"), SetDraftResult::Conflict;
        g_draft = next;
    }
    if (now) *now = next;
    jlog::Rec("rules", jlog::Level::Info, "draft").Uint("rev", next.rev).Uint("bytes", next.doc.size());
    return SetDraftResult::Ok;
}

}  // namespace melange::rules
