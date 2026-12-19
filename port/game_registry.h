#ifndef LAYERED_GAME_REGISTRY_H
#define LAYERED_GAME_REGISTRY_H

#include <cstddef>
#include <string>
#include <vector>

#include "ps2host/host.h"

namespace layered {

enum class GameId {
    kAc3 = 0,
    kAc3Sl = 1,
};

struct GameSpec {
    GameId id;
    const char* slug;          // "ac3" or "ac3sl"
    const char* short_name;    // "ARMORED CORE 3" / "SILENT LINE"
    const char* title;         // "Armored Core 3" / "Silent Line: Armored Core"
    const char* subtitle;      // "SLUS-20435 (NTSC-U)" / "SLUS-20644 (NTSC-U)"
    const char* executable;    // "SLUS_204.35" / "SLUS_206.44"
    const char* sha256;        // Expected boot executable SHA-256
    const char* disc_setting;  // pc_settings.ini key: "disc_ac3" / "disc_ac3sl"
    const ps2host::FunctionEntry* functions;
    std::size_t function_count;
    void (*register_overrides)();
};

/* All games compiled into this build (controlled by LAYERED_BUILD_GAMES). */
const std::vector<GameSpec>& AvailableGames();

/* Lookup by slug ("ac3", "ac3sl", "sl") or executable name ("SLUS_204.35", "SLUS_206.44"). */
const GameSpec* FindGameBySlug(const std::string& slug);
const GameSpec* FindGameById(GameId id);

/* Inspect a disc image (.chd/.iso/.cue/.bin) and return the matching GameSpec if valid. */
const GameSpec* DetectGameFromDisc(const std::string& disc_path, std::string* problem = nullptr);

/* Verify a disc image belongs to `spec`. */
bool VerifyDiscForGame(const GameSpec& spec, const std::string& disc_path, std::string* problem = nullptr);

/* Activate `spec` in ps2host: sets title/identity, registers its lifted function table,
   and registers shared + game-specific overrides. Must be called before ps2host opens the disc. */
void ActivateGame(const GameSpec& spec, const std::string& player_dir = "",
                  const std::string& exe_dir = "");

/* Currently activated game (null until ActivateGame is called). */
const GameSpec* ActiveGame();

}  // namespace layered

#endif  // LAYERED_GAME_REGISTRY_H
