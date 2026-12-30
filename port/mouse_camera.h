/*
 * Layered: native raw mouse camera & mouse weapon bindings for Armored Core 3
 * (SLUS_204.35) and Silent Line: Armored Core (SLUS_206.44).
 *
 * Both games share the same AC/camera simulation structure:
 *   - Live AC input enters AcInputUpdate(player, buttons) from one live call
 *     site (separate from replay playback).
 *   - Digital vertical look runs inside AcPitchUpdate(ac), updating pitch
 *     (+0x30), pitch velocity (+0x40), and center-camera lockout (+0x24).
 *   - Movement, turning (+0x64 yaw, +0xA8 yaw velocity), and weapon aiming run
 *     next, followed by the camera update (mode 0 = 3rd-person with prev_eye
 *     at +0x10 and prev_target at +0x30; mode 1 = 1st-person direct aim).
 *
 * Raw relative mouse deltas (dx, dy) are applied directly to ac->yaw and
 * ac->pitch right after AcPitchUpdate, and mode-0 camera prev_eye / prev_target
 * are rotated around the AC camera pivot so translational smoothing and wall
 * raycast stay intact with zero angular lag.
 *
 * With "mouse free camera" on, the mouse only moves the camera: how far it leads
 * the AC is kept here and added to the angles the camera update reads. The AC
 * follows through the game's own turn states, at the acceleration and top speed
 * they give its turn function, and in pitch at the speeds of its digital look.
 */

#ifndef LAYERED_MOUSE_CAMERA_H
#define LAYERED_MOUSE_CAMERA_H

#include <array>

#include "controls.h"
#include "ps2host/host.h"
#include "ps2rt/types.h"

namespace layered {

/* Per-game guest memory layout for native mouse camera support. */
struct MouseCameraConfig {
    const char* game_tag = "";

    // Live-player return address into AcInputUpdate (excludes replay playback).
    u32 ra_live_input = 0;

    // AC struct array & offsets.
    u32 ac_array_base = 0;
    u32 ac_stride = 0;
    u32 ac_ap_off = 0x04u;
    u32 ac_state_off = 0x0Cu;
    u32 ac_pitch_lock_off = 0x24u;
    u32 ac_pitch_off = 0x30u;
    u32 ac_pitch_vel_off = 0x40u;
    u32 ac_pos_off = 0x50u;
    u32 ac_yaw_off = 0x64u;
    u32 ac_yaw_vel_off = 0xA8u;
    u32 ac_fcs_off = 0;              // AC -> FCS struct (0x100 AC3, 0xC0 SL)
    u32 ac_key_table_off = 0;
    u32 ac_cam_y_off = 0;
    u32 ac_idle_timer_off = 0;

    // Pitch constants (+0x04 = acceleration, +0x0C = top speed, +0x10 = min, +0x14 = max, in radians).
    u32 pitch_constants_addr = 0;

    // Camera array & offsets (stride 0x100).
    u32 cam_array_base = 0;
    u32 cam_stride = 0x100u;
    u32 cam_mode_off = 0x00u;
    u32 cam_player_off = 0x02u;
    u32 cam_frames_off = 0x08u;
    u32 cam_prev_eye_off = 0x10u;
    u32 cam_prev_target_off = 0x30u;
    u32 cam_height_off = 0x64u;

    // Game state flags & player-count globals.
    u32 game_state_base = 0;
    u32 gs_link_players_off = 0x08u;
    u32 gs_input_clear_off = 0x0Au;
    u32 gs_input_locked_off = 0x0Bu;
    u32 gs_loading_off = 0;
    u32 gs_game_mode_off = 0;
    u32 gs_pause_off = 0;
    u32 gs_local_player_off = 0x28u;
    u32 gs_local_player_bytes = 2u;  // 2 in AC3 (s16), 1 in Silent Line (s8)
    u32 gs_replay_off = 0;           // 0 if replay is tracked only by call site
    u32 human_count_addr = 0;        // *(gp - ...) number of human ACs

    // Return addresses into the AC movement function from walking (biped, reverse joint) and from the
    // 8-direction mover (every other leg type, boosting, airborne). Its other callers push the AC around.
    std::array<u32, 3> ra_ac_move{};

