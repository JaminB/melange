#pragma once
// melange::secrets: one place for values that must not leak (API keys, the Deep Desert grant salt, contact addresses).
//  - Protect / Unprotect: DPAPI (current Windows user), stored in Melange.ini as "dpapi:<base64>". A value without that
//    prefix is plain text and is still read as is, so an old ini keeps working and a hand-edited key is accepted.
//  - RegisterSecretKey / IsSecret: which ini keys are secret. ini.get (in the game and in Melange.exe) shows "********"
//    for them, and ini.set never echoes or logs their value.
//  - Redact: sk-ant-... and dpapi:... in any text (the log sinks, jlog, the log exports) become "********".
//  - RequestEntry: the secure-entry overlay modal. The typed text goes from the ImGui box to DPAPI and the ini (or to a C++
//    accept hook); it never reaches Lua, the bus, the logs or an RPC reply.
#include <string>
#include <string_view>

#include "core/secret_redact.h"

namespace melange::secrets {
inline constexpr const char* kMask = "********";

// "dpapi:<base64>" for `plain`. False when DPAPI refuses (then `stored` is empty). Empty `plain` gives an empty `stored`.
bool Protect(std::string_view plain, std::string* stored);
// The plain text of an ini value: "dpapi:..." is decrypted, anything else is returned as is. False only when a dpapi:
// value cannot be decrypted (another Windows user or machine, or a damaged value); `plain` is then empty.
bool Unprotect(std::string_view stored, std::string* plain);
bool IsProtectedValue(std::string_view stored);

// A secret ini key. Both parts are matched case-insensitively and may use '*' and '?' ("NetKeys", "*"). Idempotent.
void RegisterSecretKey(std::string_view section, std::string_view keyGlob);
bool IsSecret(std::string_view section, std::string_view key);

// Melange.ini helpers for the game side (core/config.h): the plain value of a secret key, and a write that protects it.
std::string GetConfigSecret(const char* section, const char* key);
// Writes Protect(plain) (an empty `plain` clears the key). A secret is never stored as plain text by this function, so a
// DPAPI failure returns false and leaves the ini alone.
bool SetConfigSecret(const char* section, const char* key, std::string_view plain);

// ------------------------------------------------------------------------------------------ the secure-entry modal
enum class EntryResult { Saved, Cleared, Cancelled };
struct EntryRequest {
    std::string title;              // window title, e.g. "Anthropic API key"
    std::string label;              // what is being asked for (wrapped text above the box)
    std::string hint;               // small grey text under the box
    std::string section, key;       // Save stores Protect(text) here (Clear empties it); both empty: nothing is written
    std::string validationRegex;    // ECMAScript, must match the whole text; empty: any text of 1..400 characters
    std::string validationMessage;  // shown while the text does not match
    bool allowClear = true;         // show a Clear button (empties the key)
    // C++ consumers only. Called on Save with the typed text before anything is written; false keeps the modal open
    // with `rejectMessage` (or the validation message). The text is not valid after the call returns.
    bool (*accept)(std::string_view text, void* user) = nullptr;
    std::string rejectMessage;
    // Called once when the modal closes. It never gets the text.
    void (*done)(EntryResult result, void* user) = nullptr;
    void* user = nullptr;
};
// Any thread. False when another entry is open, the overlay is unavailable, or the regex is invalid. Shows the overlay
// (input captured) while open and puts it back as it was afterwards.
bool RequestEntry(const EntryRequest& req);
bool EntryActive();
}  // namespace melange::secrets
