#ifndef LAYERED_COMMON_OVERRIDES_H
#define LAYERED_COMMON_OVERRIDES_H

#include "ps2rt/lifted.h"

namespace layered {

/* Host defaults shared by both Armored Core 3 and Silent Line (renderer, fast
   disc loading, compiled VU1 fast mode, texture upscaler, shared settings). */
void RegisterCommonOverrides();

/* Fast real-time sceGsExecStoreImage path for small depth occlusion readbacks
   (returns false to fall through to the lifted sceGsExecStoreImage). */
bool TryFastStoreImage(lifted::Context& c);

}  // namespace layered

#endif  // LAYERED_COMMON_OVERRIDES_H
