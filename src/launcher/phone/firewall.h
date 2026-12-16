#pragma once
// The one Windows Firewall rule the direct connection needs (docs/phone-protocol.md section 8): inbound UDP, only the
// helper's program, only from the local subnet. It is added and removed only when the player agrees to Windows'
// administrator prompt; reading the rules needs no rights.
#include <string>
#include <vector>

namespace melange::launcher::phone {
enum class Firewall {
    Allowed,   // an enabled inbound rule lets this program take UDP, and none blocks it
    Missing,
    Blocked,   // a block rule wins over any allow rule
};
Firewall FirewallState(const std::wstring& program);

enum class Asked { Done, Refused, Failed };   // Refused: No, the prompt closed or left until Windows took it away
// Runs `runner` --phone-firewall add|remove elevated and waits: as long as Windows' prompt is open, then up to a minute
// for the change itself. add: `runner` is the program the rule is for.
Asked AskFirewall(const std::wstring& runner, bool add);
// The elevated side: Melange.exe --phone-firewall add|remove. add names this program, never one it was given.
int FirewallMain(const std::vector<std::wstring>& args);
}  // namespace melange::launcher::phone
