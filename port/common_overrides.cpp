#include "common_overrides.h"

#include "prompts.h"
#include "ps2host/gs.h"
#include "ps2host/memory.h"
#include "ps2host/run.h"
#include "ps2host/settings.h"
#include "ps2host/texture_pack.h"

namespace layered {

bool TryFastStoreImage(lifted::Context& c) {
    const u32 sp = u32(c.r[4]);
    const u32 dst = u32(c.r[5]);
    ps2host::Memory& m = ps2host::GuestMemory();
    const u64 bitbltbuf = m.Read(sp + 0x20u, 8);
    const u64 trxpos = m.Read(sp + 0x30u, 8);
    const u64 trxreg = m.Read(sp + 0x40u, 8);
    const u32 sbp = u32(bitbltbuf & 0x3FFFull);
    const u32 sbw = u32((bitbltbuf >> 16) & 0x3Full);
    const u32 spsm = u32((bitbltbuf >> 24) & 0x3Full);
    const u32 sx = u32(trxpos & 0x7FFull);
    const u32 sy = u32((trxpos >> 16) & 0x7FFull);
    const u32 w = u32(trxreg & 0xFFFull);
    const u32 h = u32((trxreg >> 32) & 0xFFFull);
    if (!w || !h || u64(w) * h > 16u) return false;
    u32 bpp = 0;
    if (spsm == ps2host::gs::PSMZ32) bpp = 4;
    else if (spsm == ps2host::gs::PSMZ24) bpp = 3;
    else if (spsm == ps2host::gs::PSMZ16 || spsm == ps2host::gs::PSMZ16S) bpp = 2;
    else return false;
    const std::size_t pixel_bytes = std::size_t(w) * h * bpp;
    const std::size_t out_bytes = (pixel_bytes + 15u) & ~std::size_t(15u);
    u8 buf[256] = {};
    if (out_bytes > sizeof buf) return false;
    if (!ps2host::TryAsyncGsDepthReadback(sbp, sbw, spsm, sx, sy, w, h, buf, out_bytes)) return false;
    m.WriteBytes(dst, buf, out_bytes);
    c.r[2] = 0;
    return true;
}

void RegisterCommonOverrides() {
    // Vulkan is the primary graphics backend (PS2HOST_RENDERER still overrides for tests).
    ps2host::SessionSetting("renderer", "vulkan");

    // Fast disc loading (--virtual-time regression runs still keep console timing).
    ps2host::SetFastLoadingDefault(true);
    ps2host::SessionSetting("fast_loading", "on");

    // Compiled VU1 fast mode (--vu-exact keeps exact flags).
    ps2host::SetVuFastDefault(true);
    ps2host::SessionSetting("vu_fast", "on");

    // Built-in HD texture upscaler (4x/2x with mipmaps and AF).
    ps2host::texture_pack::SetUpscaleAvailable(true);

    // Dynamic controller button prompts (PlayStation / Xbox / Switch / KBM).
    RegisterPromptOverrides();
}

}  // namespace layered
