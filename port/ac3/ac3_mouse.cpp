// Armored Core 3 (SLUS_204.35): native raw mouse camera & weapon bindings (port/mouse_camera.h).

#include "mouse_camera.h"

#include "ps2host/run.h"

namespace layered_ac3 {
void F_0010E3B0(lifted::Context& c);
void F_001274B0(lifted::Context& c);
void F_00167878(lifted::Context& c);
void F_001773B8(lifted::Context& c);
void F_0016E188(lifted::Context& c);
void F_001709F8(lifted::Context& c);
void F_00170CA8(lifted::Context& c);
void F_001968F0(lifted::Context& c);
void F_002727E8(lifted::Context& c);
}  // namespace layered_ac3

namespace layered {
namespace {

using namespace layered_ac3;

constexpr u32 kGp = 0x005F59F0u;

void AcInputUpdate(lifted::Context& c) { OnAcInputUpdate(c, F_00167878); }
void AcPitchUpdate(lifted::Context& c) { OnAcPitchUpdate(c, F_0016E188); }
void AcTurnUpdate(lifted::Context& c) { OnAcTurnUpdate(c, F_001709F8); }
void AcMoveUpdate(lifted::Context& c) { OnAcMoveUpdate(c, F_00170CA8); }
void CameraUpdate(lifted::Context& c) { OnCameraUpdate(c, F_001968F0); }
void ReticleDraw(lifted::Context& c) { OnReticleDraw(c, F_001274B0); }
void AimPoint(lifted::Context& c) { OnAimPoint(c, F_001773B8); }
void PauseMenu(lifted::Context& c) { OnPauseMenu(c, F_002727E8); }
void MapScreen(lifted::Context& c) { OnMapScreen(c, F_0010E3B0); }

}  // namespace

void RegisterAc3Mouse() {
    MouseCameraConfig cfg{};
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
    cfg.human_count_addr = kGp - 0x41ECu;  // 0x005F1804
    cfg.pad_base = 0x005B01A0u;
    cfg.ra_ac_move = {0x00165530u, 0x00165F70u, 0x00170BCCu};
    cfg.ra_arm_aim = {0x0017A2D4u, 0x0017A34Cu, 0x0017A5C4u, 0x0017A830u};

    ConfigureMouseCamera(cfg);
    ps2host::Override(0x00167878u, AcInputUpdate, "AC3 native mouse capture & weapon bindings, controller layouts");
    ps2host::Override(0x0016E188u, AcPitchUpdate, "AC3 native raw mouse camera yaw/pitch control");
    ps2host::Override(0x001709F8u, AcTurnUpdate, "AC3 mouse free camera: the AC follows it, analog right stick");
    ps2host::Override(0x00170CA8u, AcMoveUpdate, "AC3 analog left stick");
    ps2host::Override(0x001968F0u, CameraUpdate, "AC3 mouse free camera");
    ps2host::Override(0x001274B0u, ReticleDraw, "AC3 native mouse camera: align targeting reticle with displayed frame");
    ps2host::Override(0x001773B8u, AimPoint, "AC3 native mouse camera: keep the arms steady");
    ps2host::Override(0x002727E8u, PauseMenu, "AC3 pause menu: release mouse capture");
    ps2host::Override(0x0010E3B0u, MapScreen, "AC3 map overlay: release mouse capture");
}

}  // namespace layered
