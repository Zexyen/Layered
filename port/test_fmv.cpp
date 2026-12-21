// port/fmv.cpp's column-major IPU macroblock packing:
//   cmake --build <dir> --target layered_fmv_tests && <dir>/layered_fmv_tests

#include <cstdio>
#include <cstdlib>
#include <vector>

#include "fmv.h"

namespace {

// (not assert: RelWithDebInfo has NDEBUG)
#define CHECK(x) ((x) ? void(0) : (std::fprintf(stderr, "failed: %s (line %d)\n", #x, __LINE__), std::exit(1)))

int ExpectedLuma(u32 y) {
    // Matches ps2host::native_video LumaTable + neutral chroma (128).
    const int luma = (0x95 * (int(y) - 16)) >> 6;
    return (luma + 1) >> 1;
}

}  // namespace

int main() {
    // Non-square 48x32 frame (3 columns x 2 rows of 16x16 macroblocks).
    constexpr u32 kWidth = 48u;
    constexpr u32 kHeight = 32u;
    constexpr u32 kMbW = kWidth / 16u;
    constexpr u32 kMbH = kHeight / 16u;
    constexpr u32 kTotalMbs = kMbW * kMbH;

    ps2host::Yuv420Frame frame;
    frame.width = kWidth;
    frame.height = kHeight;
    frame.y_stride = kWidth;
    frame.c_stride = kWidth / 2u;
    frame.y.resize(kWidth * kHeight);
    frame.cb.assign(frame.c_stride * (kHeight / 2u), 128u);
    frame.cr.assign(frame.c_stride * (kHeight / 2u), 128u);

    // Distinct luma per (tile_x, tile_y) and slight variation per (r, c) inside each tile
    // so both column-major MB order and row-major intra-block layout are verified.
    for (u32 ty = 0; ty < kMbH; ++ty) {
        for (u32 tx = 0; tx < kMbW; ++tx) {
            const u32 tile_id = tx * 2u + ty;  // 0..5
            const u8 base_y = u8(40u + tile_id * 30u);
            for (u32 r = 0; r < 16u; ++r) {
                for (u32 col = 0; col < 16u; ++col) {
                    const u8 y_val = u8(base_y + (r == 0 && col == 1 ? 10u : 0u));
                    frame.y[(ty * 16u + r) * kWidth + (tx * 16u + col)] = y_val;
                }
            }
        }
    }

    // Full pack check: column-major order (mb = tx * kMbH + ty) and alpha = 0x80.
    std::vector<u32> out(kTotalMbs * 256u, 0xDEADBEEFu);
    layered::PackColumnMajorIpuMacroblocks(frame, out.data(), kTotalMbs, true);

    for (u32 tx = 0; tx < kMbW; ++tx) {
        for (u32 ty = 0; ty < kMbH; ++ty) {
            const u32 mb = tx * kMbH + ty;
            const u32* block = out.data() + mb * 256u;
            const u8 base_y = u8(40u + (tx * 2u + ty) * 30u);
            const u32 base_rgb = u32(ExpectedLuma(base_y));
            const u32 base_px = base_rgb | (base_rgb << 8) | (base_rgb << 16) | 0x80000000u;
            const u32 mark_rgb = u32(ExpectedLuma(base_y + 10u));
            const u32 mark_px = mark_rgb | (mark_rgb << 8) | (mark_rgb << 16) | 0x80000000u;

            CHECK(block[0] == base_px);
            CHECK(block[1] == mark_px);     // row 0, col 1 (row-major inside block)
            CHECK(block[16] == base_px);    // row 1, col 0
            CHECK((block[0] >> 24) == 0x80u);
            CHECK(block[255] == base_px);
        }
    }

    // Truncation check: mb_count < total must not write past mb_count * 256 words.
    constexpr u32 kSentinel = 0xCAFEBABEu;
    std::vector<u32> trunc(kTotalMbs * 256u, kSentinel);
    layered::PackColumnMajorIpuMacroblocks(frame, trunc.data(), 2u, true);
    for (std::size_t i = 0; i < 2u * 256u; ++i) CHECK(trunc[i] != kSentinel);
    for (std::size_t i = 2u * 256u; i < trunc.size(); ++i) CHECK(trunc[i] == kSentinel);

    std::puts("fmv tests passed");
    return 0;
}
