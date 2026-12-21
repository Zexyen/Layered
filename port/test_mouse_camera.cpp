/*
 * Unit tests for port/mouse_camera.cpp (native raw mouse camera, 3rd-person
 * orbit rotation, mouse weapon bindings, and capture lifecycle for AC3 & SL).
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
    layered::MouseActionMasks m;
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

}  // namespace

int main() {
    ps2host::Memory mem;
    g_mem = &mem;

    TestPureMathAndOrbitAlignment();
    TestMouseButtonsAndWheelPulses();
    TestEndToEndGameConfig(MakeAc3Config());
    TestEndToEndGameConfig(MakeSlConfig());

    // Port options registered once.
    CHECK(g_port_options.size() == 3u);

    if (g_failures != 0) {
        std::fprintf(stderr, "%d mouse camera test(s) FAILED\n", g_failures);
        return 1;
    }
    std::puts("mouse camera tests passed (AC3 + Silent Line)");
    return 0;
}
