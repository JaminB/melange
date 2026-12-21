#include "teams/cpu/state.h"

#include <cstring>

namespace melange::teams::cpu {

size_t State::HashBytes(uint8_t* out, size_t cap) const {
    if (cap < kHashBytes) return 0;
    size_t n = 0;
    out[n++] = static_cast<uint8_t>(cur_);
    out[n++] = static_cast<uint8_t>((between_ ? 1 : 0) | (counting_ ? 2 : 0) | (timedOut_ ? 4 : 0) | (stock_ ? 8 : 0));
    out[n++] = 0;
    out[n++] = 0;
    memcpy(out + n, &turn_, 4);
    n += 4;
    for (const Team& x : t) {
        out[n++] = static_cast<uint8_t>((x.roster ? 1 : 0) | (x.taken ? 2 : 0) | (x.marked ? 4 : 0) | (x.flipped ? 8 : 0));
        out[n++] = static_cast<uint8_t>(x.level);
        out[n++] = 0;
        out[n++] = 0;
        memcpy(out + n, &x.inputs, 4);
        memcpy(out + n + 4, &x.idleTurns, 4);
        n += 8;
    }
    return n;
}

namespace {
#define BUTTON(x) {x "Pressed", false}, {x "Released", false}
#define DOTTED(x) {x ".Pressed", false}, {x ".Released", false}
#define ONOFF(x) {x ".On", false}, {x ".Off", false}
constexpr InputName kInputs[] = {
    BUTTON("Input.MoveForward"), BUTTON("Input.MoveBackward"), BUTTON("Input.MoveLeft"), BUTTON("Input.MoveRight"),
    BUTTON("Input.TurnLeft"), BUTTON("Input.TurnRight"), BUTTON("Input.AimUp"), BUTTON("Input.AimDown"),
    BUTTON("Input.Jump"), BUTTON("Input.JumpBack"), BUTTON("Input.Fire"),
    BUTTON("Input.FireUtil"), BUTTON("Input.Fuse"), BUTTON("Input.Bounce"),
    BUTTON("Input.Jetpack.Forward"), BUTTON("Input.Jetpack.Back"), BUTTON("Input.Jetpack.Left"), BUTTON("Input.Jetpack.Right"),
    {"Input.AutoAimLeft", false}, {"Input.AutoAimRight", false},
    {"Input.WormSelectCyclePressed", false}, {"Input.WormSelectAcceptPressed", false},
    {"Input.AimMouse", true}, {"Input.MoveX", true}, {"Input.MoveY", true}, {"Input.AimMoveX", true}, {"Input.AimMoveY", true},
    DOTTED("Fly.Yaw.Left"), DOTTED("Fly.Yaw.Right"), DOTTED("Fly.Pitch.Up"), DOTTED("Fly.Pitch.Down"),
    DOTTED("Fly.Roll.Left"), DOTTED("Fly.Roll.Right"),
    DOTTED("Girder.Move.Forward"), DOTTED("Girder.Move.Backward"), DOTTED("Girder.Move.Left"), DOTTED("Girder.Move.Right"),
    DOTTED("Girder.Raise"), DOTTED("Girder.Lower"), {"Girder.Place", false}, {"Girder.Cancel", false},
    ONOFF("NinjaRope.Shorten"), ONOFF("NinjaRope.Lengthen"), ONOFF("NinjaRope.SwingForward"), ONOFF("NinjaRope.SwingBackward"),
    ONOFF("NinjaRope.SwingLeft"), ONOFF("NinjaRope.SwingRight"), {"Rope.SwingX", true}, {"Rope.SwingY", true},
    {"Weapon.DelayedPanelChanged", false},   // the weapon panel's pick
};
#undef BUTTON
#undef DOTTED
#undef ONOFF
}  // namespace

const InputName* Inputs(size_t* n) {
    *n = sizeof kInputs / sizeof kInputs[0];
    return kInputs;
}

}  // namespace melange::teams::cpu
