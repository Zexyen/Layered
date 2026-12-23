/*
 * Layered: native raw mouse camera & mouse weapon bindings (port/mouse_camera.h).
 */

#include "mouse_camera.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "prompts.h"
#include "purge.h"
#include "ps2host/bindings.h"
#include "ps2host/high_fps.h"
#include "ps2host/hud.h"
#include "ps2host/memory.h"
#include "ps2host/run.h"
#include "ps2host/settings.h"

namespace layered {
namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;
// At 100% sensitivity: ~0.143 deg/px (~2513 px per 360 deg, ~3.1 in at 800 DPI).
constexpr float kBaseMouseRadPerPx = 0.0025f;

constexpr float kDefaultPitchMin = -1.1781f;  // -3*pi/8 (-67.5 deg)
constexpr float kDefaultPitchMax = +1.1781f;  // +3*pi/8 (+67.5 deg)

constexpr int kMouseSensMin = 10;
constexpr int kMouseSensMax = 200;
constexpr int kMouseSensStep = 10;
constexpr int kMouseSensDefault = 100;

constexpr u16 kAcStateIdle = 0u;
constexpr u32 kPadStride = 0x24u;

MouseCameraConfig g_cfg{};
bool g_configured = false;
bool g_options_registered = false;

bool g_in_pause_menu = false;
bool g_in_map_screen = false;
bool g_seen_live_gameplay = false;
u64 g_last_live_gameplay_frame = 0;

bool g_mouse_captured = false;
bool g_was_focused = false;
int g_mouse_warmup_frames = 0;
u32 g_suppressed_mouse_buttons = 0;
MouseWheelState g_wheel_state{};
bool g_has_scripted_pos = false;
float g_last_scripted_x = 0.0f;
float g_last_scripted_y = 0.0f;

// Per-step state handed from OnAcInputUpdate to OnAcPitchUpdate on the same
// call stack for the local human AC.
bool g_live_local_active = false;
u32 g_live_local_ac_base = 0;
u32 g_live_local_cam_base = 0;
float g_frame_mouse_dx = 0.0f;
float g_frame_mouse_dy = 0.0f;

// Mouse angular delta applied on the most recent live step for the local AC.
// Both AC3 (F_001274B0) and Silent Line (F_002EDB20) project the targeting
// reticle (lock box) through the previous step's ViewProj matrix (slot
// which=1, matching the 1-frame-pipelined 3D framebuffer) while reading the
// current step's ac->yaw / ac->pitch. Subtracting the step's mouse delta keeps
// the reticle aligned with the displayed camera (zero judder) while leaving
// controller/keyboard turning untouched.
u32 g_step_mouse_ac_base = 0;
float g_step_mouse_dyaw = 0.0f;
float g_step_mouse_dpitch = 0.0f;

void ClearStepMouseDelta() {
    g_step_mouse_ac_base = 0;
    g_step_mouse_dyaw = 0.0f;
    g_step_mouse_dpitch = 0.0f;
}

bool MouseLogEnabled() {
    static const bool on = [] {
        const char* env = std::getenv("LAYERED_MOUSE_LOG");
        return env && env[0] != '\0' && std::strcmp(env, "0") != 0;
    }();
    return on;
}

float ReadF32(ps2host::Memory& mem, u32 addr) {
    const u32 bits = u32(mem.Read(addr, 4));
    float value = 0.0f;
    std::memcpy(&value, &bits, sizeof value);
    return value;
}

void WriteF32(ps2host::Memory& mem, u32 addr, float value) {
    u32 bits = 0;
    std::memcpy(&bits, &value, sizeof bits);
    mem.Write(addr, bits, 4);
}

u64 GameplayStepGraceFrames(u64 base_60hz_frames) {
    if (!ps2host::HighFpsActive()) return base_60hz_frames;
    if (ps2host::HighFpsUnlocked()) return std::max<u64>(base_60hz_frames, 32u);
    const double rate = ps2host::HighFpsRate();
    const u64 scale = rate > 60.0 ? u64(std::ceil(rate / 60.0)) : 1u;
    return std::max<u64>(base_60hz_frames, base_60hz_frames * scale + 2u);
}

bool InLiveGameplayNow(u64 frame) {
    return g_seen_live_gameplay && frame >= g_last_live_gameplay_frame &&
           (frame - g_last_live_gameplay_frame) <= GameplayStepGraceFrames(3u) && !g_in_pause_menu &&
           !g_in_map_screen;
}

void SyncMouseCapture(bool want_capture) {
    const bool focused = ps2host::WindowFocused();
    const bool allowed = want_capture && MouseLookEnabled() && focused && !ps2host::PcMenuOpen() &&
                         !ps2host::hud::EditorOn() && !g_in_pause_menu && !g_in_map_screen;
    if (allowed != g_mouse_captured) {
        g_mouse_captured = allowed;
        ps2host::SetMouseCaptured(allowed);
        if (MouseLogEnabled()) {
            std::fprintf(stderr, "[mouse] %s capture %s (frame=%llu)\n", g_cfg.game_tag,
                         allowed ? "on" : "off", (unsigned long long)ps2host::FrameNumber());
        }
        if (allowed) {
            // Discard two frames of mouse motion after entering relative mode
            // so SDL's warp-to-center event cannot whip the camera, and ignore
            // any mouse buttons already held until released.
            g_mouse_warmup_frames = 2;
            ps2host::HostMouseState drain{};
            if (ps2host::TakeHostMouse(&drain)) {
                g_suppressed_mouse_buttons = drain.held;
            }
        } else {
            g_mouse_warmup_frames = 0;
            g_suppressed_mouse_buttons = 0;
            g_frame_mouse_dx = 0.0f;
            g_frame_mouse_dy = 0.0f;
            g_wheel_state = MouseWheelState{};
            ClearStepMouseDelta();
        }
    } else if (allowed && !g_was_focused && focused) {
        g_mouse_warmup_frames = 2;
        ps2host::HostMouseState drain{};
        if (ps2host::TakeHostMouse(&drain)) {
            g_suppressed_mouse_buttons = drain.held;
        }
    }
    if (!g_mouse_captured && ps2host::WindowOpen()) {
        // Drain uncaptured window mouse deltas while in menus/pause/cutscenes
        // so no stale motion accumulates before gameplay resumes.
        ps2host::HostMouseState drain{};
        ps2host::TakeHostMouse(&drain);
    }
    g_was_focused = focused;
}

u16 ReadActionMaskOrFallback(ps2host::Memory& mem, u32 key_table, u32 action_index, int fallback_input) {
    const u16 assigned = u16(mem.Read(key_table + 2u * action_index, 2));
    const bool single_bit = assigned != 0u && (assigned & (assigned - 1u)) == 0u;
    return single_bit ? assigned : ps2host::bindings::Bit(fallback_input);
}

ActionMasks ReadActionMasks(ps2host::Memory& mem, u32 ac_base) {
    using namespace ps2host::bindings;
    const u32 table = ac_base + g_cfg.ac_key_table_off;
    ActionMasks m;
    m.forward = ReadActionMaskOrFallback(mem, table, 0u, kUp);
    m.back = ReadActionMaskOrFallback(mem, table, 1u, kDown);
    m.turn_left = ReadActionMaskOrFallback(mem, table, 2u, kLeft);
    m.turn_right = ReadActionMaskOrFallback(mem, table, 3u, kRight);
    m.change_weapon = ReadActionMaskOrFallback(mem, table, 4u, kTriangle);
    m.boost = ReadActionMaskOrFallback(mem, table, 5u, kCross);
    m.fire_weapon = ReadActionMaskOrFallback(mem, table, 6u, kSquare);
    m.left_arm = ReadActionMaskOrFallback(mem, table, 7u, kCircle);
    m.strafe_left = ReadActionMaskOrFallback(mem, table, 8u, kL1);
    m.strafe_right = ReadActionMaskOrFallback(mem, table, 9u, kR1);
    m.look_up = ReadActionMaskOrFallback(mem, table, 10u, kL2);
    m.look_down = ReadActionMaskOrFallback(mem, table, 11u, kR2);
    m.over_boost = ReadActionMaskOrFallback(mem, table, 12u, kR3);
    m.extension = ReadActionMaskOrFallback(mem, table, 13u, kL3);
    return m;
}

u32 ReadLocalPlayerIndex(ps2host::Memory& mem) {
    const u32 addr = g_cfg.game_state_base + g_cfg.gs_local_player_off;
    if (g_cfg.gs_local_player_bytes == 1u) {
        const s8 v = s8(mem.Read(addr, 1));
        return v >= 0 ? u32(v) : 0u;
    }
    const s16 v = s16(mem.Read(addr, 2));
    return v >= 0 ? u32(v) : 0u;
}

}  // namespace

