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

// Runs `runner` --phone-firewall add|remove elevated (Windows asks the player) and waits. add: `runner` is the program
// the rule is for. False when the player said no, or it failed.
bool AskFirewall(const std::wstring& runner, bool add);
// The elevated side: Melange.exe --phone-firewall add|remove. add names this program, never one it was given.
int FirewallMain(const std::vector<std::wstring>& args);
}  // namespace melange::launcher::phone
