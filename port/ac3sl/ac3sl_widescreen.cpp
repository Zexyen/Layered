#include "widescreen.h"

namespace layered_ac3sl {
void F_0031D950(lifted::Context& c);
void F_00193F40(lifted::Context& c);
void F_002992A8(lifted::Context& c);
void F_00147AB0(lifted::Context& c);
void F_00189A80(lifted::Context& c);
void F_00189BE8(lifted::Context& c);
void F_001F76C0(lifted::Context& c);
void F_002E8B68(lifted::Context& c);
void F_002F9BC8(lifted::Context& c);
void F_002EEEF0(lifted::Context& c);
void F_002F7EE0(lifted::Context& c);
void F_002F83F8(lifted::Context& c);
void F_002F1DF8(lifted::Context& c);
void F_002F7C48(lifted::Context& c);
void F_002F75F8(lifted::Context& c);
void F_002F77C8(lifted::Context& c);
void F_001A79C0(lifted::Context& c);
void F_002ED170(lifted::Context& c);
void F_00189C48(lifted::Context& c);
void F_001AD2C0(lifted::Context& c);
}  // namespace layered_ac3sl

namespace layered {
namespace {

using namespace layered_ac3sl;
using ps2host::hud::Anchor;
using widescreen::Draw;
using widescreen::ScopedOverride;

// SLUS_206.44 (docs/FINDINGS.md "Widescreen").
constexpr u32 kMainProjection = 0x0035F400u;     // gameplay and cutscenes, rebuilt each frame
constexpr u32 kMenuCamera = 0x00276970u;         // return into F_002767D8: title / menu / garage / briefing cameras

void ViewScreenMatrix(lifted::Context& c) {
    // Offscreen ones (env map 0x005C9090/9190, shadows 0x005CA880, ay -1 0x0035F780 / 0x004E9C00,
    // the menu env map on the stack) stay.
    // shortcut: 0x003A9FD0 (F_0019F9B8, built once) and the HUD inset F_00198CD8 stay 4:3, unseen so far.
    widescreen::ViewScreenMatrix(c, F_0031D950, u32(c.r[4]) == kMainProjection || u32(c.r[31]) == kMenuCamera);
}
void CullFrustum(lifted::Context& c) { widescreen::CullFrustum(c, F_00193F40, 0x0059CF18u); }   // gp-0x50D8
void Movie(lifted::Context& c) { widescreen::Movie(c, F_002992A8); }
void SendSpr(lifted::Context& c) { widescreen::Send(c, F_00189A80); }
void SendRam(lifted::Context& c) { widescreen::Send(c, F_00189BE8); }
void MenuSend(lifted::Context& c) { widescreen::MenuSend(c, F_001F76C0, 0x0059D760u, 0x0059D768u); }
// The lock-marker loop (F_002ED170) projects each target's a2 = entry+0x30
// here, then keeps its smoothed GS point at entry+0x70/+0x74 and draws around it.
void ProjectPoint(lifted::Context& c) {
    if (u32(c.r[31]) == 0x002ED238u) widescreen::MarkerAnchor(u32(c.r[6]) + 0x40u);
    F_00189C48(c);
}

// The HUD's corners: the radar and weapon lists right, the layout list's
// gauges (AP, energy, boost, radar frame) by the third they lie in. In split
// screen player 1's radar and weapon list end at the middle and stay there.
constexpr std::pair<const char*, Anchor> kHudAnchors[] = {
    {"hud.2E8B68.2EEEF0.TR", Anchor::kRight}, {"hud.2E8B68.2EEEF0.MR", Anchor::kRight},
    {"hud.2E8B68.2EEEF0.BR", Anchor::kRight}, {"hud.2E8B68.2F7EE0.", Anchor::kRight},
    {"hud.2E8B68.2F83F8.TR", Anchor::kRight}, {"hud.2E8B68.2F83F8.MR", Anchor::kRight},
    {"hud.2E8B68.2F9BC8.TL", Anchor::kLeft}, {"hud.2E8B68.2F9BC8.ML", Anchor::kLeft},
    {"hud.2E8B68.2F9BC8.BL", Anchor::kLeft}, {"hud.2E8B68.2F9BC8.TR", Anchor::kRight},
    {"hud.2E8B68.2F9BC8.MR", Anchor::kRight}, {"hud.2E8B68.2F9BC8.BR", Anchor::kRight},
};

}  // namespace

void RegisterAc3SlWidescreen() {
    ps2host::Override(0x0031D950u, ViewScreenMatrix, "Silent Line widescreen: Hor+ projection (sceVu0ViewScreenMatrix)");
    ps2host::Override(0x00193F40u, CullFrustum, "Silent Line widescreen: cull frustum for the wider view");
    ps2host::Override(0x002992A8u, Movie, "Silent Line widescreen: movies at 4:3");
    ps2host::Override(0x00147AB0u, ScopedOverride<0x00147AB0u, F_00147AB0, Draw::kMenu>, "Silent Line widescreen: embedded MPEG sprite");
    ps2host::Override(0x00189A80u, SendSpr, "Silent Line widescreen: 2D GIF send (scratchpad)");
    ps2host::Override(0x00189BE8u, SendRam, "Silent Line widescreen: 2D GIF send (RAM)");
    ps2host::Override(0x001F76C0u, MenuSend, "Silent Line widescreen: menu 2D GIF send");
    ps2host::Override(0x002E8B68u, ScopedOverride<0x002E8B68u, F_002E8B68, Draw::kHud>, "Silent Line widescreen: mission HUD");
    ps2host::Override(0x002F9BC8u, ScopedOverride<0x002F9BC8u, F_002F9BC8, Draw::kHud>, "Silent Line widescreen: HUD layout list");
    ps2host::Override(0x002EEEF0u, ScopedOverride<0x002EEEF0u, F_002EEEF0, Draw::kHud>, "Silent Line widescreen: HUD radar");
    ps2host::Override(0x002F7EE0u, ScopedOverride<0x002F7EE0u, F_002F7EE0, Draw::kHud>, "Silent Line widescreen: HUD weapons");
    ps2host::Override(0x002F83F8u, ScopedOverride<0x002F83F8u, F_002F83F8, Draw::kHud>, "Silent Line widescreen: split-screen HUD weapons");
    ps2host::Override(0x002F1DF8u, ScopedOverride<0x002F1DF8u, F_002F1DF8, Draw::kHud>, "Silent Line widescreen: MESSAGE box");
    ps2host::Override(0x002F7C48u, ScopedOverride<0x002F7C48u, F_002F7C48, Draw::kCockpit>, "Silent Line widescreen: cockpit");
    ps2host::Override(0x002F75F8u, ScopedOverride<0x002F75F8u, F_002F75F8, Draw::kOffscreen>, "Silent Line widescreen: cockpit display texture, cleared");
    ps2host::Override(0x002F77C8u, ScopedOverride<0x002F77C8u, F_002F77C8, Draw::kOffscreen>, "Silent Line widescreen: cockpit display texture");
    ps2host::Override(0x001A79C0u, ScopedOverride<0x001A79C0u, F_001A79C0, Draw::kMarker>, "Silent Line widescreen: 3D markers");
    ps2host::Override(0x002ED170u, ScopedOverride<0x002ED170u, F_002ED170, Draw::kMarker>, "Silent Line widescreen: lock markers");
    ps2host::Override(0x00189C48u, ProjectPoint, "Silent Line widescreen: a lock marker's anchor");
    ps2host::Override(0x001AD2C0u, ScopedOverride<0x001AD2C0u, F_001AD2C0, Draw::kMenu>, "Silent Line widescreen: pause menu");
    widescreen::SetHudGame(kHudAnchors, std::size(kHudAnchors));
    widescreen::EnableMenuPath2();
}

}  // namespace layered