float WrapAnglePi(float angle) {
    if (!std::isfinite(angle)) return 0.0f;
    while (angle > kPi) angle -= kTwoPi;
    while (angle <= -kPi) angle += kTwoPi;
    return angle;
}

float MouseRadiansPerPixel(int sensitivity_percent) {
    const int clamped = std::clamp(sensitivity_percent, kMouseSensMin, kMouseSensMax);
    return kBaseMouseRadPerPx * (float(clamped) / 100.0f);
}

MouseCameraDelta ApplyMouseLookDelta(float yaw, float pitch, float pitch_min, float pitch_max, float dx, float dy,
                                     float rad_per_px, bool invert_y) {
    MouseCameraDelta out;
    const float dyaw = dx * rad_per_px;
    const float raw_dpitch = (invert_y ? dy : -dy) * rad_per_px;
    const float new_yaw = WrapAnglePi(yaw + dyaw);
    const float new_pitch = std::clamp(pitch + raw_dpitch, pitch_min, pitch_max);
    out.yaw = new_yaw;
    out.pitch = new_pitch;
    out.dyaw = dyaw;
    out.dpitch = new_pitch - pitch;
    return out;
}

void RotateCameraOrbitPoint(float point[3], const float pivot[3], float dyaw, float dpitch) {
    float vx = point[0] - pivot[0];
    float vy = point[1] - pivot[1];
    float vz = point[2] - pivot[2];

    const float rh = std::sqrt(vx * vx + vz * vz);
    if (rh < 1e-3f) return;

    if (dyaw != 0.0f) {
        const float cy = std::cos(dyaw);
        const float sy = std::sin(dyaw);
        const float rx = vx * cy + vz * sy;
        const float rz = -vx * sy + vz * cy;
        vx = rx;
        vz = rz;
    }

    if (dpitch != 0.0f) {
        const float cp = std::cos(dpitch);
        const float sp = std::sin(dpitch);
        const float rh_new = rh * cp - vy * sp;
        const float vy_new = rh * sp + vy * cp;
        if (rh_new > 1e-3f) {
            const float scale = rh_new / rh;
            vx *= scale;
            vz *= scale;
            vy = vy_new;
        }
    }

    point[0] = pivot[0] + vx;
    point[1] = pivot[1] + vy;
    point[2] = pivot[2] + vz;
}

