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

/* No-cable Sony i.LINK / ILSOCK host stub for Versus mode: registers the
   ILSOCK/ILTRANS IOP RPC servers (returning len on broadcast send) and blocks
   the high-priority receive thread's sceIlsockRecv* routines in SleepThread
   until Versus teardown terminates it, matching a console with no FireWire
   cable attached. */
void RegisterIlinkStub(u32 recv_addr, u32 recv_channel_addr, u32 recv_from_addr);

}  // namespace layered

#endif  // LAYERED_COMMON_OVERRIDES_H
