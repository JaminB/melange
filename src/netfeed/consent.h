#pragma once
// netfeed consent (Melange 0.18.0): the per-mod answer to "may this mod fetch from its declared sources", the consent
// modal that asks it when such a mod is enabled, and the overlay's Thumper/Network panel. Main thread only.
#include <string>
#include <vector>

namespace melange::netfeed::consent {
enum class Answer {
    None,     // the mod is unknown or declares no (known) source
    Pending,  // never answered, or the answer was given for other authors or another source list
    Allowed,
    Offline,  // the player chose Keep offline
};
Answer For(const std::string& mod);
const char* Name(Answer a);  // "none" | "pending" | "allowed" | "offline"
// The mod's declared sources that this Melange knows (Manifest::netSources, declared order); empty for none.
std::vector<std::string> Sources(const std::string& mod);
// The active mods that declare `source` (melange.net source events).
std::vector<std::string> ModsUsing(const std::string& source);
// Registers the panel, the mods::OnChange hook, the frame pump and the netfeed.consent test verb (netfeed.cpp's
// Install, so never from a disabled module).
void Install();
}  // namespace melange::netfeed::consent
