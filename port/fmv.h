#ifndef LAYERED_FMV_H
#define LAYERED_FMV_H

#include <cstddef>

#include "ps2host/host.h"
#include "ps2host/native_video.h"

namespace layered {

/* Sony mpegstr-style FMV vblank handler field kick (GIF DMA chain per field),
   shared by Armored Core 3 and Silent Line. Skips the GIF transfer while the
   native sceMpeg HLE presents progressive frames; on the emulated IPU path
   (native_video=off) it makes the odd field sample the same lines as the even
   field so the movie does not shake vertically. `odd_field_return` is the
   return address of the handler's odd-field kick call. */
void FmvFieldKick(lifted::Context& c, ps2host::GuestFunction original, u32 odd_field_return);

/* In-memory embedded .m2v texture player (ac_mpeg) used for mail video
   attachments and corporate logo loops. Decodes frames directly into the
   guest's column-major 16x16 RGBA32 macroblock buffer instead of hijacking
   the fullscreen native video presenter. */
struct EmbeddedMpegConfig {
    u32 mp_addr;          // Global sceMpeg struct address
    u32 active_flag_addr; // Global u8 active flag cleared on close
    u32 init_addr;
    u32 decode_addr;
    u32 close_addr;
    u32 reset_addr;
    ps2host::GuestFunction orig_init;
    ps2host::GuestFunction orig_decode;
    ps2host::GuestFunction orig_close;
    ps2host::GuestFunction orig_reset;
};

void RegisterEmbeddedMpeg(const EmbeddedMpegConfig& config);

/* Packs a decoded YUV420 frame into column-major 16x16 RGBA32 (alpha 0x80)
   PS2 IPU macroblocks (1024 B/MB), matching AcMpeg's GIF DMA upload layout. */
void PackColumnMajorIpuMacroblocks(const ps2host::Yuv420Frame& frame, u32* out_rgba_mbs,
                                   u32 mb_count, bool nearest_chroma);

}  // namespace layered

#endif  // LAYERED_FMV_H
