// sandbox_selftest fakes for wum.rules (Melange 0.18, ld-07): link-time stand-ins for the game side of src/rules, so
// wum_rules.cpp runs without the game. The document, registry (built from the fixtures, rules_world.inc), draft file and
// presets are the real code; what the game holds (the live registry, the draft's holder, the lobby, the frozen document)
// is a plain struct the cases set. Included inside namespace melange, after the other fakes.
namespace fake_rules {
inline std::shared_ptr<const melange::rules::Registry> g_reg;
inline std::wstring g_dir;                      // [Rules] Dir
inline melange::rules::DraftFile g_draft;
inline std::shared_ptr<const melange::rules::MatchRules> g_frozen;
inline bool g_active = false;
inline melange::rules::lobby::State g_lobby;
inline std::vector<std::string> g_statusCalls;  // what lobby::SetStatus was asked
inline melange::rules::ApplyResult g_apply;
inline std::string g_frontend = "FE.Scheme.Standard";
}  // namespace fake_rules

namespace rules {
std::shared_ptr<const Registry> Current() { return fake_rules::g_reg; }
std::wstring Dir() { return fake_rules::g_dir; }
DraftFile Draft() { return fake_rules::g_draft; }
std::string FrontendScheme() { return fake_rules::g_frontend; }
std::shared_ptr<const MatchRules> Frozen() { return fake_rules::g_frozen; }
void SetLocalActive(bool on) { fake_rules::g_active = on; }
bool LocalActive() { return fake_rules::g_active; }
ApplyResult LastApply() { return fake_rules::g_apply; }

// module.cpp's SetDraft, with the file write left out.
SetDraftResult SetDraft(std::string_view docText, uint64_t baseRev, std::vector<Problem>* problems, DraftFile* now) {
    const DraftFile cur = fake_rules::g_draft;
    auto one = [&](const char* code, std::string msg) {
        if (problems) problems->push_back({"", code, std::move(msg), false, 0, 0, {}});
    };
    if (now) *now = cur;
    if (!fake_rules::g_reg) return one("format", "the rules registry is not built yet"), SetDraftResult::NotReady;
    if (baseRev != cur.rev) return one("conflict", "the draft is at rev " + std::to_string(cur.rev)), SetDraftResult::Conflict;
    auto found = ValidateText(docText, *fake_rules::g_reg, nullptr);
    if (!found.empty()) {
        if (problems) *problems = std::move(found);
        return SetDraftResult::Invalid;
    }
    json::Value v;
    json::Error e;
    DraftFile next;
    if (!json::Parse(docText, &v, &e) || !Canonical(v, &next.doc)) return one("format", "not canonical JSON"), SetDraftResult::Invalid;
    next.rev = cur.rev + 1;
    fake_rules::g_draft = next;
    if (now) *now = next;
    return SetDraftResult::Ok;
}

namespace lobby {
State Snapshot() { return fake_rules::g_lobby; }
bool SetStatus(std::string_view status, std::string* why) {
    if (status != "" && status != "drafting" && status != "proposed") {
        if (why) *why = "the status is \"drafting\", \"proposed\" or empty";
        return false;
    }
    fake_rules::g_statusCalls.push_back(std::string(status));
    return true;
}
}  // namespace lobby
}  // namespace rules

namespace fake_local {
inline int g_humans = 0;                        // what StartDraft was asked
inline std::string g_map, g_refuse, g_can;
inline melange::local::Status g_status;
}  // namespace fake_local
namespace local {
std::string StartDraft(int humans, const std::string& map, std::string* why) {
    fake_local::g_humans = humans;
    fake_local::g_map = map;
    if (!fake_local::g_refuse.empty() && why) *why = "because";
    return fake_local::g_refuse;
}
std::string CanStart() { return fake_local::g_can; }
Status Read() { return fake_local::g_status; }
std::vector<Map> Maps() { return {{"Multi.One", "One", false}, {"pack:two", "Two", true}}; }
}  // namespace local
