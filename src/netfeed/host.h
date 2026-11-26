#pragma once
// netfeed as wum.net sees it (wum_net.cpp), Melange 0.18.0. Main thread only. Implemented by netfeed.cpp and
// consent.cpp in the game; sandbox_selftest fakes it (tests/sandbox_fakes_net.inc) so the Lua binding is tested offline.
#include <string>

namespace melange::netfeed::host {
// true, or false and "disabled" | "unavailable" | "undeclared" | "consent" | "offline" for `mod` (an empty id, the
// console, is "undeclared").
bool Available(const std::string& mod, std::string* reason);
}  // namespace melange::netfeed::host