    // Return addresses into the aim point function from the code that poses the arms. Its other callers aim shots.
    std::array<u32, 4> ra_arm_aim{};

    // The pads as the game last read them, 0x24 bytes a port (+0 status, 0 = ok;
    // +1 mode, 0x7X = DualShock 2; +4 the sticks).
    u32 pad_base = 0;
};

/* Result of applying raw mouse pixel deltas (dx, dy) to AC yaw & pitch. */
struct MouseCameraDelta {
    float yaw = 0.0f;
    float pitch = 0.0f;
    float dyaw = 0.0f;
    float dpitch = 0.0f;
};

/* Tracks mouse wheel notches and pulses Change Weapon with a 1-frame gap so
   the rising-edge button detector registers consecutive scroll steps. */
struct MouseWheelState {
    float accum = 0.0f;
    int queued_pulses = 0;
    bool pulsed_last_frame = false;
};

/* Wraps an angle in radians into (-pi, +pi]. */
float WrapAnglePi(float angle);

/* Converts mouse_sensitivity setting (10..200 percent) into radians/pixel. */
float MouseRadiansPerPixel(int sensitivity_percent);

/* Applies raw relative mouse deltas (dx, dy) directly to AC yaw & pitch. */
MouseCameraDelta ApplyMouseLookDelta(float yaw, float pitch, float pitch_min, float pitch_max, float dx, float dy,
                                     float rad_per_px, bool invert_y);

/* One step of an AC turning by `lead` radians from speed `vel` (updated), within
   its acceleration and top speed, without overshooting. */
float FollowStep(float lead, float& vel, float accel, float top);

/* Rotates a 3D point around `pivot` by horizontal `dyaw` and elevation
   `dpitch` (in world coordinates where Y points down). Pass `+dpitch` for
   prev_eye (offset along -dir, where +Y is down) and `-dpitch` for prev_target
   (offset along +dir, where -Y is up). */
void RotateCameraOrbitPoint(float point[3], const float pivot[3], float dyaw, float dpitch);

/* Only safe to reset the 30 s idle timer while standing idle (state 0). */
bool ShouldResetIdleTimer(u16 ac_state);

/* Maps mouse buttons and wheel notches into active-high PS2 button masks:
   LMB = fire weapon, RMB = left arm / blade / event, MMB = center camera,
   Wheel = change weapon. */
u16 MapMouseButtons(u32 effective_buttons, float wheel, MouseWheelState& wheel_state,
                    const ActionMasks& masks);

/* Live PC settings accessors (pc_settings.ini). */
bool MouseLookEnabled();
bool MouseFreeCameraEnabled();
int MouseSensitivityPercent();
bool InvertMouseYEnabled();

/* Immediately release relative mouse capture (e.g. F9 settings panel opened or
   mouse_look disabled). */
void ReleaseMouseCapture();

/* Called once per VBlank from the pad hook to release mouse capture outside
   live gameplay, during F9/F10 overlays, or on focus loss. */
void MouseCameraFrameTick();

/* Configure the active game's layout and register PC menu port options. */
void ConfigureMouseCamera(const MouseCameraConfig& config);

/* Guest hook entry points invoked by the per-game overrides. */
void OnAcInputUpdate(lifted::Context& c, void (*orig)(lifted::Context&));
void OnAcPitchUpdate(lifted::Context& c, void (*orig)(lifted::Context&));
/* The turn function, f(ac, f12 = acceleration, f13 = top speed), and the camera update, f(camera, ...). */
void OnAcTurnUpdate(lifted::Context& c, void (*orig)(lifted::Context&));
/* The movement function, f(ac, r5 = acceleration in world space, f12 = top speed). */
void OnAcMoveUpdate(lifted::Context& c, void (*orig)(lifted::Context&));
void OnCameraUpdate(lifted::Context& c, void (*orig)(lifted::Context&));
void OnReticleDraw(lifted::Context& c, void (*orig)(lifted::Context&));
/* The aim point function, f(out point, ac). */
void OnAimPoint(lifted::Context& c, void (*orig)(lifted::Context&));
void OnPauseMenu(lifted::Context& c, void (*orig)(lifted::Context&));
void OnMapScreen(lifted::Context& c, void (*orig)(lifted::Context&));

}  // namespace layered

#endif  // LAYERED_MOUSE_CAMERA_H
