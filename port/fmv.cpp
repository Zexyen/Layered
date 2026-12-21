#include "fmv.h"

#include <algorithm>
#include <cstring>
#include <vector>

#include "ps2host/memory.h"
#include "ps2host/native_video.h"
#include "ps2host/run.h"

namespace layered {

namespace {
// Odd-field sprite UV pair, relative to the odd packet (handler's $s0 + 0x40).
constexpr u32 kFmvOddSpriteUv = 0x1A4A0u;
constexpr u32 kFieldLine = 16u << 16;  // one line in 12.4 fixed-point V

struct EmbeddedMpegState {
    EmbeddedMpegConfig cfg{};
    ps2host::Mpeg2Decoder decoder;
    bool active = false;
    bool using_native = false;  // captured on Init so mid-mail setting changes never mix paths
    bool ended = false;
    u32 decoded_frames = 0;
};

EmbeddedMpegState g_embedded;

void ResetEmbeddedState(bool using_native) {
    g_embedded.decoder.Reset();
    g_embedded.active = false;
    g_embedded.using_native = using_native;
    g_embedded.ended = false;
    g_embedded.decoded_frames = 0;
}

void EmbeddedMpegInit(lifted::Context& c) {
    const bool use_native = ps2host::NativeVideoEnabled();
    ResetEmbeddedState(use_native);
    if (!use_native) {
        if (g_embedded.cfg.orig_init) g_embedded.cfg.orig_init(c);
        return;
    }

    ps2host::Memory& mem = ps2host::GuestMemory();
    const u32 desc = u32(c.r[4]);
    if (desc == 0) {
        c.r[2] = 0;
        return;
    }

    const u32 bs_addr = u32(mem.Read(desc + 0x00u, 4));
    const u32 bs_size = u32(mem.Read(desc + 0x04u, 4));
    const s16 w = s16(mem.Read(desc + 0x08u, 2));
    const s16 h = s16(mem.Read(desc + 0x0Au, 2));
    const u32 image_addr = u32(mem.Read(desc + 0x0Cu, 4));
    const u32 image_size = u32(mem.Read(desc + 0x10u, 4));
    const u32 work_addr = u32(mem.Read(desc + 0x14u, 4));
    const u32 work_size = u32(mem.Read(desc + 0x18u, 4));
    const u32 tag_addr = u32(mem.Read(desc + 0x1Cu, 4));
    const u32 tag_size = u32(mem.Read(desc + 0x20u, 4));

    if (bs_addr == 0 || bs_size == 0 || w < 32 || w > 720 || h < 32 || h > 480 ||
        (w & 15) != 0 || (h & 15) != 0 || work_addr == 0 || work_size == 0 ||
        tag_addr == 0 || tag_size == 0) {
        c.r[2] = 0;
        return;
    }

    const u32 mb_count = u32((w / 16) * (h / 16));
    if (image_addr == 0 || image_size != mb_count * 1024u) {
        c.r[2] = 0;
        return;
    }

    const u8* bs = mem.Translate(bs_addr, bs_size);
    if (!bs) {
        c.r[2] = 0;
        return;
    }

    g_embedded.decoder.Reset();
    g_embedded.decoder.Feed(bs, bs_size);
    g_embedded.active = true;
    g_embedded.ended = false;
    g_embedded.decoded_frames = 0;

    if (const u32 mp = g_embedded.cfg.mp_addr) {
        mem.Write(mp + 0x00u, 0u, 4);
        mem.Write(mp + 0x04u, 0u, 4);
        mem.Write(mp + 0x08u, 0u, 4);
    }

    ps2host::Note("layered embedded mpeg", "FMV: embedded MPEG texture decoded natively to guest image buffer");
    c.r[2] = 1;
}

void EmbeddedMpegDecode(lifted::Context& c) {
    if (!g_embedded.using_native) {
        if (g_embedded.cfg.orig_decode) g_embedded.cfg.orig_decode(c);
        return;
    }
    if (!g_embedded.active || g_embedded.ended) {
        c.r[2] = 1;
        return;
    }

    ps2host::Yuv420Frame frame;
    bool got = g_embedded.decoder.DecodeNextFrame(&frame);
    if (!got) got = g_embedded.decoder.Flush(&frame);
    if (!got) {
        g_embedded.ended = true;
        c.r[2] = 1;
        return;
    }

    ps2host::Memory& mem = ps2host::GuestMemory();
    const u32 desc = u32(c.r[4]);
    const s16 desc_w = desc ? s16(mem.Read(desc + 0x08u, 2)) : 0;
    const s16 desc_h = desc ? s16(mem.Read(desc + 0x0Au, 2)) : 0;
    const u32 image_addr = desc ? u32(mem.Read(desc + 0x0Cu, 4)) : 0;

    // AcMpegUpload only builds the GIF DMA tag chain when mp->frameCount == 0,
    // matching Sony libmpeg's 0-based count on the first decoded picture.
    if (const u32 mp = g_embedded.cfg.mp_addr) {
        mem.Write(mp + 0x00u, frame.width, 4);
        mem.Write(mp + 0x04u, frame.height, 4);
        mem.Write(mp + 0x08u, g_embedded.decoded_frames, 4);
    }
    ++g_embedded.decoded_frames;

    if (s32(frame.width) != s32(desc_w) || s32(frame.height) != s32(desc_h)) {
        c.r[2] = u64(s64(-1));
        return;
    }

    const u32 mb_count = u32((desc_w / 16) * (desc_h / 16));
    if (mb_count > 0 && image_addr != 0) {
        if (u8* dst = mem.Translate(image_addr, mb_count * 1024u)) {
            PackColumnMajorIpuMacroblocks(frame, reinterpret_cast<u32*>(dst), mb_count,
                                          ps2host::NativeVideoNearestChroma());
        }
    }
    c.r[2] = 0;
}

void EmbeddedMpegReset(lifted::Context& c) {
    if (!g_embedded.using_native) {
        if (g_embedded.cfg.orig_reset) g_embedded.cfg.orig_reset(c);
        return;
    }

    ps2host::Memory& mem = ps2host::GuestMemory();
    const u32 desc = u32(c.r[4]);
    const u32 bs_addr = desc ? u32(mem.Read(desc + 0x00u, 4)) : 0;
    const u32 bs_size = desc ? u32(mem.Read(desc + 0x04u, 4)) : 0;

    g_embedded.decoder.Reset();
    bool fed = false;
    if (bs_addr != 0 && bs_size != 0) {
        if (const u8* bs = mem.Translate(bs_addr, bs_size)) {
            g_embedded.decoder.Feed(bs, bs_size);
            fed = true;
        }
    }
    g_embedded.active = fed;
    g_embedded.ended = false;
    g_embedded.decoded_frames = 0;

    // Keep mp->width and mp->height intact: AC3 calls AcMpegUpload and
    // AcMpegDraw immediately after AcMpegReset on the same frame.
    if (const u32 mp = g_embedded.cfg.mp_addr) {
        mem.Write(mp + 0x08u, 0u, 4);
    }
    c.r[2] = 0;
}

void EmbeddedMpegClose(lifted::Context& c) {
    if (!g_embedded.using_native) {
        if (g_embedded.cfg.orig_close) g_embedded.cfg.orig_close(c);
        return;
    }

    ResetEmbeddedState(false);

    ps2host::Memory& mem = ps2host::GuestMemory();
    const u32 desc = u32(c.r[4]);
    if (desc != 0) {
        if (u8* dst = mem.Translate(desc, 0x40u)) {
            std::memset(dst, 0, 0x40u);
        }
    }
    if (const u32 flag = g_embedded.cfg.active_flag_addr) {
        mem.Write(flag, 0u, 1);
    }
    c.r[2] = 0;
}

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

void RegisterEmbeddedMpeg(const EmbeddedMpegConfig& config) {
    g_embedded.cfg = config;
    ResetEmbeddedState(false);
    ps2host::Override(config.init_addr, EmbeddedMpegInit, "embedded MPEG init (native texture decode)");
    ps2host::Override(config.decode_addr, EmbeddedMpegDecode, "embedded MPEG decode (column-major RGBA32 MBs)");
    ps2host::Override(config.close_addr, EmbeddedMpegClose, "embedded MPEG close");
    ps2host::Override(config.reset_addr, EmbeddedMpegReset, "embedded MPEG reset");
}

void PackColumnMajorIpuMacroblocks(const ps2host::Yuv420Frame& frame, u32* out_rgba_mbs,
                                   u32 mb_count, bool nearest_chroma) {
    if (!out_rgba_mbs || mb_count == 0 || frame.width == 0 || frame.height == 0) return;
    std::vector<u32> rgba;
    ps2host::Yuv420ToRgba(frame, &rgba, nearest_chroma);
    if (rgba.empty()) return;
    const u32 mb_w = (frame.width + 15u) / 16u;
    const u32 mb_h = (frame.height + 15u) / 16u;
    const u32 total = std::min(mb_count, mb_w * mb_h);
    // SL F_00147FA0 and AC3 F_001D4AC8 upload 16x16 macroblocks in column-major order.
    for (u32 mb = 0; mb < total; ++mb) {
        const u32 mx = (mb / mb_h) * 16u;
        const u32 my = (mb % mb_h) * 16u;
        u32* dst = out_rgba_mbs + std::size_t(mb) * 256u;
        for (u32 r = 0; r < 16u; ++r) {
            const u32 py = std::min(my + r, frame.height - 1u);
            for (u32 col = 0; col < 16u; ++col) {
                const u32 px = std::min(mx + col, frame.width - 1u);
                dst[r * 16u + col] = rgba[std::size_t(py) * frame.width + px];
            }
        }
    }
}

}  // namespace layered
