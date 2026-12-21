// A registry for tests that need real modes without the game (rules_api_selftest, sandbox_selftest): LOCAL.XOM's 18
// built-in styles and the Kanly, Kanly Melee and Sandworms styles from tests/fixtures/rules, the Sandtide fixture
// manifest with its modes block, and Kanly and Kindjal as plain mods. The same inputs rules_doc_selftest uses.
// Included inside an anonymous namespace, after <windows.h>, <fstream>, "mods/spice.h", "rules/doc.h", "rules/registry.h"
// and "tools/json_read.h"; needs MELANGE_SOURCE_DIR.
namespace rules_world {
namespace rl = melange::rules;
namespace js = melange::json;
namespace sp = melange::spice;

inline std::wstring WideAscii(const std::string& s) { return std::wstring(s.begin(), s.end()); }

inline bool LoadJson(const std::string& rel, js::Value* v) {
    js::Error e;
    return js::ParseFile(WideAscii(std::string(MELANGE_SOURCE_DIR) + "/" + rel), v, &e);
}

inline rl::Lit LitOf(const js::Value& v) {
    if (v.IsBool()) return {rl::Lit::Bool, v.boolean ? 1 : 0, {}};
    if (v.IsString()) return {rl::Lit::Str, 0, v.string};
    return {rl::Lit::Int, static_cast<int64_t>(v.number), {}};
}

inline std::vector<rl::Style> BuiltIns() {
    std::vector<rl::Style> out;
    js::Value doc;
    if (!LoadJson("tests/fixtures/rules/local-schemes.json", &doc)) return out;
    for (const js::Value& s : doc.items) {
        rl::Style st;
        st.key = s.Get("name")->string;
        st.unlock = s.Get("lock")->string;
        for (const auto& [k, v] : s.Get("scalars")->members) st.fields[k] = LitOf(v);
        for (const auto& [k, v] : s.Get("weapons")->members)
            st.weapons[k] = {static_cast<int64_t>(v.items[0].number), static_cast<int64_t>(v.items[1].number), static_cast<int64_t>(v.items[2].number)};
        out.push_back(std::move(st));
    }
    return out;
}

inline rl::Style ModStyle(const std::vector<rl::Style>& local, const std::string& file, const std::string& mod) {
    js::Value j;
    LoadJson(file, &j);
    rl::Style st;
    for (const rl::Style& s : local)
        if (s.key == j.Get("base")->string) st = s;
    st.key = j.Get("key")->string;
    st.title = j.Get("title")->string;
    st.mod = mod;
    st.unlock.clear();
    if (const js::Value* f = j.Get("fields"))
        for (const auto& [k, v] : f->members) st.fields[k] = LitOf(v);
    if (const js::Value* w = j.Get("weapons")) {
        auto apply = [&](const std::string& key, const js::Value& e) {
            for (const auto& [vn, v] : e.members) {
                const int idx = vn == "Ammo" ? 0 : vn == "Crate" ? 1 : 2;
                if (key == "*")
                    for (auto& [wk, arr] : st.weapons) arr[idx] = static_cast<int64_t>(v.number);
                else
                    st.weapons[key][idx] = static_cast<int64_t>(v.number);
            }
        };
        if (const js::Value* all = w->Get("*")) apply("*", *all);
        for (const auto& [k, v] : w->members)
            if (k != "*") apply(k, v);
    }
    return st;
}

// False when a fixture cannot be read or the Sandtide manifest does not parse.
inline bool Make(rl::Registry* out) {
    sp::Manifest sandtide;
    std::vector<sp::Error> errs;
    if (!sp::Parse(WideAscii(std::string(MELANGE_SOURCE_DIR) + "/tests/fixtures/rules/mods/sandtide"), &sandtide, &errs) || !errs.empty())
        return false;
    std::vector<rl::Style> styles = BuiltIns();
    if (styles.empty()) return false;
    const std::vector<rl::Style> local = styles;
    styles.push_back(ModStyle(local, "tests/fixtures/rules/kanly.json", "kanly"));
    styles.push_back(ModStyle(local, "tests/fixtures/rules/kanly-melee.json", "kanly"));
    styles.push_back(ModStyle(local, "tests/fixtures/rules/sandworms.json", "sandtide"));
    std::vector<rl::ModInput> mods;
    rl::ModInput kanly;
    kanly.id = "kanly", kanly.name = "Kanly", kanly.version = "1.3.0", kanly.enabled = true;
    kanly.schemeKeys = {"FETXT.Scheme.Kanly", "FETXT.Scheme.KanlyMelee"};
    mods.push_back(kanly);
    rl::ModInput kindjal;
    kindjal.id = "kindjal", kindjal.name = "Kindjal", kindjal.version = "1.5.0", kindjal.enabled = true;
    kindjal.clones = {{"kWeaponAcidSpitter", "Acid Spitter", "Bazooka", "kindjal"}, {"kWeaponGraveSpade", "Grave Spade", "BaseballBat", "kindjal"}};
    kindjal.aiHints = R"({"version":1,"weapons":{"kWeaponGraveSpade":{"once":{"effect":"kill","note":"kindjal.execUsed","per":"team"},"roles":["melee","dig","execute"]}}})";
    mods.push_back(kindjal);
    rl::ModInput st;
    st.id = sandtide.id, st.name = sandtide.name, st.version = sandtide.version, st.enabled = true;
    st.modes = sandtide.modes;
    st.matchSettings = sandtide.matchSettings;
    st.schemeKeys = {"FETXT.Scheme.Sandworms"};
    mods.push_back(st);
    std::vector<rl::RegistryError> errors;
    *out = rl::BuildRegistry(std::move(styles), mods, nullptr, &errors);
    return errors.empty();
}
}  // namespace rules_world
