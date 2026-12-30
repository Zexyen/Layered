/*
 * Unit tests for port/mouse_camera.cpp (native raw mouse camera, 3rd-person
 * orbit rotation, mouse weapon bindings, and capture lifecycle for AC3 & SL)
 * and port/controls.cpp (controller layouts).
 *
 * Build & run:
 *   cmake --build <dir> --target layered_mouse_tests && <dir>/layered_mouse_tests
 */

#include "mouse_camera.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "prompts.h"
#include "ps2host/bindings.h"
#include "ps2host/high_fps.h"
#include "ps2host/hud.h"
#include "ps2host/memory.h"
#include "ps2host/run.h"
#include "ps2host/settings.h"

namespace {

int g_failures = 0;

#define CHECK(cond)                                                                             \
    do {                                                                                        \
        if (!(cond)) {                                                                          \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                \
            ++g_failures;                                                                       \
        }                                                                                       \
    } while (0)

#define CHECK_NEAR(a, b, eps)                                                                   \
    do {                                                                                        \
        const float _a = (a), _b = (b);                                                         \
        if (!(std::fabs(_a - _b) <= (eps))) {                                                   \
            std::fprintf(stderr, "FAIL %s:%d: |%.6f - %.6f| > %.6f\n", __FILE__, __LINE__, _a,  \
                         _b, float(eps));                                                       \
            ++g_failures;                                                                       \
        }                                                                                       \
    } while (0)

// Mock ps2host state.
std::map<std::string, std::string> g_settings;
std::vector<ps2host::PortOption> g_port_options;
ps2host::Memory* g_mem = nullptr;
u64 g_frame = 100;
bool g_window_open = true;
bool g_window_focused = true;
bool g_pc_menu_open = false;
bool g_hud_editor_on = false;
bool g_high_fps_active = false;
bool g_high_fps_unlocked = false;
double g_high_fps_rate = 60.0;
bool g_mouse_captured = false;
bool g_mouse_available = true;
ps2host::HostMouseState g_mouse{};
int g_kbm_activity_count = 0;
u16 g_purge_buttons = 0;

void ResetMockState() {
    g_settings.clear();
    g_frame = 100;
    g_window_open = true;
    g_window_focused = true;
    g_pc_menu_open = false;
    g_hud_editor_on = false;
    g_high_fps_active = false;
    g_high_fps_unlocked = false;
    g_high_fps_rate = 60.0;
    g_mouse_captured = false;
    g_mouse_available = true;
    g_mouse = ps2host::HostMouseState{};
    g_kbm_activity_count = 0;
}

float ReadF32(u32 addr) {
    const u32 bits = u32(g_mem->Read(addr, 4));
    float v = 0.0f;
    std::memcpy(&v, &bits, sizeof v);
    return v;
}

void WriteF32(u32 addr, float v) {
    u32 bits = 0;
    std::memcpy(&bits, &v, sizeof bits);
    g_mem->Write(addr, bits, 4);
}

}  // namespace

// Minimal ps2host & layered stubs required by port/mouse_camera.cpp.
namespace ps2host {

Memory::Memory() : rdram_(kRdramSize, 0) {}

u8* Memory::Translate(u32 address, u32 size) {
    const u32 masked = address & 0x1FFFFFFFu;
    if (masked + size <= rdram_.size()) return &rdram_[masked];
    return nullptr;
}

u64 Memory::Read(u32 address, u32 size) {
    const u8* p = Translate(address, size);
    if (!p) return 0;
    u64 v = 0;
    for (u32 i = 0; i < size; ++i) v |= u64(p[i]) << (8u * i);
    return v;
}

void Memory::Write(u32 address, u64 value, u32 size) {
    u8* p = Translate(address, size);
    if (!p) return;
    for (u32 i = 0; i < size; ++i) p[i] = u8((value >> (8u * i)) & 0xFFu);
}

Memory& GuestMemory() { return *g_mem; }
u64 FrameNumber() { return g_frame; }
bool WindowOpen() { return g_window_open; }
bool WindowFocused() { return g_window_focused; }
bool PcMenuOpen() { return g_pc_menu_open; }
bool HighFpsActive() { return g_high_fps_active; }
bool HighFpsUnlocked() { return g_high_fps_unlocked; }
double HighFpsRate() { return g_high_fps_rate; }
void SetMouseCaptured(bool on) { g_mouse_captured = on; }

bool TakeHostMouse(HostMouseState* state) {
    if (!g_mouse_available) return false;
    *state = g_mouse;
    g_mouse.dx = 0.0f;
    g_mouse.dy = 0.0f;
    g_mouse.pressed = 0u;
    g_mouse.wheel = 0.0f;
    g_mouse.moved = false;
    return true;
}

void SetControllerFilter(void (*)(HostPadState*)) {}

void AddPortOptions(const std::vector<PortOption>& options) {
    g_port_options.insert(g_port_options.end(), options.begin(), options.end());
}

std::string Setting(const std::string& key, const std::string& fallback) {
    auto it = g_settings.find(key);
    return it != g_settings.end() ? it->second : fallback;
}

bool SettingOn(const std::string& key, bool fallback) {
    auto it = g_settings.find(key);
    if (it == g_settings.end()) return fallback;
    return it->second == "on" || it->second == "1" || it->second == "true";
}

void SetSetting(const std::string& key, const std::string& value) { g_settings[key] = value; }
void SetSettingOn(const std::string& key, bool on) { g_settings[key] = on ? "on" : "off"; }

namespace hud {
bool EditorOn() { return g_hud_editor_on; }
}  // namespace hud

}  // namespace ps2host

namespace layered {
void NotifyKeyboardMouseActivity() { ++g_kbm_activity_count; }
u16 PurgeKeyButtons() { return g_purge_buttons; }
void NotifyControllerActivity(const ps2host::HostPadState&) {}
}  // namespace layered

