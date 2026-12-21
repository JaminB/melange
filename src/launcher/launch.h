#pragma once
// Starting the game, shared by the launcher's Launch button (launcher.launch) and the phone helper (phone protocol
// section 10).
#include <windows.h>

#include <string>

#include "launcher/phone/power.h"
#include "launcher/setup/engine.h"

namespace melange::launcher {
// The 4 GB mode follows Melange.ini just before the game starts, so Steam's "Verify files" (which restores the stock
// exe) is undone here. "" when nothing changed, the new state, or "failed:<why>": never a reason not to start.
std::string ApplyLaa(const setup::Context& ctx);
// Through Steam for a Steam copy, else the exe itself. Steam's start stops at the game's own launcher: its Play is then
// pressed once, on a thread of its own (play.h), and the settings it shows stay as they are. *how is "steam" or "exe"; false with plain words in *error.
bool StartGameProcess(HWND owner, const std::wstring& gameDir, std::string* how, std::string* error);
// The last start came to nothing: a launcher that opens from now on is the player's own, and its Play is left to them.
void ForgetStart();
// What Steam says about itself and the game, from its registry keys and the game's appmanifest. Reads only.
phone::SteamState ReadSteam(const std::wstring& gameDir);
}  // namespace melange::launcher
