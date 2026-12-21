#include "common_overrides.h"

#include <cstring>
#include <vector>

#include "prompts.h"
#include "ps2host/gs.h"
#include "ps2host/host.h"
#include "ps2host/memory.h"
#include "ps2host/run.h"
#include "ps2host/settings.h"
#include "ps2host/texture_pack.h"

namespace layered {
namespace {

std::vector<u8> IlinkZero(u32, const std::vector<u8>&) { return std::vector<u8>(16, 0); }

// sceIlsockSend (0x80000B8C) puts length in word 2; sceIlsockSendTo (0x80000B8D)
// puts it in word 4. Echoing length back matches a connectionless i.LINK
// broadcast with no peers attached and avoids the game's 100x retry/reset loop.
std::vector<u8> IlinkSendEcho(std::size_t len_offset, const std::vector<u8>& data) {
    std::vector<u8> reply(16, 0);
    if (data.size() >= len_offset + 4u) std::memcpy(reply.data(), data.data() + len_offset, 4u);
    return reply;
}

void BlockingIlsockRecv(lifted::Context& c) {
    // On PS2 hardware with no i.LINK cable connected, sceIlsockRecv blocks the
    // high-priority receive thread (SL priority 29 vs main 30; AC3 priority 2
    // vs main 3) inside the IOP until a packet arrives or Versus teardown calls
    // TerminateThread. Returning zeros at once spins forever and starves main.
    // Keep no C++ objects with destructors on this stack: DeleteThread frees
    // the fiber without unwinding.
    for (;;) {
        c.r[3] = 0x32u;  // EE kernel SleepThread
        lifted::Syscall(c);
    }
}

}  // namespace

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

void RegisterIlinkStub(u32 recv_addr, u32 recv_channel_addr, u32 recv_from_addr) {
    // Sony ILSOCK.IRX / ILSAMPLE.IRX / ILTRANS.IRX RPC servers shared by AC3 & SL.
    static constexpr u32 kZeroServers[] = {
        0x80000B84u, 0x80000B85u, 0x80000B88u, 0x80000B89u, 0x80000B8Au, 0x80000B8Bu,
        0x80000B8Eu, 0x80000B8Fu,
        0x80000BC0u, 0x80000BC1u, 0x80000BC4u, 0x80000BC5u, 0x80000BC6u, 0x80000BC7u,
        0x80000BC8u, 0x80000BC9u,
        0x80000BD0u, 0x80000BD1u, 0x80000BD2u, 0x80000BD3u, 0x80000BD4u, 0x80000BD5u,
        0x80000BD6u, 0x80000BD7u,
        0x80000BE6u, 0x80000BE7u, 0x80000BE8u, 0x80000BE9u,
        0x80000BF0u, 0x80000BF1u, 0x80000BF2u, 0x80000BF3u, 0x80000BF4u, 0x80000BF5u,
    };
    for (u32 sid : kZeroServers) ps2host::RegisterRpcServer(sid, IlinkZero);
    ps2host::RegisterRpcServer(0x80000B8Cu, [](u32, const std::vector<u8>& data) {
        return IlinkSendEcho(8u, data);
    });
    ps2host::RegisterRpcServer(0x80000B8Du, [](u32, const std::vector<u8>& data) {
        return IlinkSendEcho(16u, data);
    });

    if (recv_addr) ps2host::Override(recv_addr, BlockingIlsockRecv, "sceIlsockRecv (no i.LINK cable: block)");
    if (recv_channel_addr)
        ps2host::Override(recv_channel_addr, BlockingIlsockRecv, "sceIlsockRecv channel (no i.LINK cable: block)");
    if (recv_from_addr)
        ps2host::Override(recv_from_addr, BlockingIlsockRecv, "sceIlsockRecvFrom (no i.LINK cable: block)");
}

}  // namespace layered
