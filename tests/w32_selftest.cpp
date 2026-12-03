// The w32 interface stub contract: not ready, 16 slots, SetMode refuses; ForTestsForce lets SetMode take 16 and 32 only.
#include <cstdio>

#include "teams/w32/w32.h"

namespace w = melange::teams::w32;
static int g_pass = 0, g_fail = 0;
static void Expect(bool ok, const char* what) {
    if (ok) ++g_pass;
    else { ++g_fail; printf("FAIL: %s\n", what); }
}

int main() {
    Expect(w::kMaxSlots == 32, "kMaxSlots is 32");
    w::Install();
    Expect(!w::Ready(), "stub: not ready");
    Expect(w::Mode() == 16 && w::Slots() == 16, "stub: 16 slots");
    Expect(w::PatchSetFnv() == 0, "stub: no patch set");
    Expect(!w::SetMode(32) && w::Mode() == 16, "stub: SetMode(32) refused, stays 16");
    w::ForTestsForce(true, 16);
    Expect(w::Ready(), "forced ready");
    Expect(!w::SetMode(24) && !w::SetMode(0) && !w::SetMode(33) && w::Mode() == 16, "bad slot counts refused");
    Expect(w::SetMode(32) && w::Mode() == 32 && w::Slots() == 32, "SetMode(32) when ready");
    Expect(w::SetMode(16) && w::Mode() == 16, "SetMode(16) when ready");
    w::ForTestsForce(false, 16);
    Expect(!w::Ready() && !w::SetMode(32), "forced not ready: refused");
    printf("w32_selftest: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
