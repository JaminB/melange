#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "rules/doc.h"

// The rules presets (Melange 0.18; wum.rules.presets.*): named authoring documents in <[Rules] Dir>\presets\<slug>.json.
// A preset file is the authoring document itself (canonical JSON, with its display name in "name"). The slug is the name
// in lowercase: letters and digits, runs of anything else become one "-", at most 48 characters, and at most 200 presets
// exist. Every function takes the presets folder; they are pure apart from the files in it (selftested).
namespace melange::rules::presets {

constexpr size_t kMaxPresets = 200, kMaxSlug = 48;

// "My Friday Rules!" -> "my-friday-rules". "" when the name has no letter or digit (or a control character).
std::string Slug(std::string_view name);
// A slug as Slug() makes it: lowercase letters, digits and "-", not starting or ending with "-", 1..48 characters.
bool ValidSlug(std::string_view slug);

struct Info {
    std::string slug, name, mode;
    int changes = -1;          // values changed from the mode's defaults (-1 when the preset does not resolve)
    int64_t modified = 0;      // seconds since 1970
    uint64_t bytes = 0;
    bool valid = false;
    std::vector<Problem> problems;   // when !valid
};

enum class Result { Ok, NotFound, Exists, Full, BadName, Invalid, Io };
const char* ResultName(Result r);   // "ok", "not-found", "exists", "full", "bad-name", "invalid", "io"

// The presets, by slug. An invalid file (not JSON, or a document that fails validation here) is listed with its problems.
// Files that are not <valid-slug>.json are ignored; at most kMaxPresets are read.
std::vector<Info> List(const std::wstring& dir, const Registry& reg);
// The preset's canonical text. NotFound, or Invalid (with `problems`, and `text` still set when the file was readable).
Result Load(const std::wstring& dir, std::string_view slug, const Registry& reg, std::string* text, std::vector<Problem>* problems);
// Validates `docText`, sets its name to `name` and writes <slug>.json (through a temporary file and a rename, so the
// folder holds exactly the preset files). Exists without `overwrite`; Full at kMaxPresets; BadName when the name has no
// slug or is over 80 characters; Invalid with the document's problems.
Result Save(const std::wstring& dir, std::string_view name, std::string_view docText, bool overwrite, const Registry& reg,
            std::string* slug, std::vector<Problem>* problems);
Result Delete(const std::wstring& dir, std::string_view slug);
// Renames the preset and its display name; the file moves to the new slug. Exists when the new slug is taken (and is not
// the same preset).
Result Rename(const std::wstring& dir, std::string_view slug, std::string_view newName, std::string* newSlug);

}  // namespace melange::rules::presets
