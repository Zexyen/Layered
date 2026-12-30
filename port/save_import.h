/*
 * Brings PS2 saves into the memory card folder both games share.
 *
 * A card image (.mcd, .mc2, .ps2) or a .psu dropped into memcard/ is unpacked
 * into the folder-per-save layout the port reads, just before a game
 * starts.
 */

#ifndef LAYERED_SAVE_IMPORT_H
#define LAYERED_SAVE_IMPORT_H

#include <filesystem>

namespace layered {

/* Unpacks every card image and .psu lying directly in `card`, then moves the
   originals to `card`-imported. Saves already there are never overwritten.
   Returns how many saves were added. */
int ImportSaves(const std::filesystem::path& card);

}  // namespace layered

#endif  /* LAYERED_SAVE_IMPORT_H */
