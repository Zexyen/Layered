#ifndef LAYERED_COMMON_OVERRIDES_H
#define LAYERED_COMMON_OVERRIDES_H

#include "ps2rt/lifted.h"

namespace layered {

/* Host defaults shared by both Armored Core 3 and Silent Line (renderer, fast
   disc loading, compiled VU1 fast mode, texture upscaler, shared settings). */
void RegisterCommonOverrides();

/* Workaround for ps2-port-engine lacking TerminateThread (syscall 0x25):
   forwards to SuspendThread (0x37) so torn-down priority-0 helper threads
   (such as Sony mpegstr's defaultTh) cannot starve main after FMV exit. */
void TerminateThreadWorkaround(lifted::Context& c);

}  // namespace layered

#endif  // LAYERED_COMMON_OVERRIDES_H
