// The 32-worm layer's state (Ready, Mode, the patch-set fnv): game-free, so the selftests link it alone and drive it
// with ForTestsForce. The engine glue (w32.cpp) plugs its mode switch in through internal::SetBackend.
#include "teams/w32/w32.h"
#include "teams/w32/w32_internal.h"

namespace melange::teams::w32 {
namespace {
bool g_ready = false;
bool g_forced = false;
int g_mode = 16;
uint32_t g_fnv = 0;
internal::SetModeFn g_backend = nullptr;
}  // namespace

bool Ready() { return g_ready; }
int Mode() { return g_mode; }
int Slots() { return g_mode; }

bool SetMode(int slots) {
    if (!g_ready || (slots != 16 && slots != 32)) return false;
    if (g_backend && !g_forced && !g_backend(slots)) return false;
    g_mode = slots;
    return true;
}

uint32_t PatchSetFnv() { return g_ready ? g_fnv : 0; }

void ForTestsForce(bool ready, int mode) {
    g_forced = true;
    g_ready = ready;
    g_mode = mode;
}

namespace internal {
void SetBackend(SetModeFn fn) { g_backend = fn; }
void SetReady(bool ready) { g_ready = ready; }
void SetPatchSetFnv(uint32_t fnv) { g_fnv = fnv; }
}  // namespace internal
}  // namespace melange::teams::w32
