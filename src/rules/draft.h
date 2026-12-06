#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "rules/doc.h"

// The host's rules draft, kept across launches in <[Rules] Dir>\draft.json (default Documents\Melange\rules; the test
// harness sets a per-instance folder). The file functions are pure apart from the file they name (selftested); the
// game-side Dir/Draft/SetDraft are in module.cpp. Presets (ld-07) live in the same folder, under presets\.
namespace melange::rules {

constexpr const char* kDraftFormat = "melange-rules-draft-1";

struct DraftFile {
    std::string doc;     // the authoring document, canonical JSON ("" = no draft yet)
    uint64_t rev = 0;    // bumped by every accepted SetDraft; a writer passes the rev it started from
};

// [Rules] Dir: "" = <documents>\Melange\rules; a relative path is under the game folder, as [Logging] Dir is.
std::wstring ResolveDir(const std::string& iniDir, const std::wstring& gameDir, const std::wstring& documentsDir);

std::string DraftJson(const DraftFile& d);   // {"doc":...,"format":"melange-rules-draft-1","rev":N}
bool ParseDraftJson(std::string_view text, DraftFile* out, std::string* why);
// Reads <dir>\draft.json; a missing file is an empty draft at rev 0 (true).
bool ReadDraft(const std::wstring& dir, DraftFile* out, std::string* why);
// Writes <dir>\draft.json through a temporary file and a rename, creating the folder.
bool WriteDraft(const std::wstring& dir, const DraftFile& d, std::string* why);

// --- the running game (module.cpp) ---
std::wstring Dir();
DraftFile Draft();   // loaded on first use
enum class SetDraftResult { Ok, Conflict, Invalid, NotReady, WriteFailed };
// Validates `docText` against the current registry and, when it is valid and `baseRev` is the current rev, stores its
// canonical form with rev + 1. `problems` gets the validation errors (Invalid) or one explaining the failure.
SetDraftResult SetDraft(std::string_view docText, uint64_t baseRev, std::vector<Problem>* problems, DraftFile* now);

// The last change made from outside the game's own UI (the Oasis rules.set, the MCP): who made it and the rev it made.
// Main thread. `serial` counts them, so a watcher (wum.rules event "external", the Oasis stream "rules") sees each once.
struct ExternalChange {
    uint32_t serial = 0;
    std::string source;
    uint64_t rev = 0;
};
inline ExternalChange& LastExternalMutable() {
    static ExternalChange e;
    return e;
}
inline const ExternalChange& LastExternal() { return LastExternalMutable(); }
inline void NoteExternal(std::string_view source, uint64_t rev) {
    ExternalChange& e = LastExternalMutable();
    ++e.serial;
    e.source.assign(source);
    e.rev = rev;
}

}  // namespace melange::rules
