#ifndef LAYERED_HIGH_FPS_H
#define LAYERED_HIGH_FPS_H

/*
 * High frame rates (the FRAME RATE setting: 60, 120, display) for Armored
 * Core 3 and Silent Line, on the engine's ps2host/high_fps.h. Both games run
 * a mission at one step and one picture a loop, and both have the game's own
 * "draw without stepping" path (link play waiting for the other console): a
 * picture between steps takes that path, so everything in a step runs as at
 * 60 by construction. Menus, garage, loading and movies stay at 60.
 *
 * Both draw a frame's display list at the next frame's start, and the list
 * reads by address (DMA REF) the view slot's half for the camera and the
 * objects' matrices (AC3: bones +0x00, Silent Line: matrix pool 2 copied to
 * pool 3). So for a picture between steps those are placed between the last
 * two steps right around that kick and put back right after it: the steps
 * never see a placed value. docs/FINDINGS.md "High FPS" has the addresses.
 */

#include <initializer_list>
#include <vector>

#include "ps2host/host.h"

namespace layered::high_fps {

struct Game {
    // The view slots' table pointer (count at +4): stride 0x1A0, +0 the half
    // the last step wrote, ViewProj / View / InvRot at +0x20 / +0xA0 / +0x120
    // + half * 0x40 - the last step's and the one before's.
    u32 slots;
    // Where the kick reads a matrix from, against the address `matrices`
    // gives (AC3: the bone's +0x00 copy of the step's +0x40).
    int placed_offset;
    // The matrices (64 bytes) the step just made; `layout` changes when their
    // addresses may now hold other things (then nothing is blended).
    void (*matrices)(std::vector<u32>& out, u32& layout);
    // The sprites the draw places itself (effects): the list's pointers and
    // where its count is. A sprite's +0x1C is the matrix it hangs from.
    u32 sprites, sprite_count;
    // The heads of sceGsSyncV's two loops that poll INTC_STAT for the blank
    // (without and with a vsync flag).
    u32 blank_polls[2];
    // Further than this in a step (the game's units): a cut, not motion.
    float cut = 50.0f;
};

void Configure(const Game& game);

// The hooks, in a mission frame's order (each game's overrides call them).

/* The list kick at the frame's start: what it reads placed between the
   steps for the picture the last frame drew, `kick` run, put back. */
void Kick(lifted::Context& c, ps2host::GuestFunction kick);
/* The frame's start (after the kick): whether this frame steps. Not
   `eligible` (link play, split screen, pause, loading): 60. */
void FrameStart(bool eligible);
/* This frame draws without stepping. */
bool Skipping();
/* After the steps, before the draw: `steps_so_far` is the game's own step
   counter with this frame's step in it. */
void AfterSteps(u32 steps_so_far);
/* The mission's draw (the picture's hook around it). */
void Draw(lifted::Context& c, ps2host::GuestFunction draw);
/* The draw's copy of a view slot's half into the camera matrices
   (a0 view, a1 destination, a2 kind, a3 0 = the last step's half). */
void SlotCopy(lifted::Context& c, ps2host::GuestFunction copy);

/* `fn`, only on frames that step (once-a-frame logic that moves the game). */
void StepOnly(lifted::Context& c, ps2host::GuestFunction fn);
/* `fn` (it draws) on every picture, its state in `keep` kept as the step
   left it on pictures between steps (HUD timers). */
struct Range {
    u32 begin, end;
};
void KeepOnSkip(lifted::Context& c, ps2host::GuestFunction fn, std::initializer_list<Range> keep);

/* The game's flip: back to 60 when it is not the mission loop's. */
void Flip(lifted::Context& c, ps2host::GuestFunction flip, bool mission);
/* sceGsSyncV: the engine's blank (back to 60 when the game's frames stop). */
void SyncV(lifted::Context& c, ps2host::GuestFunction sync);

// For the test: a to b, t of the way, every value (rows blended as they
// are: a step's turn is small); false when the position moved further than `cut`.
bool Between(const float* a, const float* b, float t, float cut, float* out);
// Whether the camera cut between the two halves of a view (View matrices).
bool CameraCut(const float* view_a, const float* view_b, float cut);

}  // namespace layered::high_fps

#endif  // LAYERED_HIGH_FPS_H
