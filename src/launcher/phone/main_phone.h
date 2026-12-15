#pragma once
// Melange.exe --phone [--game <dir>]: the background helper for the phone companion (docs/phone-protocol.md). No window,
// no updater, no launcher.log; only outbound and loopback connections, so Windows never asks about the firewall.
#include <string>
#include <vector>

namespace melange::launcher::phone {
bool IsPhoneCommand(const std::vector<std::wstring>& args);
int Main(const std::vector<std::wstring>& args);
}  // namespace melange::launcher::phone