namespace {

constexpr float kPi = 3.14159265358979323846f;

layered::MouseCameraConfig MakeAc3Config() {
    layered::MouseCameraConfig cfg{};
    cfg.game_tag = "ac3";
    cfg.ra_live_input = 0x0026FC60u;
    cfg.ac_array_base = 0x004F50A0u;
    cfg.ac_stride = 0x2EC0u;
    cfg.ac_fcs_off = 0x100u;
    cfg.ac_key_table_off = 0x740u;
    cfg.ac_cam_y_off = 0xCD0u;
    cfg.ac_idle_timer_off = 0xD14u;
    cfg.pitch_constants_addr = 0x004F4A40u;
    cfg.cam_array_base = 0x00427900u;
    cfg.game_state_base = 0x005B5690u;
    cfg.gs_loading_off = 0x13u;
    cfg.gs_game_mode_off = 0x1Cu;
    cfg.gs_pause_off = 0x1Fu;
    cfg.gs_local_player_off = 0x28u;
    cfg.gs_local_player_bytes = 2u;
    cfg.gs_replay_off = 0u;
    cfg.human_count_addr = 0x005F1804u;
    cfg.pad_base = 0x005B01A0u;
    cfg.ra_ac_move = {0x00165530u, 0x00165F70u, 0x00170BCCu};
    cfg.ra_arm_aim = {0x0017A2D4u, 0x0017A34Cu, 0x0017A5C4u, 0x0017A830u};
    return cfg;
}

layered::MouseCameraConfig MakeSlConfig() {
    layered::MouseCameraConfig cfg{};
    cfg.game_tag = "ac3sl";
    cfg.ra_live_input = 0x001A76F8u;
    cfg.ac_array_base = 0x003402C0u;
    cfg.ac_stride = 0x22A0u;
    cfg.ac_fcs_off = 0xC0u;
    cfg.ac_key_table_off = 0x700u;
    cfg.ac_cam_y_off = 0xC54u;
    cfg.ac_idle_timer_off = 0xC5Cu;
    cfg.pitch_constants_addr = 0x003401E0u;
    cfg.cam_array_base = 0x0034B280u;
    cfg.game_state_base = 0x004D1A00u;
    cfg.gs_loading_off = 0x12u;
    cfg.gs_game_mode_off = 0x1Bu;
    cfg.gs_pause_off = 0x20u;
    cfg.gs_local_player_off = 0x28u;
    cfg.gs_local_player_bytes = 1u;
    cfg.gs_replay_off = 0x1Du;
    cfg.human_count_addr = 0x0059D284u;
    cfg.pad_base = 0x0035AEC0u;
    cfg.ra_ac_move = {0x00100830u, 0x001012A8u, 0x0011B820u};
    cfg.ra_arm_aim = {0x00114270u, 0x001142ECu, 0x0011457Cu, 0x00114810u};
    return cfg;
}

// Mirrors AC3 F_00196EF0 & SL F_00122630 mode-0 camera desired eye/target math.
void ComputeGameCameraDir(float yaw, float pitch, float dir[3]) {
    const float yaw_cam = yaw + kPi;
    dir[0] = std::cos(pitch) * std::sin(yaw_cam);
    dir[1] = -std::sin(pitch);
    dir[2] = std::cos(pitch) * std::cos(yaw_cam);
}

void TestPureMathAndOrbitAlignment() {
    CHECK_NEAR(layered::WrapAnglePi(0.0f), 0.0f, 1e-6f);
    CHECK_NEAR(layered::WrapAnglePi(kPi + 0.25f), -kPi + 0.25f, 1e-5f);
    CHECK_NEAR(layered::WrapAnglePi(-kPi - 0.25f), kPi - 0.25f, 1e-5f);
    CHECK_NEAR(layered::WrapAnglePi(NAN), 0.0f, 1e-6f);

    CHECK_NEAR(layered::MouseRadiansPerPixel(100), 0.0025f, 1e-7f);
    CHECK_NEAR(layered::MouseRadiansPerPixel(200), 0.0050f, 1e-7f);
    CHECK_NEAR(layered::MouseRadiansPerPixel(5), 0.00025f, 1e-7f);   // clamped to 10%
    CHECK_NEAR(layered::MouseRadiansPerPixel(500), 0.0050f, 1e-7f);  // clamped to 200%

    // Mouse right (+dx) increases yaw; mouse up (-dy) increases pitch (looks up) when invert_y=false.
    const auto d1 = layered::ApplyMouseLookDelta(0.5f, 0.1f, -1.1781f, 1.1781f, 40.0f, -20.0f, 0.0025f, false);
    CHECK_NEAR(d1.dyaw, 0.10f, 1e-6f);
    CHECK_NEAR(d1.yaw, 0.60f, 1e-6f);
    CHECK_NEAR(d1.dpitch, 0.05f, 1e-6f);
    CHECK_NEAR(d1.pitch, 0.15f, 1e-6f);

    // Inverted Y: mouse up (-dy) decreases pitch (looks down).
    const auto d2 = layered::ApplyMouseLookDelta(0.5f, 0.1f, -1.1781f, 1.1781f, 0.0f, -20.0f, 0.0025f, true);
    CHECK_NEAR(d2.dpitch, -0.05f, 1e-6f);
    CHECK_NEAR(d2.pitch, 0.05f, 1e-6f);

    // Pitch clamp saturates dpitch cleanly.
    const auto d3 = layered::ApplyMouseLookDelta(0.0f, 1.10f, -1.1781f, 1.1781f, 0.0f, -1000.0f, 0.0025f, false);
    CHECK_NEAR(d3.pitch, 1.1781f, 1e-6f);
    CHECK_NEAR(d3.dpitch, 1.1781f - 1.10f, 1e-6f);

    // Verify 3rd-person camera orbit rotation matches AC3/SL's exact camera geometry
    // for both prev_eye (+dpitch) and prev_target (-dpitch).
    const float pivot[3] = {100.0f, -25.0f, 200.0f};
    const float height_off = 3.5f;
    const float eye_pivot[3] = {pivot[0], pivot[1] - height_off, pivot[2]};
    const float dist = 21.0f;
    const float look_ahead = 7.0f;
    const float y0 = 0.7f, p0 = 0.2f;
    const float dyaw = 0.35f, dpitch = -0.25f;

    float dir0[3], dir1[3];
    ComputeGameCameraDir(y0, p0, dir0);
    ComputeGameCameraDir(y0 + dyaw, p0 + dpitch, dir1);

    float eye[3] = {eye_pivot[0] - dir0[0] * dist, eye_pivot[1] - dir0[1] * dist, eye_pivot[2] - dir0[2] * dist};
    float tgt[3] = {pivot[0] + dir0[0] * look_ahead, pivot[1] + dir0[1] * look_ahead, pivot[2] + dir0[2] * look_ahead};

    layered::RotateCameraOrbitPoint(eye, eye_pivot, dyaw, dpitch);
    layered::RotateCameraOrbitPoint(tgt, pivot, dyaw, -dpitch);

    CHECK_NEAR(eye[0], eye_pivot[0] - dir1[0] * dist, 1e-4f);
    CHECK_NEAR(eye[1], eye_pivot[1] - dir1[1] * dist, 1e-4f);
    CHECK_NEAR(eye[2], eye_pivot[2] - dir1[2] * dist, 1e-4f);
    CHECK_NEAR(tgt[0], pivot[0] + dir1[0] * look_ahead, 1e-4f);
    CHECK_NEAR(tgt[1], pivot[1] + dir1[1] * look_ahead, 1e-4f);
    CHECK_NEAR(tgt[2], pivot[2] + dir1[2] * look_ahead, 1e-4f);

    // Idle timer only resets in state 0.
    CHECK(layered::ShouldResetIdleTimer(0u));
    for (u16 s = 1; s < 16; ++s) CHECK(!layered::ShouldResetIdleTimer(s));
}

void TestMouseButtonsAndWheelPulses() {
    using namespace ps2host::bindings;
    layered::ActionMasks m;
    m.change_weapon = Bit(kTriangle);
    m.fire_weapon = Bit(kSquare);
    m.left_arm = Bit(kCircle);
    m.look_up = Bit(kL2);
    m.look_down = Bit(kR2);

    layered::MouseWheelState ws{};
    CHECK(layered::MapMouseButtons(1u, 0.0f, ws, m) == Bit(kSquare));
    CHECK(layered::MapMouseButtons(4u, 0.0f, ws, m) == Bit(kCircle));
    CHECK(layered::MapMouseButtons(2u, 0.0f, ws, m) == u16(Bit(kL2) | Bit(kR2)));
    CHECK(layered::MapMouseButtons(5u, 0.0f, ws, m) == u16(Bit(kSquare) | Bit(kCircle)));

    // Two wheel notches must emit two rising-edge pulses separated by a 0 frame.
    CHECK(layered::MapMouseButtons(0u, 2.0f, ws, m) == Bit(kTriangle));
    CHECK(layered::MapMouseButtons(0u, 0.0f, ws, m) == 0u);
    CHECK(layered::MapMouseButtons(0u, 0.0f, ws, m) == Bit(kTriangle));
    CHECK(layered::MapMouseButtons(0u, 0.0f, ws, m) == 0u);

    // Negative wheel notches also swap weapons.
    CHECK(layered::MapMouseButtons(0u, -1.0f, ws, m) == Bit(kTriangle));
    CHECK(layered::MapMouseButtons(0u, 0.0f, ws, m) == 0u);
}

// Shared end-to-end hook test parameterized by game config (AC3 and Silent Line).
void TestEndToEndGameConfig(const layered::MouseCameraConfig& cfg) {
    ResetMockState();
    std::memset(g_mem->rdram(), 0, ps2host::kRdramSize);
    layered::ConfigureMouseCamera(cfg);

    // Populate guest RAM for a live controllable P0 AC in 3rd-person mode.
    const u32 ac = cfg.ac_array_base;
    const u32 cam = cfg.cam_array_base;
    const u32 gs = cfg.game_state_base;
    g_mem->Write(cfg.human_count_addr, 1u, 4);
    g_mem->Write(gs + cfg.gs_local_player_off, 0u, int(cfg.gs_local_player_bytes));
    g_mem->Write(ac + cfg.ac_ap_off, 8000u, 4);
    g_mem->Write(ac + cfg.ac_state_off, 0u, 2);
    WriteF32(ac + cfg.ac_pos_off + 0x0u, 10.0f);
    WriteF32(ac + cfg.ac_pos_off + 0x4u, -5.0f);
    WriteF32(ac + cfg.ac_pos_off + 0x8u, 20.0f);
    WriteF32(ac + cfg.ac_cam_y_off, 2.0f);
    WriteF32(cfg.pitch_constants_addr + 0x10u, -1.1781f);
    WriteF32(cfg.pitch_constants_addr + 0x14u, +1.1781f);

    // Custom Key Assign table: verify live remapped masks are honored!
    using namespace ps2host::bindings;
    g_mem->Write(ac + cfg.ac_key_table_off + 2u * 4u, Bit(kR1), 2);     // custom change weapon = R1
    g_mem->Write(ac + cfg.ac_key_table_off + 2u * 6u, Bit(kR2), 2);     // custom fire = R2
    g_mem->Write(ac + cfg.ac_key_table_off + 2u * 7u, Bit(kL2), 2);     // custom left arm = L2
    g_mem->Write(ac + cfg.ac_key_table_off + 2u * 10u, Bit(kTriangle), 2);
    g_mem->Write(ac + cfg.ac_key_table_off + 2u * 11u, Bit(kCross), 2);

    // Camera mode 0 initialized with frame_count > 0.
    g_mem->Write(cam + cfg.cam_mode_off, 0u, 1);
    g_mem->Write(cam + cfg.cam_frames_off, 10u, 4);
    WriteF32(cam + cfg.cam_height_off, 3.0f);
    float init_dir[3];
    ComputeGameCameraDir(0.0f, 0.0f, init_dir);
    const float pivot[3] = {10.0f, -7.0f, 20.0f};
    const float eye_pivot[3] = {10.0f, -10.0f, 20.0f};
    for (int i = 0; i < 3; ++i) {
        WriteF32(cam + cfg.cam_prev_eye_off + 4u * u32(i), eye_pivot[i] - init_dir[i] * 21.0f);
        WriteF32(cam + cfg.cam_prev_target_off + 4u * u32(i), pivot[i] + init_dir[i] * 7.0f);
    }

    static u16 s_seen_buttons = 0;
    static u32 s_ac_for_pitch = 0;
    s_ac_for_pitch = ac;

    auto fake_pitch = [](lifted::Context&) {};
    auto fake_input = [](lifted::Context& c) {
        s_seen_buttons = u16(c.r[5]);
        lifted::Context pc{};
        pc.r[4] = s_ac_for_pitch;
        layered::OnAcPitchUpdate(pc, [](lifted::Context&) {});
    };
    (void)fake_pitch;

    auto step = [&](float dx, float dy, u32 held, u32 pressed, float wheel, u32 ra = 0u) {
        ++g_frame;
        g_mouse.dx = dx;
        g_mouse.dy = dy;
        g_mouse.held = held;
        g_mouse.pressed = pressed;
        g_mouse.wheel = wheel;
        lifted::Context c{};
        c.r[4] = 0u;
        c.r[5] = 0u;
        c.r[31] = ra ? ra : cfg.ra_live_input;
        layered::OnAcInputUpdate(c, fake_input);
    };

    // Frame 1: enters capture with LMB already held -> suppressed + warmup frame 1/2.
    step(200.0f, -100.0f, 1u, 0u, 0.0f);
    CHECK(g_mouse_captured);
    CHECK_NEAR(ReadF32(ac + cfg.ac_yaw_off), 0.0f, 1e-6f);
    CHECK(s_seen_buttons == 0u);

    // Frame 2: warmup frame 2/2 -> still ignores warp delta and still suppresses held LMB.
    step(100.0f, 50.0f, 1u, 0u, 0.0f);
    CHECK_NEAR(ReadF32(ac + cfg.ac_yaw_off), 0.0f, 1e-6f);
    CHECK(s_seen_buttons == 0u);

    // Frame 3: warmup done; held LMB still suppressed until released, but mouse look now applies!
    WriteF32(ac + cfg.ac_yaw_vel_off, 0.05f);
    WriteF32(ac + cfg.ac_pitch_vel_off, 0.02f);
    g_mem->Write(ac + cfg.ac_pitch_lock_off, 12u, 4);
    g_mem->Write(ac + cfg.ac_idle_timer_off, 500u, 4);
    step(40.0f, -20.0f, 1u, 0u, 0.0f);
    CHECK(s_seen_buttons == 0u);
    CHECK_NEAR(ReadF32(ac + cfg.ac_yaw_off), 0.10f, 1e-5f);
    CHECK_NEAR(ReadF32(ac + cfg.ac_pitch_off), 0.05f, 1e-5f);
    CHECK_NEAR(ReadF32(ac + cfg.ac_yaw_vel_off), 0.0f, 1e-6f);
    CHECK_NEAR(ReadF32(ac + cfg.ac_pitch_vel_off), 0.0f, 1e-6f);
    CHECK(g_mem->Read(ac + cfg.ac_pitch_lock_off, 4) == 0u);
    CHECK(g_mem->Read(ac + cfg.ac_idle_timer_off, 4) == 0u);  // state 0: idle timer reset
    CHECK(g_kbm_activity_count > 0);

    // The arms aim from last step's yaw, as their bones still stand there. Shots keep the new one.
    auto aim_x = [&](u32 ra) {
        lifted::Context c{};
        c.r[4] = 0x00100000u;
        c.r[5] = ac;
        c.r[31] = ra;
        layered::OnAimPoint(c, [](lifted::Context& cc) {
            float dir[3];
            ComputeGameCameraDir(0.10f, 0.05f, dir);
            WriteF32(u32(cc.r[4]) + 0x0u, 10.0f + dir[0] * 100.0f);
            WriteF32(u32(cc.r[4]) + 0x4u, -5.0f + dir[1] * 100.0f);
            WriteF32(u32(cc.r[4]) + 0x8u, 20.0f + dir[2] * 100.0f);
        });
        return ReadF32(0x00100000u);
    };
    float old_aim[3], new_aim[3];
    ComputeGameCameraDir(0.0f, 0.05f, old_aim);
    ComputeGameCameraDir(0.10f, 0.05f, new_aim);
    CHECK_NEAR(aim_x(cfg.ra_arm_aim[0]), 10.0f + old_aim[0] * 100.0f, 1e-3f);
    CHECK_NEAR(aim_x(0x00104C6Cu), 10.0f + new_aim[0] * 100.0f, 1e-3f);

    // Verify 3rd-person prev_eye and prev_target rotated to match (yaw=0.10, pitch=0.05).
    float new_dir[3];
    ComputeGameCameraDir(0.10f, 0.05f, new_dir);
    CHECK_NEAR(ReadF32(cam + cfg.cam_prev_eye_off + 0x0u), eye_pivot[0] - new_dir[0] * 21.0f, 1e-3f);
    CHECK_NEAR(ReadF32(cam + cfg.cam_prev_eye_off + 0x4u), eye_pivot[1] - new_dir[1] * 21.0f, 1e-3f);
    CHECK_NEAR(ReadF32(cam + cfg.cam_prev_eye_off + 0x8u), eye_pivot[2] - new_dir[2] * 21.0f, 1e-3f);
    CHECK_NEAR(ReadF32(cam + cfg.cam_prev_target_off + 0x0u), pivot[0] + new_dir[0] * 7.0f, 1e-3f);
    CHECK_NEAR(ReadF32(cam + cfg.cam_prev_target_off + 0x4u), pivot[1] + new_dir[1] * 7.0f, 1e-3f);
    CHECK_NEAR(ReadF32(cam + cfg.cam_prev_target_off + 0x8u), pivot[2] + new_dir[2] * 7.0f, 1e-3f);

    // Active state (state != 0): mouse look must NOT reset the state/idle timer.
    g_mem->Write(ac + cfg.ac_state_off, 3u, 2);
    g_mem->Write(ac + cfg.ac_idle_timer_off, 77u, 4);
    step(20.0f, 0.0f, 0u, 0u, 0.0f);  // also releases LMB suppression
    CHECK(g_mem->Read(ac + cfg.ac_idle_timer_off, 4) == 77u);

    // Reticle draw alignment (issue #9): F_001274B0 (AC3) / F_002EDB20 (SL)
    // projects current ac->yaw/pitch through the previous step's ViewProj
    // matrix. OnReticleDraw must subtract the current step's mouse delta for
    // the local AC so the lock box stays aligned with the displayed camera.
    auto draw_reticle = [&](u32 fcs_addr, float pitch_in, float yaw_plus_pi_in, float* pitch_out,
                            float* yaw_out) {
        static float s_seen_pitch = 0.0f;
        static float s_seen_yaw = 0.0f;
        lifted::Context rc{};
        rc.r[4] = fcs_addr;
        std::memcpy(&rc.f[12], &pitch_in, sizeof pitch_in);
        std::memcpy(&rc.f[13], &yaw_plus_pi_in, sizeof yaw_plus_pi_in);
        layered::OnReticleDraw(rc, [](lifted::Context& c) {
            std::memcpy(&s_seen_pitch, &c.f[12], sizeof s_seen_pitch);
            std::memcpy(&s_seen_yaw, &c.f[13], sizeof s_seen_yaw);
        });
        *pitch_out = s_seen_pitch;
        *yaw_out = s_seen_yaw;
    };

    {
        const float yaw_prev = ReadF32(ac + cfg.ac_yaw_off);
        const float pitch_prev = ReadF32(ac + cfg.ac_pitch_off);
        step(40.0f, -20.0f, 0u, 0u, 0.0f);
        const float yaw_now = ReadF32(ac + cfg.ac_yaw_off);
        const float pitch_now = ReadF32(ac + cfg.ac_pitch_off);
        const float yaw_now_plus_pi = layered::WrapAnglePi(yaw_now + kPi);
        const float yaw_prev_plus_pi = layered::WrapAnglePi(yaw_prev + kPi);

        // Local AC reticle aligns back to (pitch_prev, yaw_prev + pi).
        float got_pitch = 0.0f, got_yaw = 0.0f;
        draw_reticle(ac + cfg.ac_fcs_off, pitch_now, yaw_now_plus_pi, &got_pitch, &got_yaw);
        CHECK_NEAR(got_pitch, pitch_prev, 1e-5f);
        CHECK_NEAR(layered::WrapAnglePi(got_yaw - yaw_prev_plus_pi), 0.0f, 1e-5f);

        // High-FPS skipped frame (no new step): reticle stays aligned to step N-1.
        draw_reticle(ac + cfg.ac_fcs_off, pitch_now, yaw_now_plus_pi, &got_pitch, &got_yaw);
        CHECK_NEAR(got_pitch, pitch_prev, 1e-5f);
        CHECK_NEAR(layered::WrapAnglePi(got_yaw - yaw_prev_plus_pi), 0.0f, 1e-5f);

        // Other AC's FCS pointer is never modified.
        draw_reticle(ac + cfg.ac_stride + cfg.ac_fcs_off, pitch_now, yaw_now_plus_pi, &got_pitch, &got_yaw);
        CHECK_NEAR(got_pitch, pitch_now, 1e-5f);
        CHECK_NEAR(got_yaw, yaw_now_plus_pi, 1e-5f);

        // Next step with zero mouse delta passes current pose untouched.
        step(0.0f, 0.0f, 0u, 0u, 0.0f);
        draw_reticle(ac + cfg.ac_fcs_off, pitch_now, yaw_now_plus_pi, &got_pitch, &got_yaw);
        CHECK_NEAR(got_pitch, pitch_now, 1e-5f);
        CHECK_NEAR(got_yaw, yaw_now_plus_pi, 1e-5f);

        // Yaw wraparound across +/-pi and pitch clamp saturation both align cleanly.
        WriteF32(ac + cfg.ac_yaw_off, kPi - 0.05f);
        WriteF32(ac + cfg.ac_pitch_off, 1.15f);
        step(80.0f, -200.0f, 0u, 0u, 0.0f);  // yaw wraps past +pi, pitch hits +1.1781 clamp
        const float wrapped_yaw = ReadF32(ac + cfg.ac_yaw_off);
        const float clamped_pitch = ReadF32(ac + cfg.ac_pitch_off);
        draw_reticle(ac + cfg.ac_fcs_off, clamped_pitch, layered::WrapAnglePi(wrapped_yaw + kPi),
                     &got_pitch, &got_yaw);
        CHECK_NEAR(got_pitch, 1.15f, 1e-5f);
        CHECK_NEAR(layered::WrapAnglePi(got_yaw - layered::WrapAnglePi((kPi - 0.05f) + kPi)), 0.0f, 1e-5f);
    }

    // LMB, RMB, MMB, and Wheel inject live custom Key Assign masks.
    step(0.0f, 0.0f, 1u, 1u, 0.0f);
    CHECK(s_seen_buttons == Bit(kR2));
    step(0.0f, 0.0f, 4u, 4u, 0.0f);
    CHECK(s_seen_buttons == Bit(kL2));
    step(0.0f, 0.0f, 2u, 2u, 0.0f);
    CHECK(s_seen_buttons == u16(Bit(kTriangle) | Bit(kCross)));
    step(0.0f, 0.0f, 0u, 0u, 1.0f);
    CHECK(s_seen_buttons == Bit(kR1));

    // Pause menu releases capture while active.
    {
        bool captured_in_pause = true;
        lifted::Context c{};
        layered::OnPauseMenu(c, [](lifted::Context&) {
            // Checked via global capture flag inside hook.
        });
        captured_in_pause = g_mouse_captured;
        CHECK(!captured_in_pause);
    }

    // Re-capture on live gameplay, then verify MapScreen releases capture.
    step(0.0f, 0.0f, 0u, 0u, 0.0f);
    CHECK(g_mouse_captured);
    {
        lifted::Context c{};
        layered::OnMapScreen(c, [](lifted::Context&) {});
        CHECK(!g_mouse_captured);
    }

    // High-FPS (144 Hz): intermediate VBlanks between 60 Hz steps must keep capture!
    g_high_fps_active = true;
    g_high_fps_rate = 144.0;
    step(0.0f, 0.0f, 0u, 0u, 0.0f);
    CHECK(g_mouse_captured);
    for (int i = 0; i < 4; ++i) {
        ++g_frame;
        layered::MouseCameraFrameTick();
        CHECK(g_mouse_captured);
    }
    // After leaving mission (many frames without OnAcInputUpdate), FrameTick releases capture.
    g_frame += 30;
    layered::MouseCameraFrameTick();
    CHECK(!g_mouse_captured);
    g_high_fps_active = false;

    // F9 PC Settings Panel releases capture immediately.
    step(0.0f, 0.0f, 0u, 0u, 0.0f);
    CHECK(g_mouse_captured);
    g_pc_menu_open = true;
    layered::MouseCameraFrameTick();
    CHECK(!g_mouse_captured);
    g_pc_menu_open = false;

    // F10 HUD editor releases capture immediately.
    step(0.0f, 0.0f, 0u, 0u, 0.0f);
    CHECK(g_mouse_captured);
    g_hud_editor_on = true;
    layered::MouseCameraFrameTick();
    CHECK(!g_mouse_captured);
    g_hud_editor_on = false;

    // Cutscene camera (cam_mode == 2) releases capture.
    step(0.0f, 0.0f, 0u, 0u, 0.0f);
    CHECK(g_mouse_captured);
    g_mem->Write(cam + cfg.cam_mode_off, 2u, 1);
    step(0.0f, 0.0f, 0u, 0u, 0.0f);
    CHECK(!g_mouse_captured);
    g_mem->Write(cam + cfg.cam_mode_off, 1u, 1);  // 1st-person mode captures!
    step(0.0f, 0.0f, 0u, 0u, 0.0f);
    CHECK(g_mouse_captured);

    // Dead AC (AP <= 0) releases capture.
    g_mem->Write(ac + cfg.ac_ap_off, 0u, 4);
    step(0.0f, 0.0f, 0u, 0u, 0.0f);
    CHECK(!g_mouse_captured);
    g_mem->Write(ac + cfg.ac_ap_off, 5000u, 4);

    // Replay call site does not capture or alter buttons.
    step(0.0f, 0.0f, 1u, 1u, 0.0f, 0x00123456u);
    CHECK(!g_mouse_captured);
    CHECK(s_seen_buttons == 0u);

    // Silent Line replay flag also blocks capture even at live call site.
    if (cfg.gs_replay_off != 0u) {
        g_mem->Write(gs + cfg.gs_replay_off, 1u, 1);
        step(0.0f, 0.0f, 0u, 0u, 0.0f);
        CHECK(!g_mouse_captured);
        g_mem->Write(gs + cfg.gs_replay_off, 0u, 1);
    }

    // mouse_look=off disables capture and leaves yaw/pitch/buttons untouched.
    ps2host::SetSetting("mouse_look", "off");
    const float yaw_before = ReadF32(ac + cfg.ac_yaw_off);
    step(50.0f, -50.0f, 1u, 1u, 1.0f);
    CHECK(!g_mouse_captured);
    CHECK_NEAR(ReadF32(ac + cfg.ac_yaw_off), yaw_before, 1e-6f);
    CHECK(s_seen_buttons == 0u);
}

// The free camera through the live hooks: the camera leads, the AC follows through the game's turn function.
void TestMouseFreeCamera(const layered::MouseCameraConfig& cfg) {
    using namespace ps2host::bindings;
    ResetMockState();
    std::memset(g_mem->rdram(), 0, ps2host::kRdramSize);
    layered::ConfigureMouseCamera(cfg);
    ps2host::SetSetting("mouse_free_camera", "on");

    constexpr float kTop = 0.017f, kAccel = 0.002f, kPitchTop = 0.027f;
    static layered::MouseCameraConfig s_cfg;
    static u16 s_buttons, s_acts;               // as the port gave them, and as the AC acts on them
    static u16 s_delay[3];                      // (the game's input delay)
    static float s_camera[2], s_reticle_yaw;
    static bool s_frozen;                       // a hit: the game turns no AC
    s_cfg = cfg;
    s_buttons = s_acts = 0;
    std::memset(s_delay, 0, sizeof s_delay);
    s_frozen = false;

    const u32 ac = cfg.ac_array_base, cam = cfg.cam_array_base;
    const u32 yaw_at = ac + cfg.ac_yaw_off, pitch_at = ac + cfg.ac_pitch_off;
    g_mem->Write(cfg.human_count_addr, 1u, 4);
    g_mem->Write(ac + cfg.ac_ap_off, 8000u, 4);
    g_mem->Write(cam + cfg.cam_frames_off, 10u, 4);
    WriteF32(cfg.pitch_constants_addr + 0x04u, 0.003f);
    WriteF32(cfg.pitch_constants_addr + 0x0Cu, kPitchTop);
    WriteF32(cfg.pitch_constants_addr + 0x10u, -1.1781f);
    WriteF32(cfg.pitch_constants_addr + 0x14u, +1.1781f);

    auto step = [&](float dx, float dy, u16 buttons = 0u) {
        ++g_frame;
        g_mouse.dx = dx;
        g_mouse.dy = dy;
        lifted::Context c{};
        c.r[5] = buttons;
        c.r[31] = cfg.ra_live_input;
        layered::OnAcInputUpdate(c, [](lifted::Context& cc) {
            s_buttons = u16(cc.r[5]);
            s_acts = s_delay[0];
            s_delay[0] = s_delay[1];
            s_delay[1] = s_delay[2];
            s_delay[2] = s_buttons;
            lifted::Context t{};
            t.r[4] = s_cfg.ac_array_base;
            layered::OnAcPitchUpdate(t, [](lifted::Context&) {});
            const float accel = kAccel, top = kTop;
            std::memcpy(&t.f[12], &accel, sizeof accel);
            std::memcpy(&t.f[13], &top, sizeof top);
            // AC3 F_001709F8 / SL F_0011B598
            layered::OnAcTurnUpdate(t, [](lifted::Context& tc) {
                float a = 0.0f, limit = 0.0f;
                std::memcpy(&a, &tc.f[12], sizeof a);
                std::memcpy(&limit, &tc.f[13], sizeof limit);
                const u32 vel_at = s_cfg.ac_array_base + s_cfg.ac_yaw_vel_off;
                const u32 at = s_cfg.ac_array_base + s_cfg.ac_yaw_off;
                float v = ReadF32(vel_at);
                if (s_acts & Bit(kRight)) v += a;
                else if (s_acts & Bit(kLeft)) v -= a;
                else v = v > a ? v - a : v < -a ? v + a : 0.0f;
                v = std::fmin(std::fmax(v, -limit), limit);
                if (s_frozen) return;
                WriteF32(vel_at, v);
                WriteF32(at, ReadF32(at) + v);
            });
        });
        lifted::Context cc{};
        layered::OnCameraUpdate(cc, [](lifted::Context&) {
            s_camera[0] = ReadF32(s_cfg.ac_array_base + s_cfg.ac_yaw_off);
            s_camera[1] = ReadF32(s_cfg.ac_array_base + s_cfg.ac_pitch_off);
        });
    };
    step(0.0f, 0.0f);       // (the capture's warmup)
    step(0.0f, 0.0f);

    // A flick moves the camera at once; the AC follows within its own limits.
    step(200.0f, -100.0f);  // 0.5 rad right, 0.25 rad up
    CHECK_NEAR(s_camera[0], 0.5f, 1e-4f);
    CHECK_NEAR(s_camera[1], 0.25f, 1e-4f);

    // The lock box is drawn at the AC's own angles, as the game passes them.
    lifted::Context rc{};
    rc.r[4] = ac + cfg.ac_fcs_off;
    const float box_yaw = 1.0f;
    std::memcpy(&rc.f[13], &box_yaw, sizeof box_yaw);
    layered::OnReticleDraw(rc, [](lifted::Context& c) { std::memcpy(&s_reticle_yaw, &c.f[13], sizeof s_reticle_yaw); });
    CHECK(s_reticle_yaw == box_yaw);

    int steps = 0;
    for (float yaw = ReadF32(yaw_at), pitch = ReadF32(pitch_at); steps < 200 && yaw < 0.4999f; ++steps) {
        step(0.0f, 0.0f);
        const float now = ReadF32(yaw_at), now_pitch = ReadF32(pitch_at);
        CHECK(now >= yaw && now - yaw <= kTop + 1e-5f && now <= 0.5001f);
        CHECK(now_pitch >= pitch && now_pitch - pitch <= kPitchTop + 1e-5f && now_pitch <= 0.2501f);
        if (now < 0.45f) CHECK((s_buttons & Bit(kRight)) != 0);
        CHECK_NEAR(s_camera[0], 0.5f, 1e-4f);
        CHECK_NEAR(s_camera[1], 0.25f, 1e-4f);
        yaw = now;
        pitch = now_pitch;
    }
    CHECK(steps >= 29 && steps < 60);  // 0.5 rad at 0.017 rad a step, plus speeding up and braking
    CHECK_NEAR(ReadF32(pitch_at), 0.25f, 1e-4f);
    // The game still acts on the released button for a few steps: no overshoot.
    for (int i = 0; i < 6; ++i) {
        step(0.0f, 0.0f);
        CHECK((s_buttons & (Bit(kLeft) | Bit(kRight))) == 0);
        CHECK_NEAR(ReadF32(yaw_at), 0.5f, 1e-4f);
    }

    // A hit that stops the AC turning stops the follow, which goes on after it.
    step(100.0f, 0.0f);
    s_frozen = true;
    const float hit_yaw = ReadF32(yaw_at);
    for (int i = 0; i < 10; ++i) step(0.0f, 0.0f);
    CHECK(ReadF32(yaw_at) == hit_yaw);
    CHECK_NEAR(s_camera[0], 0.75f, 1e-4f);
    s_frozen = false;
    for (int i = 0; i < 60; ++i) step(0.0f, 0.0f);
    CHECK_NEAR(ReadF32(yaw_at), 0.75f, 1e-4f);

    // Reversing a turn can leave a speed too small to change the yaw, which is not a hit.
    step(100.0f, 0.0f);
    for (int i = 0; i < 3; ++i) step(0.0f, 0.0f);
    WriteF32(ac + cfg.ac_yaw_vel_off, std::nextafter(-kAccel, 0.0f));
    for (int i = 0; i < 60; ++i) step(0.0f, 0.0f);
    CHECK_NEAR(ReadF32(yaw_at), 1.0f, 1e-4f);

    // The camera stops 90 degrees ahead, the other way too.
    const float from = ReadF32(yaw_at);
    step(-4000.0f, 0.0f);
    CHECK(ReadF32(yaw_at) - s_camera[0] <= kPi / 2.0f && from - s_camera[0] >= kPi / 2.0f - 1e-4f);
    step(0.0f, 0.0f);
    CHECK((s_buttons & Bit(kLeft)) != 0);

    // A held turn button is the game's own turn, and takes the camera with it.
    for (int i = 0; i < 4; ++i) step(0.0f, 0.0f, Bit(kRight));
    const float lead = s_camera[0] - ReadF32(yaw_at), before = ReadF32(yaw_at);
    for (int i = 0; i < 20; ++i) {
        step(0.0f, 0.0f, Bit(kRight));
        CHECK(s_buttons == Bit(kRight));
        CHECK_NEAR(s_camera[0] - ReadF32(yaw_at), lead, 1e-4f);
    }
    CHECK(ReadF32(yaw_at) > before + 10.0f * kTop);

    // Centering the camera drops the pitch lead.
    step(0.0f, -100.0f);
    CHECK(s_camera[1] > ReadF32(pitch_at) + 0.1f);
    g_mem->Write(ac + cfg.ac_pitch_lock_off, 27u, 4);
    step(0.0f, 0.0f);
    CHECK(s_camera[1] == ReadF32(pitch_at));
    g_mem->Write(ac + cfg.ac_pitch_lock_off, 0u, 4);

    // Another AC, and a cutscene's camera, are the game's.
    static u32 s_calls;
    s_calls = 0;
    lifted::Context other{};
    other.r[4] = 1u;
    g_mem->Write(cam + cfg.cam_stride + cfg.cam_player_off, 1u, 1);
    WriteF32(ac + cfg.ac_stride + cfg.ac_yaw_off, 0.3f);
    layered::OnCameraUpdate(other, [](lifted::Context&) {
        ++s_calls;
        CHECK(ReadF32(s_cfg.ac_array_base + s_cfg.ac_stride + s_cfg.ac_yaw_off) == 0.3f);
    });
    g_mem->Write(cam + cfg.cam_mode_off, 2u, 1);
    static float s_ac_yaw;
    s_ac_yaw = ReadF32(yaw_at);
    lifted::Context cut{};
    layered::OnCameraUpdate(cut, [](lifted::Context&) {
        ++s_calls;
        CHECK(ReadF32(s_cfg.ac_array_base + s_cfg.ac_yaw_off) == s_ac_yaw);
    });
    CHECK(s_calls == 2u);
    g_mem->Write(cam + cfg.cam_mode_off, 0u, 1);

    // Turned off, the camera is back on the AC.
    ps2host::SetSetting("mouse_free_camera", "off");
    step(0.0f, 0.0f);
    CHECK(s_camera[0] == ReadF32(yaw_at));
}

// The controller layouts, through the same live input hook.
void TestControllerLayouts(const layered::MouseCameraConfig& cfg) {
    using namespace ps2host::bindings;
    ResetMockState();
    std::memset(g_mem->rdram(), 0, ps2host::kRdramSize);
    layered::ConfigureMouseCamera(cfg);
    ps2host::SetSetting("mouse_look", "off");       // (the layouts don't need the mouse)
    g_mem->Write(cfg.human_count_addr, 1u, 4);
    g_mem->Write(cfg.ac_array_base + cfg.ac_ap_off, 8000u, 4);

    constexpr u32 kEntry = 0x01000000u;     // the caller's buttons array (s0: this player's entry)
    static u16 s_seen = 0;
    // One pad read, then one game step. `sticks` right X, Y, left X, Y; `keys` the keyboard's.
    struct Pad { u16 buttons = 0; u8 sticks[4] = {0x80, 0x80, 0x80, 0x80}; };
    auto read = [&](const Pad& pad, u32 player) {
        ++g_frame;
        ps2host::HostPadState s;
        s.buttons = pad.buttons;
        s.port = u8(player);
        layered::LayoutControllerFilter(&s);
        const u32 at = cfg.pad_base + player * 0x24u;
        g_mem->Write(at + 1u, 0x79u, 1);
        for (u32 i = 0; i < 4u; ++i) g_mem->Write(at + 4u + i, pad.sticks[i], 1);
    };
    auto game_step = [&](u16 buttons, u32 player = 0, u32 ra = 0) {
        g_mem->Write(kEntry, buttons, 4);
        lifted::Context c{};
        c.r[4] = player;
        c.r[5] = buttons;
        c.r[16] = kEntry;
        c.r[31] = ra ? ra : cfg.ra_live_input;
        layered::OnAcInputUpdate(c, [](lifted::Context& cc) { s_seen = u16(cc.r[5]); });
        return s_seen;
    };
    auto step = [&](const Pad& pad, u16 dpad = 0, u16 keys = 0, u32 player = 0) {
        read(pad, player);
        return game_step(u16(pad.buttons | dpad | keys), player);
    };
    const u16 up = Bit(kUp), left = Bit(kLeft), right = Bit(kRight), l1 = Bit(kL1), r1 = Bit(kR1), l2 = Bit(kL2),
              r2 = Bit(kR2), cross = Bit(kCross), circle = Bit(kCircle), square = Bit(kSquare),
              triangle = Bit(kTriangle), l3 = Bit(kL3), r3 = Bit(kR3), start = Bit(kStart);
    const Pad strafe_look{0, {0x80, 0x00, 0x00, 0x80}};     // left stick left, right stick up
    const Pad forward_turn{0, {0xFF, 0x80, 0x80, 0x00}};    // left stick up, right stick right

    // Classic (the default): the pad as it is, the game's own left stick D-pad with it.
    CHECK(step({u16(r2 | circle)}) == u16(r2 | circle));
    CHECK(step(strafe_look, left) == left);

    // Classic + Analog: buttons kept, the left stick strafes instead of turning, a held D-pad still turns.
    ps2host::SetSetting("controller_layout", "classic_analog");
    CHECK(step({u16(r2 | circle)}) == u16(r2 | circle));
    CHECK(step(strafe_look, left) == u16(l1 | l2));
    CHECK(step(forward_turn, up) == u16(up | right));
    CHECK(step({left, {0x80, 0x80, 0x00, 0x80}}, left) == u16(left | l1));
    ps2host::SetSetting("invert_look_y", "on");
    CHECK(step(strafe_look, left) == u16(l1 | r2));
    ps2host::SetSetting("invert_look_y", "off");

    // Modern: every button as Armored Core VI's TYPE A, through the default Key Assign.
    ps2host::SetSetting("controller_layout", "modern");
    CHECK(step(strafe_look, left) == u16(l1 | l2));
    CHECK(step({r2}) == square);
    CHECK(step({l2}) == circle);
    CHECK(step({triangle}) == circle);
    CHECK(step({r1}) == triangle);
    CHECK(step({cross}) == cross);
    CHECK(step({circle}) == cross);
    CHECK(step({l3}) == r3);
    CHECK(step({r3}) == u16(l2 | r2));
    CHECK(step({start}) == start);
    CHECK(step({square}) == 0u);
    CHECK(step({r2}, 0, r1) == u16(square | r1));       // (the keyboard's keys stay Classic)
    CHECK(g_mem->Read(kEntry, 4) == u32(square | r1));  // (what the game records for the replay)

    // L1: the extension as it is let go, once, a tap between two steps too.
    step({});
    CHECK(step({l1}) == 0u);
    CHECK(step({l1}) == 0u);
    CHECK(step({}) == l3);
    CHECK(step({}) == 0u);
    read({l1}, 0);
    CHECK(step({}) == l3);
    CHECK(step({}) == 0u);

    // L1 + the D-pad purges: the shoulders, then the part's button going down, once a press; no extension.
    const u16 down = Bit(kDown), shoulders = u16(l1 | r1 | l2 | r2);
    for (const auto& [press, action] : {std::pair{right, triangle}, std::pair{left, circle}, std::pair{down, l3}}) {
        CHECK(step({press}, press) == 0u);                  // (the D-pad alone: nothing)
        CHECK(step({u16(l1 | press)}, press) == 0u);        // (nor held before L1)
        step({l1});
        step({l1});
        const Pad both{u16(l1 | press)};
        CHECK(step(both, press) == shoulders);
        CHECK(step(both, press) == u16(shoulders | action));
        CHECK(step(both, press) == 0u);
        CHECK(step({u16(l1 | press | up)}) == 0u);
        CHECK(step(both) == 0u);
        step({l1});
        step({l1});
        CHECK(step(both) == shoulders);                     // (again, L1 never let go)
        CHECK(step({}) == u16(shoulders | action));         // (a tap)
        CHECK(step({}) == 0u);
        step({});
    }
    CHECK(step({u16(l1 | left)}) == shoulders);             // (both at once)
    step({});
    step({});
    step({});
    step({u16(l1 | l2)});
    CHECK(step({u16(l1 | l2 | left)}) == shoulders);        // (L2 holding the left arm's button already)
    CHECK(step({u16(l1 | l2)}) == u16(shoulders | circle));
    CHECK(step({l2}) == circle);
    step({});
    step({l1});
    CHECK(step({u16(l1 | left | down)}) == 0u);             // (which part?)
    CHECK(step({u16(l1 | left)}) == 0u);
    CHECK(step({}) == 0u);
    step({});
    g_frame += 60;                                          // (held from the pause menu)
    CHECK(step({u16(l1 | down)}) == 0u);
    CHECK(step({u16(l1 | down)}) == 0u);
    CHECK(step({}) == 0u);
    step({l1});
    g_frame += 60;                                          // (let go in it)
    CHECK(step({}) == 0u);
    step({});
    CHECK(step(strafe_look, left) == u16(l1 | l2));         // (the stick's D-pad is not the D-pad)

    // A purge key while the controller fires: the combo stays whole.
    g_purge_buttons = u16(l1 | r1 | l2 | r2 | triangle);
    CHECK(step({r2}, 0, g_purge_buttons) == u16(square | g_purge_buttons));
    g_purge_buttons = 0;

    // A button let go between the game's pad read and its step: no Classic action (Circle: left arm).
    step({});
    read({circle}, 0);
    read({}, 0);
    CHECK(game_step(circle) == 0u);
    // Unplugged with a button held: let go.
    step({r2});
    g_frame += 10;
    CHECK(game_step(0) == 0u);

    // The live Key Assign table: Fire Weapon on L1, Strafe left on Square.
    const u32 table = cfg.ac_array_base + cfg.ac_key_table_off;
    g_mem->Write(table + 2u * 6u, l1, 2);
    g_mem->Write(table + 2u * 8u, square, 2);
    CHECK(step({r2}) == l1);
    CHECK(step(strafe_look, left) == u16(square | l2));
    g_mem->Write(table + 2u * 6u, 0u, 2);
    g_mem->Write(table + 2u * 8u, 0u, 2);

    // Split screen's second player on their own pad; with one human the second AC is the game's.
    CHECK(step({r2}, 0, 0, 1) == r2);
    g_mem->Write(cfg.human_count_addr, 2u, 4);
    CHECK(step({r2}, 0, 0, 1) == square);
    g_mem->Write(cfg.human_count_addr, 1u, 4);

    // Replays, pauses and locked input: the buttons as the game has them.
    read({r2}, 0);
    CHECK(game_step(r2, 0, 0x00123456u) == r2);
    for (const u32 flag : {cfg.gs_pause_off, cfg.gs_input_locked_off, cfg.gs_loading_off}) {
        g_mem->Write(cfg.game_state_base + flag, 1u, 1);
        CHECK(step({r2}) == r2);
        g_mem->Write(cfg.game_state_base + flag, 0u, 1);
    }
    CHECK(step({r2}) == square);

    // No controller in the port (status, mode 0): its zeroed sticks are not pushed.
    g_mem->Write(cfg.pad_base + 1u, 0u, 1);
    g_mem->Write(cfg.pad_base + 4u, 0u, 4);
    CHECK(game_step(up) == up);
}

// The sticks' travel: the top turn, look and movement speeds the game's functions are given.
void TestAnalogSticks(const layered::MouseCameraConfig& cfg) {
    using namespace ps2host::bindings;
    CHECK(layered::StickLookScale(0x80) == 0.0f && layered::StickLookScale(0x80 + 0x1C) == 0.0f);
    CHECK(layered::StickLookScale(0x80 + 0x1D) > 0.0f && layered::StickLookScale(0x80 + 0x1D) < 0.02f);
    CHECK_NEAR(layered::StickLookScale(0x80 - 0x4A), 0.5f, 1e-5f);
    CHECK(layered::StickLookScale(0x00) == 1.0f && layered::StickLookScale(0xFF) == 1.0f);
    CHECK(layered::StickMovement(0x80 - 0x13, 0x80 + 0x13).scale == 0.0f);  // (the left deadzone is round)

    ResetMockState();
    std::memset(g_mem->rdram(), 0, ps2host::kRdramSize);
    layered::ConfigureMouseCamera(cfg);
    ps2host::SetSetting("mouse_look", "off");
    g_mem->Write(cfg.human_count_addr, 2u, 4);
    constexpr float kLookTop = 0.027f;
    const u32 look_top = cfg.pitch_constants_addr + 0x0Cu;
    WriteF32(look_top, kLookTop);
    for (u32 player = 0; player < 2u; ++player) {
        g_mem->Write(cfg.ac_array_base + player * cfg.ac_stride + cfg.ac_ap_off, 8000u, 4);
    }

    constexpr u32 kAccel = 0x01000100u;
    static layered::MouseCameraConfig s_cfg;
    static u32 s_ac, s_move_ra;
    static u16 s_seen;
    static float s_turn, s_look, s_move[3];     // (x, z, top speed)
    s_cfg = cfg;
    // The game's step: the look, turn and movement functions, the AC (at yaw 0) moving forward.
    auto step = [&](u32 player, u16 buttons, const std::array<u8, 4>& sticks, u32 ra = 0, u32 turning = 2u) {
        ++g_frame;
        ps2host::HostPadState s;
        s.buttons = buttons;
        s.port = u8(player);
        layered::LayoutControllerFilter(&s);
        const u32 pad = cfg.pad_base + player * 0x24u;
        g_mem->Write(pad + 1u, 0x79u, 1);
        for (u32 i = 0; i < 4u; ++i) g_mem->Write(pad + 4u + i, sticks[i], 1);
        s_ac = cfg.ac_array_base + (turning < 2u ? turning : player) * cfg.ac_stride;
        s_move_ra = ra ? ra : cfg.ra_ac_move[2];
        lifted::Context c{};
        c.r[4] = player;
        c.r[5] = buttons;
        c.r[16] = 0x01000000u;
        c.r[31] = cfg.ra_live_input;
        layered::OnAcInputUpdate(c, [](lifted::Context& cc) {
            s_seen = u16(cc.r[5]);
            lifted::Context t{};
            t.r[4] = s_ac;
            layered::OnAcPitchUpdate(t, [](lifted::Context&) {
                s_look = ReadF32(s_cfg.pitch_constants_addr + 0x0Cu);
            });
            const float top = 1.0f;
            std::memcpy(&t.f[12], &top, sizeof top);
            std::memcpy(&t.f[13], &top, sizeof top);
            layered::OnAcTurnUpdate(t, [](lifted::Context& tc) { std::memcpy(&s_turn, &tc.f[13], sizeof s_turn); });
            t.r[5] = kAccel;
            t.r[31] = s_move_ra;
            WriteF32(kAccel, 0.0f);
            WriteF32(kAccel + 8u, -2.0f);
            layered::OnAcMoveUpdate(t, [](lifted::Context& tc) {
                s_move[0] = ReadF32(kAccel);
                s_move[1] = ReadF32(kAccel + 8u);
                std::memcpy(&s_move[2], &tc.f[12], sizeof(float));
            });
        });
        CHECK(ReadF32(look_top) == kLookTop);   // (all ACs share it)
    };
    auto moved = [&](float x, float z, float top) {
        CHECK_NEAR(s_move[0], x, 1e-5f);
        CHECK_NEAR(s_move[1], z, 1e-5f);
        CHECK_NEAR(s_move[2], top, 1e-5f);
    };
    auto looked = [&](float turn, float look) {
        CHECK_NEAR(s_turn, turn, 1e-5f);
        CHECK_NEAR(s_look, look * kLookTop, 1e-6f);
    };
    const std::array<u8, 4> centred{0x80, 0x80, 0x80, 0x80}, half{0x80 + 0x4A, 0x80 - 0x4A, 0x80, 0x80 - 0x4A},
        full{0xFF, 0x00, 0x80, 0x00}, angled{0x80, 0x80, 0x80 + 30, 0x80 - 120};
    const u16 up = Bit(kUp), right = Bit(kRight), l2 = Bit(kL2), r1 = Bit(kR1), down = Bit(kDown);

    for (u32 player = 0; player < 2u; ++player) {
        const u32 ac = cfg.ac_array_base + player * cfg.ac_stride;
        g_mem->Write(ac + cfg.ac_state_off, 3u, 2);
        for (const char* layout : {"classic_analog", "modern"}) {
            ps2host::SetSetting("controller_layout", layout);
            step(player, 0, half);
            CHECK(s_seen == u16(up | right | l2));
            looked(0.5f, 0.5f);
            moved(0.0f, -2.0f, 0.5f);
            // Let go: held, as the game still acts on the buttons for a few steps.
            step(player, 0, centred);
            CHECK(s_seen == 0u);
            looked(0.5f, 0.5f);
            moved(0.0f, -2.0f, 0.5f);
            step(player, 0, full);
            looked(1.0f, 1.0f);
            moved(0.0f, -2.0f, 1.0f);
            // 14 degrees right (-x) of forward: the forward button, the stick's own angle.
            const float r = std::sqrt(30.0f * 30.0f + 120.0f * 120.0f);
            step(player, 0, angled);
            CHECK(s_seen == up);
            moved(-2.0f * 30.0f / r, -2.0f * 120.0f / r, 1.0f);
            // The game is not moving that way yet.
            step(player, 0, {0x80, 0x80, 0x80 + 90, 0x80 + 90});
            CHECK(s_seen == u16(down | r1));
            moved(0.0f, -2.0f, 1.0f);
            // Something else pushes the AC, or it is in a state that moves its own way.
            step(player, 0, half, 0x00123456u);
            moved(0.0f, -2.0f, 1.0f);
            g_mem->Write(ac + cfg.ac_state_off, 11u, 2);
            step(player, 0, half);
            moved(0.0f, -2.0f, 1.0f);
            g_mem->Write(ac + cfg.ac_state_off, 3u, 2);
            // Another AC.
            step(player, 0, half, 0, 1u - player);
            looked(1.0f, 1.0f);
            moved(0.0f, -2.0f, 1.0f);
        }
        // Held buttons keep full speed whatever the sticks do, and Classic takes no travel.
        ps2host::SetSetting("controller_layout", "classic_analog");
        step(player, u16(up | right | l2), half);
        looked(1.0f, 1.0f);
        moved(0.0f, -2.0f, 1.0f);
        step(player, 0, half);
        ps2host::SetSetting("controller_layout", "classic");
        step(player, 0, half);
        looked(1.0f, 1.0f);
        moved(0.0f, -2.0f, 1.0f);
    }
    ps2host::SetSetting("mouse_look", "on");
}

}  // namespace

int main() {
    ps2host::Memory mem;
    g_mem = &mem;

    TestPureMathAndOrbitAlignment();
    TestMouseButtonsAndWheelPulses();
    TestEndToEndGameConfig(MakeAc3Config());
    TestEndToEndGameConfig(MakeSlConfig());
    TestMouseFreeCamera(MakeAc3Config());
    TestMouseFreeCamera(MakeSlConfig());
    TestControllerLayouts(MakeAc3Config());
    TestControllerLayouts(MakeSlConfig());
    TestAnalogSticks(MakeAc3Config());
    TestAnalogSticks(MakeSlConfig());

    // Port options registered once.
    CHECK(g_port_options.size() == 4u);

    if (g_failures != 0) {
        std::fprintf(stderr, "%d mouse camera test(s) FAILED\n", g_failures);
        return 1;
    }
    std::puts("mouse camera tests passed (AC3 + Silent Line)");
    return 0;
}
