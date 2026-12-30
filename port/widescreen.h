#ifndef LAYERED_WIDESCREEN_H
#define LAYERED_WIDESCREEN_H

#include <cstddef>
#include <utility>

#include "ps2host/host.h"
#include "ps2host/hud.h"

/* Widescreen for Armored Core 3 and Silent Line (the "aspect" setting): Hor+
   (Vert+ below 4:3) 3D at sceVu0ViewScreenMatrix, the 2D brought back to its
   4:3 shape in the GIF packets the game sends, movies shown at 4:3. At 4:3
   every hook calls the game's own code untouched. Shared by both games; the
   addresses are in ac3/ac3_widescreen.cpp and ac3sl/ac3sl_widescreen.cpp
   (docs/FINDINGS.md "Widescreen"). Ideas from Deimos' AC2:AA widescreen.cpp. */

namespace layered {
namespace widescreen {

/* How the 2D sent inside a scope is placed in the wider picture. */
enum class Draw {
    kNone,      // as the game drew it
    kHud,       // flat HUD: brought in to its anchor (ps2host::hud, F10 editor)
    kMarker,    // tied to the 3D (lock boxes, markers): sprites keep their place, brought to 4:3 about the anchor or each its centre
    kCockpit,   // a cockpit around the HUD: its sides move out with the HUD's corners, the middle stretches between them
    kOffscreen, // into a texture: as the game drew it, the scopes inside too
    kMenu,      // menus, titles, splash art: 4:3 in the middle; full-width fills and backdrops stay stretched
};

/* sceVu0ViewScreenMatrix(a0 m, f12 scrz, f13 ax, f14 ay, f15 cx, f16 cy, ...):
   `widen` an on-screen projection (else the original as called). */
void ViewScreenMatrix(lifted::Context& c, ps2host::GuestFunction original, bool widen);
/* The game's 4:3 cull frustum, built from 320/scrz and 224/scrz of the camera
   `*camera_pointer` (scrz at +0xEC): built for the wider view. */
void CullFrustum(lifted::Context& c, ps2host::GuestFunction original, u32 camera_pointer);
/* A blocking movie player: the picture at 4:3 while it plays. */
void Movie(lifted::Context& c, ps2host::GuestFunction original);
/* A GIF DMA send(a0 address, a1 qwc): the packet placed by the current scope. */
void Send(lifted::Context& c, ps2host::GuestFunction original);
/* A front-end GIF send of [*(table + 4 * *index), a0 end): placed as kMenu. */
void MenuSend(lifted::Context& c, ps2host::GuestFunction original, u32 table, u32 index);
/* Inside a kMarker scope: the marker drawn next is brought to 4:3 about the
   GS point (s32 x, y) at guest `anchor`, read as each sprite is sent. */
void MarkerAnchor(u32 anchor);
/* The game's HUD for ps2host::hud (anchors by "hud.<context>.<object>.<cell>"). */
void SetHudGame(const std::pair<const char*, ps2host::hud::Anchor>* defaults, std::size_t count);

/* A draw function's 2D placed as `kDraw`, named after it (the object) and the
   scope it runs in (the context). */
void Scoped(lifted::Context& c, ps2host::GuestFunction original, Draw draw, u32 object);
template <u32 kAddress, ps2host::GuestFunction kOriginal, Draw kDraw>
void ScopedOverride(lifted::Context& c) { Scoped(c, kOriginal, kDraw, kAddress); }
/* The same for draw code that kicks the GIF's DMA itself (inline register
   writes, no send function to hook): its transfers are placed as they go. */
void InlineScoped(lifted::Context& c, ps2host::GuestFunction original, Draw draw, u32 object);
template <u32 kAddress, ps2host::GuestFunction kOriginal, Draw kDraw>
void InlineScopedOverride(lifted::Context& c) { InlineScoped(c, kOriginal, kDraw, kAddress); }
/* Places 2D UI sprites sent via VIF1 DIRECT (PATH 2) when widescreen is active
   and the active XYOFFSET context matches the 640x224 screen field. */
void EnableMenuPath2();

/* Unit-test entry points (port/test_widescreen.cpp). */
void RewritePacketForTest(u32* words, u32 qwords, float sx, float sy, Draw draw, bool backdrop_art = false);
void FilterPath2PacketForTest(u32* words, u32 qwords, float sx, float sy, int ofx[2], int ofy[2]);

}  // namespace widescreen
}  // namespace layered

#endif  // LAYERED_WIDESCREEN_H
