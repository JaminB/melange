// The page-guard probe of the 8-team layer (docs/teams8-re.md "The probe"): a test tool, in private builds only and only with
// [T8Probe] Enabled=1. While a match runs in mode 8 it reports every use of a team index past its array:
// - guard: Melange's team tables end at a no-access page;
// - watch: hardware watchpoints on the game's own team tables and sentry flags, which no game code may use in mode 8;
// - index: breakpoints at the instructions that index a stack, member or static array by team or alliance (probe_sites.inc).
// It changes nothing but time. Elsewhere these calls do nothing.
#pragma once
#include <cstddef>

namespace melange::teams::t8::probe {
#ifdef MELANGE_PRIVATE_BUILD
// `normal`, or with the probe on a copy of its bytes that ends at a no-access page. Main thread, at install, once per table.
void* Table(const char* name, void* normal, size_t bytes);
void Arm();      // after the 8-team sets are written
void Disarm();   // before they are put back
#else
inline void* Table(const char*, void* normal, size_t) { return normal; }
inline void Arm() {}
inline void Disarm() {}
#endif
}  // namespace melange::teams::t8::probe
