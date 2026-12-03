// Stub of the 32-worm storage layer: not ready, 16 slots. The engine task replaces this file.
#include "teams/w32/w32.h"

namespace melange::teams::w32 {
namespace {
bool g_ready = false;
int g_mode = 16;
}  // namespace

bool Ready() { return g_ready; }
int Mode() { return g_mode; }
int Slots() { return Mode(); }

bool SetMode(int slots) {
    if (!g_ready || (slots != 16 && slots != 32)) return false;
    g_mode = slots;
    return true;
}

uint32_t PatchSetFnv() { return 0; }
void Install() {}

void ForTestsForce(bool ready, int mode) {
    g_ready = ready;
    g_mode = mode;
}
}  // namespace melange::teams::w32
