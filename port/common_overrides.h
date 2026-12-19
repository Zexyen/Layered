#ifndef LAYERED_COMMON_OVERRIDES_H
#define LAYERED_COMMON_OVERRIDES_H

#include "ps2rt/lifted.h"

namespace layered {

/* Host defaults shared by both Armored Core 3 and Silent Line (renderer, fast
   disc loading, compiled VU1 fast mode, texture upscaler, shared settings). */
void RegisterCommonOverrides();

}  // namespace layered

#endif  // LAYERED_COMMON_OVERRIDES_H
