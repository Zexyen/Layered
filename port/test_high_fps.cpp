// port/high_fps.cpp's blending and camera cuts:
//   cmake --build <dir> --target layered_high_fps_tests && <dir>/layered_high_fps_tests

#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "high_fps.h"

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

}  // namespace

int main() {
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