bool ShouldResetIdleTimer(u16 ac_state) { return ac_state == kAcStateIdle; }

u16 MapMouseButtons(u32 effective_buttons, float wheel, MouseWheelState& wheel_state, const ActionMasks& masks) {
    u16 out = 0;
    if (effective_buttons & 1u) out |= masks.fire_weapon;                    // LMB: Fire Weapon
    if (effective_buttons & 4u) out |= masks.left_arm;                       // RMB: Left Arm / Blade / Event
    if (effective_buttons & 2u) out |= u16(masks.look_up | masks.look_down); // MMB: Center Camera

    // Mouse wheel: swap weapons (pulse 1 frame on, 1 frame off for rising edge).
    if (wheel != 0.0f) {
        wheel_state.accum += wheel;
        while (wheel_state.accum >= 0.5f) {
            wheel_state.accum -= 1.0f;
            wheel_state.queued_pulses = std::min(wheel_state.queued_pulses + 1, 2);
        }
        while (wheel_state.accum <= -0.5f) {
            wheel_state.accum += 1.0f;
            wheel_state.queued_pulses = std::min(wheel_state.queued_pulses + 1, 2);
        }
    }
    if (!wheel_state.pulsed_last_frame && wheel_state.queued_pulses > 0) {
        out |= masks.change_weapon;
        --wheel_state.queued_pulses;
        wheel_state.pulsed_last_frame = true;
    } else {
        wheel_state.pulsed_last_frame = false;
    }

    return out;
}

bool MouseLookEnabled() { return ps2host::SettingOn("mouse_look", true); }
bool InvertMouseYEnabled() { return ps2host::SettingOn("invert_mouse_y", false); }

int MouseSensitivityPercent() {
    const std::string raw = ps2host::Setting("mouse_sensitivity", std::to_string(kMouseSensDefault));
    char* end = nullptr;
    const long parsed = std::strtol(raw.c_str(), &end, 10);
    if (!end || *end != '\0') return kMouseSensDefault;
    const int clamped = std::clamp(int(parsed), kMouseSensMin, kMouseSensMax);
    return kMouseSensMin + ((clamped - kMouseSensMin + kMouseSensStep / 2) / kMouseSensStep) * kMouseSensStep;
}

