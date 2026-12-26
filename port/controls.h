/*
 * Layered: controller layouts for Armored Core 3 and Silent Line (setting
 * "controller_layout"), from Phobos and Deimos:
 *   - Classic: the game's own controls, untouched.
 *   - Classic + Analog: every button as the in-game Key Assign has it, and
 *     twin sticks (left moves and strafes, right turns and looks), whose
 *     travel sets the speed.
 *   - Modern: Armored Core VI's TYPE A buttons and twin sticks, whatever Key
 *     Assign says; L1 + the D-pad purges parts.
 * They hold only while the player drives an AC (port/mouse_camera.cpp's
 * OnAcInputUpdate): menus keep the pad as it is.
 */

#ifndef LAYERED_CONTROLS_H
#define LAYERED_CONTROLS_H

#include "ps2host/run.h"
#include "ps2rt/types.h"

namespace layered {

/* The buttons the AC's live Key Assign table gives each action, in the table's order. */
struct ActionMasks {
    u16 forward = 0;        // action 0 (default Up)
    u16 back = 0;           // action 1 (default Down)
    u16 turn_left = 0;      // action 2 (default Left)
    u16 turn_right = 0;     // action 3 (default Right)
    u16 change_weapon = 0;  // action 4 (default Triangle)
    u16 boost = 0;          // action 5 (default Cross)
    u16 fire_weapon = 0;    // action 6 (default Square)
    u16 left_arm = 0;       // action 7 (default Circle: blade / left arm / event)
    u16 strafe_left = 0;    // action 8 (default L1)
    u16 strafe_right = 0;   // action 9 (default R1)
    u16 look_up = 0;        // action 10 (default L2)
    u16 look_down = 0;      // action 11 (default R2)
    u16 over_boost = 0;     // action 12 (default R3)
    u16 extension = 0;      // action 13 (default L3)
};

enum class ControllerLayout { kClassic, kClassicAnalog, kModern };
ControllerLayout ActiveControllerLayout();

/* Share of the game's top turn or look speed a right stick axis asks for: 0 inside the deadzone, 1 at
   full travel. */
float StickLookScale(u8 axis);

/* The left stick as a direction in the games' own axes, relative to where the AC faces (-z forward,
   +x left), and the share of the top speed asked for: 0 inside the deadzone, 1 at full travel. */
struct StickMove {
    float x = 0.0f;
    float z = 0.0f;
    float scale = 0.0f;
};
StickMove StickMovement(u8 axis_x, u8 axis_y);

/* What the sticks' travel asks of the AC, next to the buttons they hold. As it is here: the game's own. */
struct StickTravel {
    float turn = 1.0f;
    float look = 1.0f;
    StickMove move;
};

/* `sticks` as the DualShock 2 reports them: right X, Y, left X, Y (0x80 centred). */
u16 MapControllerSticks(const u8 sticks[4], const ActionMasks& masks, bool invert_look_y);
u16 MapModernButtons(u16 pad_buttons, const ActionMasks& masks);

/* One game step's buttons for the player on `port`, through the active layout, and the sticks' travel. */
u16 ApplyControllerLayout(u32 port, u16 buttons, const u8 sticks[4], const ActionMasks& masks,
                          StickTravel* travel);

/* The controller's buttons each pad read, before the keyboard's join them. */
void LayoutControllerFilter(ps2host::HostPadState* pad);
void RegisterControllerLayouts();

}  // namespace layered

#endif  // LAYERED_CONTROLS_H
