#ifndef LAYERED_PURGE_H
#define LAYERED_PURGE_H

#include "ps2host/bindings.h"
#include "ps2rt/types.h"

namespace layered {

/* Held for a purge, whatever Key Assign says: L1 + R1 + L2 + R2. */
constexpr u16 kPurgeShoulders =
    ps2host::bindings::Bit(ps2host::bindings::kL1) | ps2host::bindings::Bit(ps2host::bindings::kR1) |
    ps2host::bindings::Bit(ps2host::bindings::kL2) | ps2host::bindings::Bit(ps2host::bindings::kR2);

/* The keyboard's purge keys (KEYBOARD: bind.keyboard.game.purge_*): each one
   key for a purge combo. Both games purge when, with L1 + R1 + L2 + R2 held
   (the pad's 0x0F00, fixed), the Key Assign button of weapon change (the
   selected right arm / back / inside weapon), of action 7 (the left arm part)
   or of action 13 (the extension) goes down - by default Triangle, Circle and
   L3. `key_table` is player 1's Key Assign table (u16 pad masks by action:
   Up, Down, Left, Right, weapon change ...), read at the press: a reassigned
   button is the one held. */
void RegisterPurgeKeys(u32 key_table);

/* The combo the purge keys hold now (0: none). */
u16 PurgeKeyButtons();

}  // namespace layered

#endif  // LAYERED_PURGE_H