void ReleaseMouseCapture() { SyncMouseCapture(false); }

void MouseCameraFrameTick() {
    if (!g_configured) return;
    const u64 frame = ps2host::FrameNumber();
    if (!InLiveGameplayNow(frame) || ps2host::PcMenuOpen() || ps2host::hud::EditorOn()) {
        SyncMouseCapture(false);
    }
}

void ConfigureMouseCamera(const MouseCameraConfig& config) {
    g_cfg = config;
    g_configured = true;
    g_in_pause_menu = false;
    g_in_map_screen = false;
    g_seen_live_gameplay = false;
    g_last_live_gameplay_frame = 0;
    g_mouse_captured = false;
    g_was_focused = false;
    g_mouse_warmup_frames = 0;
    g_suppressed_mouse_buttons = 0;
    g_wheel_state = MouseWheelState{};
    g_has_scripted_pos = false;
    g_live_local_active = false;
    g_frame_mouse_dx = 0.0f;
    g_frame_mouse_dy = 0.0f;
    ClearStepMouseDelta();

    if (!g_options_registered) {
        g_options_registered = true;

        ps2host::PortOption mouse_look;
        mouse_look.page = "CONTROLS";
        mouse_look.name = "MOUSE CAMERA";
        mouse_look.help =
            "Native raw mouse camera in missions and the arena: moves AC yaw and pitch directly, LMB fire, "
            "RMB left arm/blade/event, Wheel swap weapon, MMB center camera. Releases cursor in menus and pause.";
        mouse_look.values = {"OFF", "ON"};
        mouse_look.now = [] { return MouseLookEnabled() ? 1 : 0; };
        mouse_look.set = [](int i) {
            ps2host::SetSettingOn("mouse_look", i == 1);
            if (i == 0) SyncMouseCapture(false);
        };

        ps2host::PortOption mouse_sens;
        mouse_sens.page = "CONTROLS";
        mouse_sens.name = "MOUSE SENSITIVITY";
        mouse_sens.help = "Native mouse camera speed (10% to 200%).";
        for (int pct = kMouseSensMin; pct <= kMouseSensMax; pct += kMouseSensStep) {
            mouse_sens.values.push_back(std::to_string(pct) + "%");
        }
        mouse_sens.now = [] { return (MouseSensitivityPercent() - kMouseSensMin) / kMouseSensStep; };
        mouse_sens.set = [](int i) {
            const int pct = std::clamp(kMouseSensMin + i * kMouseSensStep, kMouseSensMin, kMouseSensMax);
            ps2host::SetSetting("mouse_sensitivity", std::to_string(pct));
        };

        ps2host::PortOption invert_mouse_y;
        invert_mouse_y.page = "CONTROLS";
        invert_mouse_y.name = "INVERT MOUSE Y";
        invert_mouse_y.help = "Native mouse camera: invert vertical look (moving mouse up looks down).";
        invert_mouse_y.values = {"OFF", "ON"};
        invert_mouse_y.now = [] { return InvertMouseYEnabled() ? 1 : 0; };
        invert_mouse_y.set = [](int i) { ps2host::SetSettingOn("invert_mouse_y", i == 1); };

        ps2host::AddPortOptions({mouse_look, mouse_sens, invert_mouse_y});
    }
}

void OnPauseMenu(lifted::Context& c, void (*orig)(lifted::Context&)) {
    g_in_pause_menu = true;
    ClearStepMouseDelta();
    SyncMouseCapture(false);
    orig(c);
    g_in_pause_menu = false;
}

void OnMapScreen(lifted::Context& c, void (*orig)(lifted::Context&)) {
    g_in_map_screen = true;
    ClearStepMouseDelta();
    SyncMouseCapture(false);
    orig(c);
    g_in_map_screen = false;
}

