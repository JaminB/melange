// A native reader of the game state built against the SDK header of Melange 0.20.0 (sdk_v020/gamestate.h, a verbatim copy of
// release 0.20.0's src/sdk/melange/gamestate.h): gamestate_selftest gives it today's Snapshot. The old types get their own
// namespace name, so the two headers do not clash in one program.
#include <cstdio>
#include <string>

#define gamestate gamestate_v020
#include "sdk_v020/gamestate.h"
#undef gamestate

namespace {
namespace GS = melange::gamestate_v020;
#include "gamestate_describe.inc"
}  // namespace

namespace v020 {
size_t SnapshotSize() { return sizeof(GS::Snapshot); }
std::string Read(const void* snapshot) { return DescribeSnapshot(*static_cast<const GS::Snapshot*>(snapshot)); }
}  // namespace v020
