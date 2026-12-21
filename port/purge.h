#ifndef LAYERED_PURGE_H
#define LAYERED_PURGE_H

#include "ps2rt/types.h"

namespace layered {

/* The keyboard's purge keys (KEYBOARD: bind.keyboard.game.purge_*): each one
   key for a purge combo. Both games purge when, with L1 + R1 + L2 + R2 held
   (the pad's 0x0F00, fixed), the Key Assign button of weapon change (the
   selected right arm / back / inside weapon), of action 7 (the left arm part)
   or of action 13 (the extension) goes down - by default Triangle, Circle and
   L3. `key_table` is player 1's Key Assign table (u16 pad masks by action:
   Up, Down, Left, Right, weapon change ...), read at the press: a reassigned
   button is the one held. */
void RegisterPurgeKeys(u32 key_table);

}  // namespace layered

#endif  // LAYERED_PURGE_H