void OnAcInputUpdate(lifted::Context& c, void (*orig)(lifted::Context&)) {
    if (!g_configured) {
        orig(c);
        return;
    }

    const u32 player = u32(c.r[4]);
    const u32 ra = u32(c.r[31]);
    if (ra != g_cfg.ra_live_input) {
        orig(c);
        return;
    }

    ps2host::Memory& mem = ps2host::GuestMemory();
    const u64 frame = ps2host::FrameNumber();
    const u32 gs = g_cfg.game_state_base;
    const s32 human_count = g_cfg.human_count_addr ? s32(mem.Read(g_cfg.human_count_addr, 4)) : 1;
    const s8 link_players = s8(mem.Read(gs + g_cfg.gs_link_players_off, 1));
    const s8 input_clear = s8(mem.Read(gs + g_cfg.gs_input_clear_off, 1));
    const s8 input_locked = s8(mem.Read(gs + g_cfg.gs_input_locked_off, 1));
    const u8 loading = u8(mem.Read(gs + g_cfg.gs_loading_off, 1));
    const s8 pause = s8(mem.Read(gs + g_cfg.gs_pause_off, 1));
    const u8 game_mode = u8(mem.Read(gs + g_cfg.gs_game_mode_off, 1));
    const bool is_replay = g_cfg.gs_replay_off != 0u && s8(mem.Read(gs + g_cfg.gs_replay_off, 1)) != 0;
    const bool is_ilink = link_players >= 2 && (game_mode == 4u || game_mode == 5u);

    const u32 ac_base = g_cfg.ac_array_base + player * g_cfg.ac_stride;
    const s32 ac_ap = s32(mem.Read(ac_base + g_cfg.ac_ap_off, 4));
    const u32 cam_base = g_cfg.cam_array_base + player * g_cfg.cam_stride;
    const u8 cam_mode = u8(mem.Read(cam_base + g_cfg.cam_mode_off, 1));

    const bool human = !is_ilink && !is_replay && s32(player) < human_count;
    const bool playing = human && input_clear == 0 && input_locked == 0 && loading == 0 && pause == 0;
    const bool controllable = playing && ac_ap > 0 && cam_mode <= 1u;

    // The controller layout, for either split screen player (each on their own port).
    const u32 pad = g_cfg.pad_base + player * kPadStride;
    if (playing && player < 2u && !ps2host::PcMenuOpen() && !ps2host::hud::EditorOn() && mem.Read(pad, 1) == 0u &&
        (mem.Read(pad + 1u, 1) & 0xF0u) == 0x70u) {
        u8 sticks[4];
        for (u32 i = 0; i < 4u; ++i) sticks[i] = u8(mem.Read(pad + 4u + i, 1));
        const u16 before = u16(c.r[5]);
        // (Modern takes the controller's buttons out: a purge key's combo, player 1's, stays whole)
        const u16 purge = player == 0u ? u16(before & PurgeKeyButtons()) : u16(0);
        const u16 after = ApplyControllerLayout(player, before, sticks, ReadActionMasks(mem, ac_base)) | purge;
        if (after != before) {
            c.r[5] = after;
            // The caller's s0 is this player's entry in its buttons array, which it records next for the
            // replay: a replay plays them back without the layout.
            mem.Write(u32(c.r[16]), after, 2);
        }
    }

    if (player != ReadLocalPlayerIndex(mem)) {
        orig(c);
        return;
    }

    ClearStepMouseDelta();

    if (controllable && !ps2host::PcMenuOpen() && !ps2host::hud::EditorOn()) {
        g_last_live_gameplay_frame = frame;
        g_seen_live_gameplay = true;
        SyncMouseCapture(true);
    } else {
        g_seen_live_gameplay = false;
        SyncMouseCapture(false);
    }

    if (!controllable || !MouseLookEnabled() || ps2host::PcMenuOpen() || ps2host::hud::EditorOn()) {
        orig(c);
        return;
    }

    u16 buttons = u16(c.r[5]);
    bool live_active = false;
    g_frame_mouse_dx = 0.0f;
    g_frame_mouse_dy = 0.0f;

    // Live windowed capture OR headless scripted --mouse input.
    const bool allow_scripted_headless = !ps2host::WindowOpen();
    if (g_mouse_captured || allow_scripted_headless) {
        ps2host::HostMouseState mouse{};
        if (ps2host::TakeHostMouse(&mouse)) {
            g_suppressed_mouse_buttons &= mouse.held;
            const u32 effective_buttons = (mouse.held & ~g_suppressed_mouse_buttons) | mouse.pressed;
            if (g_mouse_captured && g_mouse_warmup_frames > 0) {
                --g_mouse_warmup_frames;
            } else {
                g_frame_mouse_dx = mouse.dx;
                g_frame_mouse_dy = mouse.dy;
                if (allow_scripted_headless && mouse.over && mouse.dx == 0.0f && mouse.dy == 0.0f) {
                    if (g_has_scripted_pos && mouse.moved) {
                        g_frame_mouse_dx = (mouse.x - g_last_scripted_x) * 640.0f;
                        g_frame_mouse_dy = (mouse.y - g_last_scripted_y) * 448.0f;
                    }
                    g_last_scripted_x = mouse.x;
                    g_last_scripted_y = mouse.y;
                    g_has_scripted_pos = true;
                }
                if (effective_buttons != 0u || mouse.wheel != 0.0f || std::fabs(g_frame_mouse_dx) > 1.0f ||
                    std::fabs(g_frame_mouse_dy) > 1.0f) {
                    NotifyKeyboardMouseActivity();
                }
                const ActionMasks masks = ReadActionMasks(mem, ac_base);
                const u16 mouse_btns = MapMouseButtons(effective_buttons, mouse.wheel, g_wheel_state, masks);
                buttons |= mouse_btns;
                if (MouseLogEnabled() && (mouse_btns != 0u || g_frame_mouse_dx != 0.0f || g_frame_mouse_dy != 0.0f)) {
                    std::fprintf(stderr, "[mouse] %s frame=%llu dx=%.1f dy=%.1f btns=0x%04X wheel=%.1f\n",
                                 g_cfg.game_tag, (unsigned long long)frame, g_frame_mouse_dx, g_frame_mouse_dy,
                                 unsigned(mouse_btns), mouse.wheel);
                }
            }
            live_active = true;
        }
    }

    c.r[5] = u64(buttons);
    g_live_local_active = live_active;
    g_live_local_ac_base = ac_base;
    g_live_local_cam_base = cam_base;
    orig(c);
    g_live_local_active = false;
    g_frame_mouse_dx = 0.0f;
    g_frame_mouse_dy = 0.0f;
}

