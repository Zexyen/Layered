// Armored Core 3 (SLUS_204.35): high frame rates (port/high_fps.h).
// docs/FINDINGS.md "High FPS" has how each address was found.

#include "high_fps.h"
#include "widescreen.h"
#include <algorithm>

#include "ps2rt/generated.h"

namespace layered_ac3 {
void F_00128FB8(lifted::Context& c);
void F_00137058(lifted::Context& c);
void F_0013A998(lifted::Context& c);
void F_00140080(lifted::Context& c);
void F_001549D0(lifted::Context& c);
void F_001158B8(lifted::Context& c);
void F_00158CE8(lifted::Context& c);
void F_001BF358(lifted::Context& c);
void F_0025D6A8(lifted::Context& c);
void F_00261230(lifted::Context& c);
void F_00264380(lifted::Context& c);
void F_00267D98(lifted::Context& c);
void F_0026F980(lifted::Context& c);
void F_002D8CC8(lifted::Context& c);
}  // namespace layered_ac3

namespace layered {
namespace {

namespace hf = high_fps;
using namespace layered_ac3;

constexpr u32 kGp = 0x005F59F0u;
constexpr u32 kGame = 0x005B5690u;       // +0x08 players (link), +0x13 loading, +0x1F pause
constexpr u32 kSteps = kGp - 0x5770u;    // the game's step counter (++ at 0x0027209C)

u32 Read32(u32 at) {
    u32 v = 0;
    generated::RamLoad(at, &v);
    return v;
}
u16 Read16(u32 at) {
    u16 v = 0;
    generated::RamLoad(at, &v);
    return v;
}
u8 Read8(u32 at) {
    u8 v = 0;
    generated::RamLoad(at, &v);
    return v;
}

// The bones F_0025F2F8 copies +0x40 -> +0x00 for the kick, its walk over the
// object lists (objects stride 0x180, +0x02 bit 0 off, +0x04 bones at +0xA0,
// bones stride 0x100, +0xB8 off).
void Bones(u32 object, bool flags, std::vector<u32>& out) {
    if (flags && Read16(object + 2) & 1) return;
    const u32 count = Read16(object + 4), bones = Read32(object + 0xA0);
    for (u32 i = 0; i < count; ++i)
        if (!Read8(bones + i * 0x100u + 0xB8)) out.push_back(bones + i * 0x100u + 0x40);
}

void Matrices(std::vector<u32>& out, u32& layout) {
    layout = 0;   // (the bones stay where they are for the mission)
    const u32 map = Read32(kGp - 0x42DC);
    const struct {
        u32 base, count;
    } lists[] = {{Read32(kGp - 0x5768), Read16(map)},       // scene
                 {Read32(kGp - 0x5764), Read16(map + 2)},   // props
                 {Read32(kGp - 0x5760), u32(std::max<s16>(0, s16(Read16(0x005B0660u))))}};   // enemies
    for (const auto& list : lists)
        for (u32 i = 0; i < list.count; ++i) Bones(list.base + i * 0x180u, true, out);
    const s32 acs = s32(Read32(kGp - 0x41F0));
    for (s32 i = 0; i < acs; ++i) {
        const u32 ac = 0x005C0F00u + u32(i) * 0x180u, part = Read16(ac + 0x118);
        Bones(ac, false, out);
        for (u32 table = 0; table < 9; ++table) Bones(0x005C1500u + table * 0x600u + part * 0x180u, false, out);
    }
    for (u32 i = 0; i < 16; ++i) Bones(0x005C82A0u + i * 0x180u, false, out);
}

bool Eligible() {
    return s8(Read8(kGame + 0x08)) < 2 && !Read8(kGame + 0x13) && !Read8(kGame + 0x1F) &&
           Read32(kGp - 0x422C) == 1;   // one view (not split screen)
}

u32 Ra(const lifted::Context& c) { return u32(c.r[31]); }

void FrameStart(lifted::Context& c) {
    // The pad poll is the frame's first; on a picture between steps it is not
    // read (its edges then stay as at 60).
    if (Ra(c) == 0x00271680u) {
        hf::FrameStart(Eligible());
        if (hf::Skipping()) return;
    }
    F_0026F980(c);
}

void StepGate(lifted::Context& c) {
    // fp = 0 is the game's own "draw, don't step" (link play's wait).
    if (hf::Skipping()) {
        c.r[30] = 0;
        return;
    }
    F_00128FB8(c);
}

void AfterSteps(lifted::Context& c) {
    // It runs the tasks' updates (fades step here); their draws (0x00158D58)
    // run on every picture, as in the game's own fp = 0 path.
    if (Ra(c) == 0x00271DDCu) {
        hf::AfterSteps(Read32(kSteps) + (c.r[30] != 0));
        if (hf::Skipping()) return;
    }
    F_00158CE8(c);
}

void Draw(lifted::Context& c) {
    if (Ra(c) == 0x00271E28u) return hf::Draw(c, F_00267D98);
    F_00267D98(c);
}

void Kick(lifted::Context& c) {
    if (Ra(c) == 0x0026F970u) return hf::Kick(c, F_00264380);
    F_00264380(c);
}

#define STEP_ONLY(fn, ra)                                     \
    void Step_##fn(lifted::Context& c) {                       \
        if (Ra(c) == ra) return hf::StepOnly(c, F_##fn);      \
        F_##fn(c);                                            \
    }
STEP_ONLY(00137058, 0x00271E00u)   // sound (SIF RPCs)
STEP_ONLY(0013A998, 0x00271E08u)   // sound / BGM
STEP_ONLY(001549D0, 0x00271DF8u)   // eases a quarter of the way a call
#undef STEP_ONLY

void AcDraws(lifted::Context& c) {
    if (Ra(c) == 0x00271EA4u) return hf::KeepOnSkip(c, F_001158B8, {{0x01E52500u, 0x01E58C00u}});
    F_001158B8(c);
}
void HudTimer1(lifted::Context& c) {
    if (Ra(c) == 0x00271F54u) return hf::KeepOnSkip(c, F_001BF358, {{kGp - 0x35C4, kGp - 0x35C0}});
    F_001BF358(c);
}
// The mission HUD, also widescreen's scope (one override for both).
constexpr auto HudDraw = widescreen::ScopedOverride<0x00140080u, F_00140080, widescreen::Draw::kHud>;
void HudTimer2(lifted::Context& c) {
    if (Ra(c) == 0x00271FE8u) return hf::KeepOnSkip(c, HudDraw, {{0x004B82F0u, 0x004B82F4u}});
    HudDraw(c);
}

void SlotCopy(lifted::Context& c) { hf::SlotCopy(c, F_0025D6A8); }
void Flip(lifted::Context& c) { hf::Flip(c, F_00261230, Ra(c) == 0x002720E0u); }
void SyncV(lifted::Context& c) { hf::SyncV(c, F_002D8CC8); }

}  // namespace

void RegisterAc3HighFps() {
    hf::Configure({kGp - 0x42F0, -0x40, Matrices, 0x00559980u, kGp - 0x50BC, {0x002DA730u, 0x002DA7D0u}});
    ps2host::Override(0x002D8CC8u, SyncV, "AC3 high fps: sceGsSyncV blank");
    ps2host::Override(0x00261230u, Flip, "AC3 high fps: 60 outside the mission loop");
    ps2host::Override(0x00264380u, Kick, "AC3 high fps: place camera and bones around the list kick");
    ps2host::Override(0x0026F980u, FrameStart, "AC3 high fps: frame start, pad poll once a step");
    ps2host::Override(0x00128FB8u, StepGate, "AC3 high fps: step gate (fp)");
    ps2host::Override(0x00158CE8u, AfterSteps, "AC3 high fps: steps counted, task updates once a step");
    ps2host::Override(0x00267D98u, Draw, "AC3 high fps: picture");
    ps2host::Override(0x0025D6A8u, SlotCopy, "AC3 high fps: camera between steps");
    ps2host::Override(0x00137058u, Step_00137058, "AC3 high fps: sound once a step");
    ps2host::Override(0x0013A998u, Step_0013A998, "AC3 high fps: BGM once a step");
    ps2host::Override(0x001549D0u, Step_001549D0, "AC3 high fps: easing once a step");
    ps2host::Override(0x001158B8u, AcDraws, "AC3 high fps: the ACs' draw state kept between steps");
    ps2host::Override(0x001BF358u, HudTimer1, "AC3 high fps: HUD timer kept between steps");
    ps2host::Override(0x00140080u, HudTimer2, "AC3 high fps: HUD timer kept between steps");
}

}  // namespace layered
