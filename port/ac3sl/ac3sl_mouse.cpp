// Silent Line: Armored Core (SLUS_206.44): native raw mouse camera & weapon bindings (port/mouse_camera.h).

#include "mouse_camera.h"

#include "ps2host/run.h"

namespace layered_ac3sl {
void F_00110B10(lifted::Context& c);
void F_001166E8(lifted::Context& c);
void F_00118988(lifted::Context& c);
void F_0011AED0(lifted::Context& c);
void F_0011B598(lifted::Context& c);
void F_00122080(lifted::Context& c);
void F_0019FA78(lifted::Context& c);
void F_001AD188(lifted::Context& c);
void F_002EDB20(lifted::Context& c);
}  // namespace layered_ac3sl

namespace layered {
namespace {

using namespace layered_ac3sl;

constexpr u32 kGp = 0x005A1FF0u;

void AcInputUpdate(lifted::Context& c) { OnAcInputUpdate(c, F_001166E8); }
void AcPitchUpdate(lifted::Context& c) { OnAcPitchUpdate(c, F_00118988); }
void AcTurnUpdate(lifted::Context& c) { OnAcTurnUpdate(c, F_0011B598); }
void AcMoveUpdate(lifted::Context& c) { OnAcMoveUpdate(c, F_0011AED0); }
void CameraUpdate(lifted::Context& c) { OnCameraUpdate(c, F_00122080); }
void ReticleDraw(lifted::Context& c) { OnReticleDraw(c, F_002EDB20); }
void AimPoint(lifted::Context& c) { OnAimPoint(c, F_00110B10); }
void PauseMenu(lifted::Context& c) { OnPauseMenu(c, F_001AD188); }
void MapScreen(lifted::Context& c) { OnMapScreen(c, F_0019FA78); }

}  // namespace

void RegisterAc3SlMouse() {
    MouseCameraConfig cfg{};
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
    cfg.human_count_addr = kGp - 0x4D6Cu;  // 0x0059D284
    cfg.pad_base = 0x0035AEC0u;
    cfg.ra_ac_move = {0x00100830u, 0x001012A8u, 0x0011B820u};
    cfg.ra_arm_aim = {0x00114270u, 0x001142ECu, 0x0011457Cu, 0x00114810u};

    ConfigureMouseCamera(cfg);
    ps2host::Override(0x001166E8u, AcInputUpdate, "SL native mouse capture & weapon bindings, controller layouts");
    ps2host::Override(0x00118988u, AcPitchUpdate, "SL native raw mouse camera yaw/pitch control");
    ps2host::Override(0x0011B598u, AcTurnUpdate, "SL mouse free camera: the AC follows it, analog right stick");
    ps2host::Override(0x0011AED0u, AcMoveUpdate, "SL analog left stick");
    ps2host::Override(0x00122080u, CameraUpdate, "SL mouse free camera");
    ps2host::Override(0x002EDB20u, ReticleDraw, "SL native mouse camera: align targeting reticle with displayed frame");
    ps2host::Override(0x00110B10u, AimPoint, "SL native mouse camera: keep the arms steady");
    ps2host::Override(0x001AD188u, PauseMenu, "SL pause menu: release mouse capture");
    ps2host::Override(0x0019FA78u, MapScreen, "SL map overlay: release mouse capture");
}

}  // namespace layered
