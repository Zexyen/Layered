#ifndef LAYERED_LAUNCHER_H
#define LAYERED_LAUNCHER_H

#include <string>

#include "game_registry.h"

namespace layered {

/* Scan player_dir, exe_dir (and APPIMAGE dir on Linux) for a verified disc for `spec`. */
std::string DiscoverDiscForGame(const GameSpec& spec, const std::string& player_dir,
                                const std::string& exe_dir);

/* Register Layered's unified in-window game-selector launcher with ps2host. */
void RegisterUnifiedLauncher();

/* Render each launcher screen to <dir>/launcher_<screen>.bmp without opening a window. */
bool DumpLauncherScreens(const std::string& dir, const std::string& player_dir, const std::string& exe_dir);

}  // namespace layered

#endif  // LAYERED_LAUNCHER_H
