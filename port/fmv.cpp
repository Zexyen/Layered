#include "fmv.h"

#include "ps2host/memory.h"
#include "ps2host/native_video.h"
#include "ps2host/run.h"

namespace layered {

namespace {
// Odd-field sprite UV pair, relative to the odd packet (handler's $s0 + 0x40).
constexpr u32 kFmvOddSpriteUv = 0x1A4A0u;
constexpr u32 kFieldLine = 16u << 16;  // one line in 12.4 fixed-point V
}  // namespace

void FmvFieldKick(lifted::Context& c, ps2host::GuestFunction original, u32 odd_field_return) {
    if (ps2host::SceMpegNativeActive()) {
        ps2host::DmaChannelEnded(2);
        return;
    }
    if (u32(c.r[31]) == odd_field_return) {
        ps2host::Memory& mem = ps2host::GuestMemory();
        const u32 uv = u32(c.r[4]) + kFmvOddSpriteUv;
        const u32 start = u32(mem.Read(uv, 4)), end = u32(mem.Read(uv + 0x20, 4));
        if (start >> 16 == 0x18 && end >> 16 == 0x1C18) {
            mem.Write(uv, start - kFieldLine, 4);
            mem.Write(uv + 0x20, end - kFieldLine, 4);
            ps2host::Note("layered fmv odd field", "FMV: odd field snapped to even-field lines (no shake)");
        }
    }
    original(c);
}

}  // namespace layered
