// Silent Line: Armored Core (SLUS_206.44): high frame rates (port/high_fps.h).
// docs/FINDINGS.md "High FPS" has how each address was found.

#include <cstring>

#include "high_fps.h"
#include "ps2rt/generated.h"

namespace layered_ac3sl {
void F_00173FA0(lifted::Context& c);
void F_0017EF48(lifted::Context& c);
void F_00189848(lifted::Context& c);
void F_00191318(lifted::Context& c);
void F_00198320(lifted::Context& c);
void F_001A4610(lifted::Context& c);
void F_001A64D8(lifted::Context& c);
void F_001A6FE0(lifted::Context& c);
void F_002DD318(lifted::Context& c);
void F_002DD670(lifted::Context& c);
void F_002EB060(lifted::Context& c);
void F_0030F960(lifted::Context& c);
}  // namespace layered_ac3sl

namespace layered {
namespace {

namespace hf = high_fps;
using namespace layered_ac3sl;

constexpr u32 kGp = 0x005A1FF0u;
constexpr u32 kGame = 0x004D1A00u;   // +0x10 step flag, +0x12 loading, +0x1B mode, +0x20 pause, +0x50 loading flip
constexpr u32 kSteps = kGp - 0x4DC4u;   // the game's step counter (++ at 0x001A6EB0)

u32 Read32(u32 at) {
    u32 v = 0;
    generated::RamLoad(at, &v);
    return v;
}
u8 Read8(u32 at) {
    u8 v = 0;
    generated::RamLoad(at, &v);
    return v;
}

// Matrix pool 2 (the pool table *(gp-0x4D34), entry 2 {?, size, start, end}):
// every drawn object's world matrix for the step, copied to pool 3 for the
// kick. Bump-allocated each step from its start.
// shortcut: a pool that grew or shrank in the step (a shot, a kill) shows the
// step unblended, as its later slots moved; blend the source objects if
// firing ever looks jumpy.
void Matrices(std::vector<u32>& out, u32& layout) {
    const u32 pools = Read32(kGp - 0x4D34);
    const u32 begin = Read32(pools + 0x28), end = Read32(pools + 0x2C);
    layout = end - begin;
    if (end < begin || end - begin > 0x100000u) return;
    for (u32 at = begin; at + 64 <= end;) {
        float m[16];
        const u8* p = generated::RamPointer(at, 64);
        if (!p) return;
        std::memcpy(m, p, 64);
        const bool matrix = m[3] == 0.0f && m[7] == 0.0f && m[11] == 0.0f && m[15] == 1.0f;
        if (matrix) out.push_back(at);
        at += matrix ? 64 : 16;
    }
}

bool Eligible() {
    const u8 mode = Read8(kGame + 0x1B);
    return mode != 4 && mode != 5 && !Read8(kGame + 0x12) && !Read8(kGame + 0x20) && !Read8(kGame + 0x50) &&
           Read32(kGp - 0x5084) == 1;   // link play, loading, pause, split screen: 60
}

u32 Ra(const lifted::Context& c) { return u32(c.r[31]); }

void FrameStart(lifted::Context& c) {
    // The pad task; on a picture between steps it does not run (its edges
    // then stay as at 60).
    if (Ra(c) == 0x001A6B68u) {
        hf::FrameStart(Eligible());
        if (hf::Skipping()) return;
    }
    F_001A4610(c);
}

void StepGate(lifted::Context& c) {
    // GS+0x10 = 0 is the game's own "draw, don't step" (link play's wait).
    if (Ra(c) == 0x001A6B70u && hf::Skipping()) {
        u8* flag = generated::RamPointer(kGame + 0x10, 1);
        if (flag) *flag = 0;
        c.r[2] = 0;
        return;
    }
    F_001A6FE0(c);
}

void Draw(lifted::Context& c) {
    if (Ra(c) != 0x001A6E44u) return F_00191318(c);
    hf::AfterSteps(Read32(kSteps) + (Read8(kGame + 0x10) && !Read8(kGame + 0x20)));
    hf::Draw(c, F_00191318);
}

void Kick(lifted::Context& c) {
    if (Ra(c) == 0x001A6B60u) return hf::Kick(c, F_001A64D8);
    F_001A64D8(c);
}

#define STEP_ONLY(fn, ra)                                     \
    void Step_##fn(lifted::Context& c) {                      \
        if (Ra(c) == ra) return hf::StepOnly(c, F_##fn);      \
        F_##fn(c);                                            \
    }
STEP_ONLY(00173FA0, 0x001A6B80u)   // destroyed / mission-over checks
STEP_ONLY(0017EF48, 0x001A6E0Cu)   // eases a quarter of the way a call
STEP_ONLY(002DD670, 0x001A6E14u)   // sound
STEP_ONLY(002DD318, 0x001A6E1Cu)   // BGM volume
STEP_ONLY(002EB060, 0x001A6DF0u)   // the tasks' updates (fades; their draws, 0x002EB0D0, run every picture)
#undef STEP_ONLY

void SlotCopy(lifted::Context& c) { hf::SlotCopy(c, F_00198320); }
void Flip(lifted::Context& c) { hf::Flip(c, F_00189848, Ra(c) == 0x001A6AC4u); }
void SyncV(lifted::Context& c) { hf::SyncV(c, F_0030F960); }

}  // namespace

void RegisterAc3SlHighFps() {
    hf::Configure({kGp - 0x4F98, 0, Matrices, 0x00541120u, kGp - 0x3D34, {0x003113B0u, 0x00311450u}});
    ps2host::Override(0x0030F960u, SyncV, "SL high fps: sceGsSyncV blank");
    ps2host::Override(0x00189848u, Flip, "SL high fps: 60 outside the mission loop");
    ps2host::Override(0x001A64D8u, Kick, "SL high fps: place camera and pool 2 around the list kick");
    ps2host::Override(0x001A4610u, FrameStart, "SL high fps: frame start, pad task once a step");
    ps2host::Override(0x001A6FE0u, StepGate, "SL high fps: step gate (GS+0x10)");
    ps2host::Override(0x00191318u, Draw, "SL high fps: steps counted, picture");
    ps2host::Override(0x00198320u, SlotCopy, "SL high fps: camera between steps");
    ps2host::Override(0x00173FA0u, Step_00173FA0, "SL high fps: mission checks once a step");
    ps2host::Override(0x0017EF48u, Step_0017EF48, "SL high fps: easing once a step");
    ps2host::Override(0x002DD670u, Step_002DD670, "SL high fps: sound once a step");
    ps2host::Override(0x002DD318u, Step_002DD318, "SL high fps: BGM once a step");
    ps2host::Override(0x002EB060u, Step_002EB060, "SL high fps: task updates once a step");
}

}  // namespace layered