void OnAcPitchUpdate(lifted::Context& c, void (*orig)(lifted::Context&)) {
    const u32 ac_base = u32(c.r[4]);
    orig(c);

    if (!g_configured || !g_live_local_active || ac_base != g_live_local_ac_base) return;
    if (g_frame_mouse_dx == 0.0f && g_frame_mouse_dy == 0.0f) return;

    ps2host::Memory& mem = ps2host::GuestMemory();
    float pitch_min = ReadF32(mem, g_cfg.pitch_constants_addr + 0x10u);
    float pitch_max = ReadF32(mem, g_cfg.pitch_constants_addr + 0x14u);
    if (!(pitch_min < 0.0f && pitch_max > 0.0f && pitch_min >= -kPi && pitch_max <= kPi)) {
        pitch_min = kDefaultPitchMin;
        pitch_max = kDefaultPitchMax;
    }

    const float old_yaw = ReadF32(mem, ac_base + g_cfg.ac_yaw_off);
    const float old_pitch = ReadF32(mem, ac_base + g_cfg.ac_pitch_off);
    const float rad_per_px = MouseRadiansPerPixel(MouseSensitivityPercent());
    const MouseCameraDelta delta = ApplyMouseLookDelta(old_yaw, old_pitch, pitch_min, pitch_max, g_frame_mouse_dx,
                                                       g_frame_mouse_dy, rad_per_px, InvertMouseYEnabled());

    if (delta.dyaw != 0.0f) {
        WriteF32(mem, ac_base + g_cfg.ac_yaw_off, delta.yaw);
        WriteF32(mem, ac_base + g_cfg.ac_yaw_vel_off, 0.0f);
    }
    if (delta.dpitch != 0.0f) {
        WriteF32(mem, ac_base + g_cfg.ac_pitch_off, delta.pitch);
        WriteF32(mem, ac_base + g_cfg.ac_pitch_vel_off, 0.0f);
        mem.Write(ac_base + g_cfg.ac_pitch_lock_off, 0u, 4);
    }
    if (delta.dyaw != 0.0f || delta.dpitch != 0.0f) {
        g_step_mouse_ac_base = ac_base;
        g_step_mouse_dyaw = delta.dyaw;
        g_step_mouse_dpitch = delta.dpitch;

        const u16 ac_state = u16(mem.Read(ac_base + g_cfg.ac_state_off, 2));
        if (g_cfg.ac_idle_timer_off != 0u && ShouldResetIdleTimer(ac_state)) {
            mem.Write(ac_base + g_cfg.ac_idle_timer_off, 0u, 4);
        }
        if (MouseLogEnabled()) {
            std::fprintf(stderr, "[mouse] %s look yaw=%.4f->%.4f pitch=%.4f->%.4f\n", g_cfg.game_tag, old_yaw,
                         delta.yaw, old_pitch, delta.pitch);
        }

        // Keep 3rd-person camera (mode 0) angularly locked to raw mouse
        // movement while preserving translational follow weight & wall raycast.
        const u32 cam_base = g_live_local_cam_base;
        const u8 cam_mode = u8(mem.Read(cam_base + g_cfg.cam_mode_off, 1));
        const u32 cam_frames = u32(mem.Read(cam_base + g_cfg.cam_frames_off, 4));
        if (cam_mode == 0u && cam_frames > 0u) {
            const float ac_cam_y = ReadF32(mem, ac_base + g_cfg.ac_cam_y_off);
            const float pivot[3] = {
                ReadF32(mem, ac_base + g_cfg.ac_pos_off + 0x0u),
                ReadF32(mem, ac_base + g_cfg.ac_pos_off + 0x4u) - ac_cam_y,
                ReadF32(mem, ac_base + g_cfg.ac_pos_off + 0x8u),
            };
            const float height_off = ReadF32(mem, cam_base + g_cfg.cam_height_off);
            const float eye_pivot[3] = {pivot[0], pivot[1] - height_off, pivot[2]};

            float prev_eye[3] = {
                ReadF32(mem, cam_base + g_cfg.cam_prev_eye_off + 0x0u),
                ReadF32(mem, cam_base + g_cfg.cam_prev_eye_off + 0x4u),
                ReadF32(mem, cam_base + g_cfg.cam_prev_eye_off + 0x8u),
            };
            RotateCameraOrbitPoint(prev_eye, eye_pivot, delta.dyaw, delta.dpitch);
            WriteF32(mem, cam_base + g_cfg.cam_prev_eye_off + 0x0u, prev_eye[0]);
            WriteF32(mem, cam_base + g_cfg.cam_prev_eye_off + 0x4u, prev_eye[1]);
            WriteF32(mem, cam_base + g_cfg.cam_prev_eye_off + 0x8u, prev_eye[2]);

            float prev_target[3] = {
                ReadF32(mem, cam_base + g_cfg.cam_prev_target_off + 0x0u),
                ReadF32(mem, cam_base + g_cfg.cam_prev_target_off + 0x4u),
                ReadF32(mem, cam_base + g_cfg.cam_prev_target_off + 0x8u),
            };
            RotateCameraOrbitPoint(prev_target, pivot, delta.dyaw, -delta.dpitch);
            WriteF32(mem, cam_base + g_cfg.cam_prev_target_off + 0x0u, prev_target[0]);
            WriteF32(mem, cam_base + g_cfg.cam_prev_target_off + 0x4u, prev_target[1]);
            WriteF32(mem, cam_base + g_cfg.cam_prev_target_off + 0x8u, prev_target[2]);
        }
    }
}

