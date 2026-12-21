#pragma once
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "rules/doc.h"
#include "xom/xom.h"

// The Rules registry: every mode the host can pick and every match setting a mod declares (docs/rules.md).
//   vanilla/<StyleKey>   each built-in game style of LOCAL.XOM
//   scheme/<StyleKey>    each mod game style ("schemes" in spice.json) that no mode of its mod names
//   <modId>/<modeId>     each entry of a mod's "modes"
// BuildRegistry is pure (selftested); the Rules module (module.cpp) gathers its inputs in the game and logs the result.
namespace melange::rules {

// One installed mod as the registry sees it.
struct ModInput {
    std::string id, name, version;
    bool enabled = false;
    std::string why;                         // why it is off ("" when enabled)
    std::vector<ModeDecl> modes;
    std::vector<SettingDecl> matchSettings;
    std::vector<std::string> schemeKeys;     // the style keys its "schemes" added (enabled mods only)
    std::vector<Clone> clones;               // its weapon clones (base = catalog key)
    bool hasAi = false;                      // spice.json "aiCatalog" (Melange 0.21): a brain mod
    AiCatalogDecl ai;
    std::string aiHints;                     // its spice.json "ai" block, canonical JSON ("" for none)
};

struct RegistryError {
    std::string mod, path, text;
};

// Checks a mode card (mod id, relative path): exists and is a PNG of at most 512x256. Null = not checked.
using CardCheck = std::function<bool(const std::string& mod, const std::string& rel, std::string* why)>;

// `styles`: the built-in styles (mod "") then the mods' styles (mod set), as the game's style list holds them.
Registry BuildRegistry(std::vector<Style> styles, const std::vector<ModInput>& mods, const CardCheck& card,
                       std::vector<RegistryError>* errors);

// The values of every SchemeData in a style bank (LOCAL.XOM or a bank schemes::BuildSchemes made), in list order.
// Fields the catalog does not list are skipped; a missing weapon entry is left out (the resolver then reports it).
std::vector<Style> ReadStyles(const xom::Document& bank, std::string* why);

// "FE.Scheme.BnG" -> "BnG": a display title for a built-in style until the game's text is read.
std::string StyleTitleFromKey(const std::string& key);

// A PNG's size from its first 24 bytes (IHDR); false when the bytes are not a PNG.
bool PngSize(const unsigned char* data, size_t n, int* w, int* h);

// The running game's registry (module.cpp): null until the Rules module built one. Rebuilt when the mods change.
std::shared_ptr<const Registry> Current();
// The game style key the vanilla frontend has picked (FE.LastSchemeUserSelected); "" when it cannot be read.
std::string FrontendScheme();
// One log line per mode, as written to Melange.log ("vanilla/FE.Scheme.Standard \"Standard\" ...").
std::vector<std::string> Describe(const Registry& reg);

}  // namespace melange::rules
