#ifndef LAYERED_FMV_H
#define LAYERED_FMV_H

#include "ps2host/host.h"

namespace layered {

/* Sony mpegstr-style FMV vblank handler field kick (GIF DMA chain per field),
   shared by Armored Core 3 and Silent Line. Skips the GIF transfer while the
   native sceMpeg HLE presents progressive frames; on the emulated IPU path
   (native_video=off) it makes the odd field sample the same lines as the even
   field so the movie does not shake vertically. `odd_field_return` is the
   return address of the handler's odd-field kick call. */
void FmvFieldKick(lifted::Context& c, ps2host::GuestFunction original, u32 odd_field_return);

}  // namespace layered

#endif  // LAYERED_FMV_H
