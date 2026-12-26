#include "controls.h"

#include <algorithm>
#include <cmath>
#include <string>

#include "prompts.h"
#include "purge.h"
#include "ps2host/bindings.h"
#include "ps2host/host.h"
#include "ps2host/settings.h"

namespace layered {
namespace {

namespace b = ps2host::bindings;

constexpr int kStickCentre = 0x80;
constexpr u16 kDpad = b::Bit(b::kUp) | b::Bit(b::kDown) | b::Bit(b::kLeft) | b::Bit(b::kRight);
constexpr int kStickThreshold = 0x1C;   // (~22% of the travel, as Phobos and Deimos)
constexpr int kStickFull = 0x78;        // already full speed: worn sticks stop short of 0x7F

struct PadCapture {
    u16 held = 0;           // at the last pad read
    u16 since_step = 0;     // at any read since the last game step
    u64 frame = 0;
    u64 step_frame = 0;     // the last game step's
    bool dpad = false;      // held at the last step
    bool l1 = false;        // held, its extension still to come
    bool l1_used = false;   // ... or not: it purged
    u16 purge = 0;          // the action being purged
    int purge_steps = 0;    // left to hold it
    StickTravel travel;
};
PadCapture g_pads[2];

float TravelScale(float travel) {
    return std::clamp((travel - float(kStickThreshold)) / float(kStickFull - kStickThreshold), 0.0f, 1.0f);
}

/* `buttons` without the sticks': a turn, look or direction button moves at full speed. Both games act on a
   button for a few steps after its release, so a stick let go keeps its last travel, or the AC would speed
   up as it stops. */
void UpdateTravel(StickTravel& travel, u16 buttons, const u8 sticks[4], const ActionMasks& m) {
    const auto look = [buttons](float& scale, int mask, u8 axis) {
        const float stick = StickLookScale(axis);
        if (buttons & mask) scale = 1.0f;
        else if (stick > 0.0f) scale = stick;
    };
    look(travel.turn, m.turn_left | m.turn_right, sticks[0]);
    look(travel.look, m.look_up | m.look_down, sticks[1]);
    const StickMove move = StickMovement(sticks[2], sticks[3]);
    if (buttons & (m.forward | m.back | m.strafe_left | m.strafe_right)) travel.move = StickMove{};
    else if (move.scale > 0.0f) travel.move = move;
}

/* The D-pad both games add for the left stick before the AC's input (AC3 F_00257860,
   Silent Line F_0014A190), with their threshold. */
u16 LeftStickDpad(const u8 sticks[4]) {
    const int x = int(sticks[2]) - kStickCentre, y = int(sticks[3]) - kStickCentre;
    u16 out = 0;
    if (y < -0x40) out |= b::Bit(b::kUp);
    if (y > 0x40) out |= b::Bit(b::kDown);
    if (x < -0x40) out |= b::Bit(b::kLeft);
    if (x > 0x40) out |= b::Bit(b::kRight);
    return out;
}

/* Modern's L1: the extension, or with a D-pad press a purge. The extension waits for L1 to be let go, or
   every purge would use it first (both games take it as the button goes down, however long it is held).
   A purge is for good, so only a press of a single direction counts, once until the D-pad is let go;
   buttons still held from a menu do nothing. */
u16 ApplyL1(PadCapture& pad, u16 held, u16 controller, u16 out, const ActionMasks& m) {
    const u16 dpad = controller & kDpad;
    const u64 frame = ps2host::FrameNumber();
    const bool resumed = frame - pad.step_frame > 8u;
    if (resumed) pad.purge_steps = 0;
    if (controller & b::Bit(b::kL1)) {
        pad.l1_used = resumed || (pad.l1 && pad.l1_used);
        pad.l1 = true;
    }
    if (pad.l1 && dpad && !pad.dpad && !resumed && !pad.purge_steps) {
        pad.l1_used = true;
        pad.purge = dpad == b::Bit(b::kRight)  ? m.change_weapon
                    : dpad == b::Bit(b::kLeft) ? m.left_arm
                    : dpad == b::Bit(b::kDown) ? m.extension
                                               : u16(0);
        pad.purge_steps = pad.purge ? 2 : 0;
    }
    if (pad.l1 && !(held & b::Bit(b::kL1))) {
        if (!pad.l1_used) out |= m.extension;
        pad.l1 = false;
    }
    pad.dpad = dpad != 0;
    pad.step_frame = frame;
    if (!pad.purge_steps) return out;
    // The game purges as the action's button goes down: let go for the first step, as L2 or R1 may hold it.
    out = u16((out & ~(m.change_weapon | m.left_arm | m.extension)) | kPurgeShoulders);
    return --pad.purge_steps ? out : u16(out | pad.purge);
}

}  // namespace

ControllerLayout ActiveControllerLayout() {
    const std::string v = ps2host::Setting("controller_layout", "classic");
    if (v == "modern") return ControllerLayout::kModern;
    if (v == "classic_analog") return ControllerLayout::kClassicAnalog;
    return ControllerLayout::kClassic;
}

float StickLookScale(u8 axis) { return TravelScale(std::fabs(float(axis) - float(kStickCentre))); }

StickMove StickMovement(u8 axis_x, u8 axis_y) {
    const float x = float(axis_x) - float(kStickCentre), y = float(axis_y) - float(kStickCentre);
    const float travel = std::sqrt(x * x + y * y);
    StickMove move;
    move.scale = TravelScale(travel);
    if (move.scale > 0.0f) {
        move.x = -x / travel;
        move.z = y / travel;
    }
    return move;
}

u16 MapControllerSticks(const u8 sticks[4], const ActionMasks& m, bool invert_look_y) {
    const int rx = int(sticks[0]) - kStickCentre, ry = int(sticks[1]) - kStickCentre;
    const StickMove move = StickMovement(sticks[2], sticks[3]);
    constexpr float kOctant = 0.38268343f;  // sin(22.5 deg): the nearest of the games' 8 directions
    u16 out = 0;
    if (move.z < -kOctant) out |= m.forward;
    if (move.z > kOctant) out |= m.back;
    if (move.x > kOctant) out |= m.strafe_left;
    if (move.x < -kOctant) out |= m.strafe_right;
    if (rx < -kStickThreshold) out |= m.turn_left;
    if (rx > kStickThreshold) out |= m.turn_right;
    if (ry < -kStickThreshold) out |= invert_look_y ? m.look_down : m.look_up;
    if (ry > kStickThreshold) out |= invert_look_y ? m.look_up : m.look_down;
    return out;
}

// (all but L1 and the D-pad: ApplyL1)
u16 MapModernButtons(u16 pad, const ActionMasks& m) {
    const auto held = [pad](int input) { return (pad & b::Bit(input)) != 0; };
    u16 out = pad & u16(b::Bit(b::kStart) | b::Bit(b::kSelect));
    if (held(b::kR2)) out |= m.fire_weapon;
    if (held(b::kL2) || held(b::kTriangle)) out |= m.left_arm;
    if (held(b::kR1)) out |= m.change_weapon;
    if (held(b::kCross) || held(b::kCircle)) out |= m.boost;
    if (held(b::kL3)) out |= m.over_boost;
    if (held(b::kR3)) out |= u16(m.look_up | m.look_down);     // centres the camera
    return out;
}

u16 ApplyControllerLayout(u32 port, u16 buttons, const u8 sticks[4], const ActionMasks& masks,
                          StickTravel* travel) {
    PadCapture& pad = g_pads[port];
    // (no recent read: the controller was unplugged)
    const u16 held = ps2host::FrameNumber() - pad.frame <= 2u ? pad.held : u16(0);
    // `buttons` may be from an older read than `held`: every read since the last step counts as the
    // controller's, or a button let go in between would reach the game as its Classic action.
    const u16 controller = pad.since_step | held;
    pad.since_step = held;

    const ControllerLayout layout = ActiveControllerLayout();
    if (layout == ControllerLayout::kClassic) {
        *travel = pad.travel = StickTravel{};
        return buttons;
    }
    const u16 dpad = LeftStickDpad(sticks);
    const u16 moves = MapControllerSticks(sticks, masks, ps2host::SettingOn("invert_look_y", false));
    const bool modern = layout == ControllerLayout::kModern;
    const u16 out = modern ? u16((buttons & ~(controller | dpad)) | MapModernButtons(held, masks))
                           : u16(buttons & ~(dpad & ~held));
    UpdateTravel(pad.travel, out, sticks, masks);
    *travel = pad.travel;
    return modern ? ApplyL1(pad, held, controller, u16(out | moves), masks) : u16(out | moves);
}

void LayoutControllerFilter(ps2host::HostPadState* pad) {
    NotifyControllerActivity(*pad);
    if (pad->port >= 2u) return;
    PadCapture& slot = g_pads[pad->port];
    const u64 frame = ps2host::FrameNumber();
    slot.held = slot.frame == frame ? u16(slot.held | pad->buttons) : pad->buttons;    // (several on one port)
    slot.since_step |= pad->buttons;
    slot.frame = frame;
}

void RegisterControllerLayouts() {
    ps2host::SetControllerFilter(&LayoutControllerFilter);      // (in place of the prompts', whose call it makes)
}

}  // namespace layered