void OnReticleDraw(lifted::Context& c, void (*orig)(lifted::Context&)) {
    if (!g_configured || g_cfg.ac_fcs_off == 0u ||
        (g_step_mouse_dyaw == 0.0f && g_step_mouse_dpitch == 0.0f)) {
        orig(c);
        return;
    }

    const u32 fcs_addr = u32(c.r[4]);
    if (fcs_addr != g_step_mouse_ac_base + g_cfg.ac_fcs_off) {
        orig(c);
        return;
    }

    float pitch = 0.0f;
    float yaw_plus_pi = 0.0f;
    std::memcpy(&pitch, &c.f[12], sizeof pitch);
    std::memcpy(&yaw_plus_pi, &c.f[13], sizeof yaw_plus_pi);

    const float aligned_pitch = pitch - g_step_mouse_dpitch;
    const float aligned_yaw = WrapAnglePi(yaw_plus_pi - g_step_mouse_dyaw);

    u32 pitch_bits = 0;
    u32 yaw_bits = 0;
    std::memcpy(&pitch_bits, &aligned_pitch, sizeof pitch_bits);
    std::memcpy(&yaw_bits, &aligned_yaw, sizeof yaw_bits);
    c.f[12] = pitch_bits;
    c.f[13] = yaw_bits;
    orig(c);
}

}  // namespace layered
