// port/high_fps.cpp's blending and camera cuts:
//   cmake --build <dir> --target layered_high_fps_tests && <dir>/layered_high_fps_tests

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "high_fps.h"
#include "ps2host/high_fps.h"
#include "ps2host/run.h"
#include "ps2rt/generated.h"

using layered::high_fps::Between;
using layered::high_fps::CameraCut;

namespace {

// (not assert: RelWithDebInfo has NDEBUG)
#define CHECK(x) ((x) ? void(0) : (std::fprintf(stderr, "failed: %s (line %d)\n", #x, __LINE__), std::exit(1)))

// A view (row vectors, p * R + t) looking from `eye`, turned `yaw` about y.
void View(float yaw, const float eye[3], float* m) {
    const float c = std::cos(yaw), s = std::sin(yaw);
    const float r[9] = {c, 0, -s, 0, 1, 0, s, 0, c};
    for (int i = 0; i < 16; ++i) m[i] = 0;
    for (int j = 0; j < 3; ++j)
        for (int k = 0; k < 3; ++k) m[4 * j + k] = r[3 * j + k];
    for (int k = 0; k < 3; ++k) m[12 + k] = -(eye[0] * r[k] + eye[1] * r[3 + k] + eye[2] * r[6 + k]);
    m[15] = 1;
}

// A sprite's parent (a booster) rises a unit a step under a still camera: the
// draw sees it between the last two steps, and the steps never do.
constexpr u32 kSlots = 0x1000, kSlot = 0x2000, kList = 0x3000, kCount = 0x3100, kSprite = 0x3200, kParent = 0x4000,
              kCopy = 0x5000;
std::vector<u8> g_ram(32u << 20);
float g_seen = 0.0f;

template <typename T>
void Store(u32 at, T v) { std::memcpy(&g_ram[at], &v, sizeof v); }
float ParentY() {
    float v;
    std::memcpy(&v, &g_ram[kParent + 13 * 4], 4);
    return v;
}
void NoMatrices(std::vector<u32>&, u32& layout) { layout = 0; }
void NoCopy(lifted::Context&) {}
void DrawSprites(lifted::Context& c) {
    c.r[4] = 0, c.r[5] = kCopy, c.r[6] = 0, c.r[7] = 0;
    layered::high_fps::SlotCopy(c, NoCopy);
    g_seen = ParentY();
}

void SpriteParents() {
    namespace hf = layered::high_fps;
    setenv("PS2HOST_FRAME_RATE", "120", 1);
    ps2host::SetVirtualClock(true);     // (steps by the picture, not by real time)
    generated::ram_base = g_ram.data();
    float view[16];
    const float eye[3] = {0, 0, 0};
    View(0.0f, eye, view);
    for (u32 at = kSlot + 0x20; at < kSlot + 0x1A0; at += 0x40) std::memcpy(&g_ram[at], view, 64);
    std::memcpy(&g_ram[kParent], view, 64);
    Store(kSlots, kSlot), Store(kSlots + 4, 1u);
    Store(kList, kSprite), Store(kCount, 1u), Store(kSprite + 0x1C, kParent);
    hf::Configure({kSlots, 0, NoMatrices, kList, kCount});

    static lifted::Context c{};
    u32 steps = 0;
    int between = 0;
    for (int picture = 0; picture < 40; ++picture) {
        hf::FrameStart(true);
        if (!hf::Skipping()) Store(kParent + 13 * 4, float(++steps));
        hf::AfterSteps(steps);
        hf::Draw(c, DrawSprites);
        CHECK(ParentY() == float(steps));   // put back after the draw
        if (picture < 10) continue;         // (the rate settling)
        CHECK(std::fabs(g_seen - (float(steps) - 1.0f + ps2host::HighFpsPictureTime())) < 1e-4f);
        between += g_seen != float(steps);
    }
    CHECK(between > 0);
}

}  // namespace

int main() {
    SpriteParents();
    float a[16], b[16], out[16];
    const float e0[3] = {270.0f, -11.15f, 306.3f}, e1[3] = {270.0f, -11.15f, 305.7f}, far[3] = {0, 0, 0};

    // Halfway: every value halfway (a projection's w column too).
    View(0.0f, e0, a);
    View(0.05f, e1, b);
    a[12] = 1.0f, b[12] = 3.0f, a[15] = 366.0f, b[15] = 365.0f;
    CHECK(Between(a, b, 0.5f, 50.0f, out));
    CHECK(std::fabs(out[12] - 2.0f) < 1e-5f && std::fabs(out[15] - 365.5f) < 1e-3f);
    // t 1 is the last step exactly.
    CHECK(Between(a, b, 1.0f, 50.0f, out));
    for (int i = 0; i < 16; ++i) CHECK(out[i] == b[i]);
    // Moved further than the cut: not blended.
    b[12] = 100.0f;
    CHECK(!Between(a, b, 0.5f, 50.0f, out));

    // The camera: a walk and a small turn go on, a jump or a sharp turn is a cut.
    View(0.0f, e0, a);
    View(0.05f, e1, b);
    CHECK(!CameraCut(a, b, 50.0f));
    View(0.0f, far, b);
    CHECK(CameraCut(a, b, 50.0f));
    View(1.0f, e0, b);
    CHECK(CameraCut(a, b, 50.0f));

    std::puts("high fps tests passed");
    return 0;
}
