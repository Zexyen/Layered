#include "widescreen.h"

namespace layered_ac3 {
void F_002E6858(lifted::Context& c);
void F_0026C450(lifted::Context& c);
void F_00161018(lifted::Context& c);
void F_001D45F8(lifted::Context& c);
void F_00261440(lifted::Context& c);
void F_002615B0(lifted::Context& c);
void F_0027F8A8(lifted::Context& c);
void F_00140080(lifted::Context& c);
void F_0013E4E8(lifted::Context& c);
void F_002725A0(lifted::Context& c);
void F_00158D58(lifted::Context& c);
void F_0012B130(lifted::Context& c);
void F_0013B208(lifted::Context& c);
void F_002728F0(lifted::Context& c);
}  // namespace layered_ac3

namespace layered {
namespace {

using namespace layered_ac3;
using ps2host::hud::Anchor;
using widescreen::Draw;
using widescreen::ScopedOverride;
using widescreen::InlineScopedOverride;

// SLUS_204.35 (docs/FINDINGS.md "Widescreen").
constexpr u32 kMainProjection = 0x00427480u;     // gameplay and cutscenes, rebuilt each frame
constexpr u32 kFrontEndCamera = 0x002C4C18u;     // return into F_002C4A80: title / menu / garage cameras

void ViewScreenMatrix(lifted::Context& c) {
    // Offscreen ones (0x00427500 ay -1, the 0x01C1xxxx render targets) stay.
    // shortcut: the pad camera 0x0048E350 (F_0010E320, built once a mission) stays 4:3, widen it if it is ever seen.
    widescreen::ViewScreenMatrix(c, F_002E6858, u32(c.r[4]) == kMainProjection || u32(c.r[31]) == kFrontEndCamera);
}
void CullFrustum(lifted::Context& c) { widescreen::CullFrustum(c, F_0026C450, 0x005F1780u); }   // gp-0x4270
void Movie(lifted::Context& c) { widescreen::Movie(c, F_00161018); }
void SendSpr(lifted::Context& c) { widescreen::Send(c, F_00261440); }
void SendRam(lifted::Context& c) { widescreen::Send(c, F_002615B0); }
void MenuSend(lifted::Context& c) { widescreen::MenuSend(c, F_0027F8A8, 0x005F1A20u, 0x005F1A28u); }

// The HUD's corners: its script (AP, radar, ammo) by the third it lies in.
constexpr std::pair<const char*, Anchor> kHudAnchors[] = {
    {"hud.140080.140080.TL", Anchor::kLeft},  {"hud.140080.140080.ML", Anchor::kLeft},
    {"hud.140080.140080.BL", Anchor::kLeft},  {"hud.140080.140080.TR", Anchor::kRight},
    {"hud.140080.140080.MR", Anchor::kRight}, {"hud.140080.140080.BR", Anchor::kRight},
};

}  // namespace

void RegisterAc3Widescreen() {
    ps2host::Override(0x002E6858u, ViewScreenMatrix, "AC3 widescreen: Hor+ projection (sceVu0ViewScreenMatrix)");
    ps2host::Override(0x0026C450u, CullFrustum, "AC3 widescreen: cull frustum for the wider view");
    ps2host::Override(0x00161018u, Movie, "AC3 widescreen: movies at 4:3");
    ps2host::Override(0x001D45F8u, ScopedOverride<0x001D45F8u, F_001D45F8, Draw::kMenu>, "AC3 widescreen: embedded MPEG sprite");
    ps2host::Override(0x00261440u, SendSpr, "AC3 widescreen: 2D GIF send (scratchpad)");
    ps2host::Override(0x002615B0u, SendRam, "AC3 widescreen: 2D GIF send (RAM)");
    ps2host::Override(0x0027F8A8u, MenuSend, "AC3 widescreen: front-end 2D GIF send");
    // The mission HUD (0x00140080) is scoped by ac3_high_fps.cpp's override of it.
    ps2host::Override(0x0013E4E8u, ScopedOverride<0x0013E4E8u, F_0013E4E8, Draw::kHud>, "AC3 widescreen: MESSAGE box");
    ps2host::Override(0x002725A0u, ScopedOverride<0x002725A0u, F_002725A0, Draw::kMarker>, "AC3 widescreen: 3D markers");
    ps2host::Override(0x00158D58u, ScopedOverride<0x00158D58u, F_00158D58, Draw::kMarker>, "AC3 widescreen: 3D markers");
    ps2host::Override(0x0012B130u, ScopedOverride<0x0012B130u, F_0012B130, Draw::kMarker>, "AC3 widescreen: 3D markers");
    // The briefing's emitters write the GIF's DMA registers themselves.
    ps2host::Override(0x0013B208u, InlineScopedOverride<0x0013B208u, F_0013B208, Draw::kMenu>, "AC3 widescreen: briefing");
    ps2host::Override(0x002728F0u, ScopedOverride<0x002728F0u, F_002728F0, Draw::kMenu>, "AC3 widescreen: pause menu");
    widescreen::SetHudGame(kHudAnchors, std::size(kHudAnchors));
    widescreen::EnableMenuPath2();
}

}  // namespace layered
