#include "high_fps.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <unordered_map>


#include "ps2host/high_fps.h"
#include "ps2rt/generated.h"

namespace layered::high_fps {
namespace {

using Matrix = std::array<float, 16>;

struct Snapshot {
    std::vector<u32> at;
    std::vector<Matrix> m;
    u32 layout = 0;
    bool valid = false;
};

struct Placed {
    u32 at;
    std::array<u8, 64> was, placed;
};

Game g_game{};
bool g_on = false;        // a mission frame the hooks run in
bool g_skip = false;      // this frame draws without stepping
bool g_in_draw = false;
bool g_cut = false;       // the camera cut in the last step: the picture as the step left it
float g_t = 1.0f;         // the last draw's place between the steps (1: the last step)
std::vector<u32> g_views; // the views the draw copied its camera from
Snapshot g_before, g_last;
std::vector<Placed> g_placed;

u32 Read32(u32 at) {
    u32 v = 0;
    generated::RamLoad(at, &v);
    return v;
}

const float* Floats(u32 at) { return reinterpret_cast<const float*>(generated::RamPointer(at, 64)); }

bool Blending() {
    static const bool blend = std::getenv("PS2HOST_HIGH_FPS_NO_BLEND") == nullptr;
    return blend && g_t < 1.0f && ps2host::HighFpsActive();
}

void Put(u32 at, const float* m) {
    u8* p = generated::RamPointer(at, 64);
    if (!p) return;
    Placed placed{at, {}, {}};
    std::memcpy(placed.was.data(), p, 64);
    std::memcpy(p, m, 64);
    std::memcpy(placed.placed.data(), p, 64);
    g_placed.push_back(placed);
}

/* Back as the steps left it - where it is still as placed. */
void PutBack() {
    for (auto it = g_placed.rbegin(); it != g_placed.rend(); ++it) {
        u8* p = generated::RamPointer(it->at, 64);
        if (p && std::memcmp(p, it->placed.data(), 64) == 0) std::memcpy(p, it->was.data(), 64);
    }
    g_placed.clear();
}

void Forget() {
    g_before.valid = g_last.valid = false;
    g_t = 1.0f;
    g_views.clear();
}

void Leave(const char* why) {
    PutBack();
    Forget();
    ps2host::HighFpsLeave(why);
    g_on = g_skip = false;
}

void TakeDown() {
    std::swap(g_before, g_last);
    g_last.at.clear();
    g_last.m.clear();
    g_game.matrices(g_last.at, g_last.layout);
    g_last.m.resize(g_last.at.size());
    for (size_t i = 0; i < g_last.at.size(); ++i)
        if (const float* p = Floats(g_last.at[i])) std::memcpy(g_last.m[i].data(), p, 64);
    g_last.valid = true;
}

void PlaceTransforms(float t) {
    if (!g_before.valid || !g_last.valid || g_before.layout != g_last.layout) return;
    const bool same = g_before.at == g_last.at;
    std::unordered_map<u32, size_t> index;
    if (!same)
        for (size_t i = 0; i < g_before.at.size(); ++i) index.emplace(g_before.at[i], i);
    Matrix between;
    for (size_t i = 0; i < g_last.at.size(); ++i) {
        size_t k = i;
        if (!same) {
            const auto it = index.find(g_last.at[i]);
            if (it == index.end()) continue;
            k = it->second;
        }
        const Matrix& a = g_before.m[k];
        const Matrix& b = g_last.m[i];
        if (a == b || !Between(a.data(), b.data(), t, g_game.cut, between.data())) continue;
        Put(u32(s64(g_last.at[i]) + g_game.placed_offset), between.data());
    }
}

/* The view slots' halves the kick reads, between the last two steps. */
void PlaceCamera(float t) {
    const u32 table = Read32(g_game.slots), count = Read32(g_game.slots + 4);
    Matrix between;
    for (u32 view : g_views) {
        if (view >= count) continue;
        const u32 slot = table + view * 0x1A0u;
        const u32 half = Read32(slot) & 0xFF ? 0x40u : 0u;
        for (u32 kind : {0x20u, 0xA0u, 0x120u}) {
            const float* a = Floats(slot + kind + (0x40u - half));
            const float* b = Floats(slot + kind + half);
            if (!a || !b) continue;
            Between(a, b, t, INFINITY, between.data());
            Put(slot + kind + half, between.data());
        }
    }
}

}  // namespace

bool Between(const float* a, const float* b, float t, float cut, float* out) {
    float moved = 0.0f;
    for (int k = 12; k < 15; ++k) moved += (b[k] - a[k]) * (b[k] - a[k]);
    if (!(std::sqrt(moved) <= cut)) return false;
    // shortcut: the rows are blended as they are, not turned (a step's turn
    // is a few degrees: they shorten by well under 1%); turn them if a fast
    // spin ever shows a thing shrinking.
    for (int k = 0; k < 16; ++k) out[k] = a[k] + t * (b[k] - a[k]);   // (a projection's w column too)
    return true;
}

bool CameraCut(const float* a, const float* b, float cut) {
    // The eye from a view's rows (p * R + t = 0): -t * R^T.
    float d = 0.0f;
    for (int j = 0; j < 3; ++j) {
        float ea = 0.0f, eb = 0.0f;
        for (int k = 0; k < 3; ++k) {
            ea -= a[12 + k] * a[4 * j + k];
            eb -= b[12 + k] * b[4 * j + k];
        }
        d += (eb - ea) * (eb - ea);
    }
    if (!(std::sqrt(d) <= cut)) return true;
    for (int j = 0; j < 3; ++j) {
        const float dot = a[4 * j] * b[4 * j] + a[4 * j + 1] * b[4 * j + 1] + a[4 * j + 2] * b[4 * j + 2];
        if (!(dot > 0.866f)) return true;   // turned more than 30 degrees in a step
    }
    return false;
}

void Configure(const Game& game) {
    g_game = game;
    ps2host::HighFpsGame engine;   // the rate, steps and picture time; the placing is ours (Kick)
    engine.adaptive_cap = false;   // Deimos's (AC2:AA) values
    engine.real_clock_steps = true;
    engine.settle = 16;
    ps2host::HighFpsConfigure(engine);
}

void Kick(lifted::Context& c, ps2host::GuestFunction kick) {
    if (g_on && !g_cut && Blending()) {
        PlaceCamera(g_t);
        PlaceTransforms(g_t);
    }
    kick(c);
    PutBack();
    g_t = 1.0f;
    g_views.clear();
}

void FrameStart(bool eligible) {
    PutBack();
    if (!eligible) {
        if (g_on) Leave("not a single-player mission picture");
        return;
    }
    g_on = true;
    ps2host::HighFpsFrameStart();
    g_skip = ps2host::HighFpsSteps(1, 1) == 0;
}

bool Skipping() { return g_on && g_skip; }

void AfterSteps(u32 steps_so_far) {
    if (!g_on) return;
    if (!ps2host::HighFpsFrameSteps(steps_so_far, 1)) return;
    if (ps2host::HighFpsActive())
        TakeDown();
    else
        g_before.valid = g_last.valid = false;
    ps2host::HighFpsStepped();
}

void Draw(lifted::Context& c, ps2host::GuestFunction draw) {
    if (!g_on) return draw(c);
    ps2host::HighFpsPicture();
    g_t = ps2host::HighFpsActive() ? std::clamp(ps2host::HighFpsPictureTime(), 0.0f, 1.0f) : 1.0f;
    g_views.clear();
    g_cut = false;
    g_in_draw = true;
    draw(c);
    g_in_draw = false;
}

void SlotCopy(lifted::Context& c, ps2host::GuestFunction copy) {
    const u32 view = u32(c.r[4]), dst = u32(c.r[5]), kind = u32(c.r[6]), which = u32(c.r[7]);
    copy(c);
    if (!g_in_draw || which != 0 || kind > 2 || !Blending()) return;
    const u32 table = Read32(g_game.slots), count = Read32(g_game.slots + 4);
    if (view >= count) return;
    if (std::find(g_views.begin(), g_views.end(), view) == g_views.end()) {
        g_views.push_back(view);
        const u32 slot = table + view * 0x1A0u, half = Read32(slot) & 0xFF ? 0x40u : 0u;
        const float* a = Floats(slot + 0xA0u + (0x40u - half));
        const float* b = Floats(slot + 0xA0u + half);
        if (a && b && CameraCut(a, b, g_game.cut)) g_cut = true;
    }
    if (g_cut || dst >= 0x01F00000u) return;   // (a copy on the stack: not put back)
    const u32 slot = table + view * 0x1A0u, half = Read32(slot) & 0xFF ? 0x40u : 0u;
    const u32 base = 0x20u + kind * 0x80u;
    const float* a = Floats(slot + base + (0x40u - half));
    const float* b = Floats(slot + base + half);
    Matrix between;
    if (!a || !b) return;
    Between(a, b, g_t, INFINITY, between.data());
    Put(dst, between.data());
}

void StepOnly(lifted::Context& c, ps2host::GuestFunction fn) {
    if (!Skipping()) fn(c);
}

void KeepOnSkip(lifted::Context& c, ps2host::GuestFunction fn, std::initializer_list<Range> keep) {
    if (!Skipping()) return fn(c);
    std::vector<std::vector<u8>> saved;
    for (const Range& r : keep) {
        const u8* p = generated::RamPointer(r.begin, r.end - r.begin);
        saved.emplace_back(p, p ? p + (r.end - r.begin) : p);
    }
    fn(c);
    size_t i = 0;
    for (const Range& r : keep) {
        const std::vector<u8>& s = saved[i++];
        if (u8* p = generated::RamPointer(r.begin, r.end - r.begin); p && !s.empty()) std::memcpy(p, s.data(), s.size());
    }
}

void Flip(lifted::Context& c, ps2host::GuestFunction flip, bool mission) {
    if (!mission && (g_on || ps2host::HighFpsActive())) Leave("left the mission loop");
    flip(c);
}

void SyncV(lifted::Context& c, ps2host::GuestFunction sync) {
    // shortcut: its INTC_STAT poll is not an idle loop (AddIdleLoop moves
    // virtual time's blanks: the 60 runs' pictures changed), so real time
    // spins a core in it as before; add it for real time only if that costs.
    ps2host::HighFpsBlank();
    sync(c);
}

}  // namespace layered::high_fps
