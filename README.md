# Layered

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: light)" srcset="docs/brand/logo/layered-logo-light.svg">
    <img src="docs/brand/logo/layered-logo-dark.svg" alt="Layered" width="480">
  </picture>
</p>

<p>
  <a href="https://github.com/Zexyen/NEST"><img alt="Launch with NEST" src="https://img.shields.io/badge/NEST-Armored_Core_Launcher-18181b?style=for-the-badge" height="48"></a>
</p>

A unified native PC port of *Armored Core 3* (PS2, NTSC-U, `SLUS-20435`) and
*Silent Line: Armored Core* (PS2, NTSC-U, `SLUS-20644`), built by static
recompilation into **one executable / AppImage** on a single
[ps2-port-engine](https://github.com/Zexyen/ps2-port-engine) lifter and host
runtime.

> **No game material here.** This repository holds no game code, assets, disc
> images or BIOS files. You need your own disc image(s) of the games, and
> everything taken from them stays on your machine.

## Download

Prebuilt packages for Windows x64 and Linux x64 (`.tar.gz` and `.AppImage`)
are on the [Releases](https://github.com/Zexyen/Layered/releases) page.
Extract one, run `layered.exe` (Windows) or `./layered` (Linux), and choose
your disc image on each game's card in the launcher. Each package holds the
port's program, Steam Audio's runtime, a README and the third-party licences:
no game content. The release executables contain the games' programs
translated to C++, with no assets: they read everything from your own disc
image and refuse any disc that is not *Armored Core 3* (USA, `SLUS-20435`) or
*Silent Line: Armored Core* (USA, `SLUS-20644`).

You can also download, update, and launch Layered alongside the other
*Armored Core* static recompilation projects with
[NEST](https://github.com/Zexyen/NEST).

Maintainers build a release with `python3 scripts/release.py` (Linux in
Docker on Ubuntu 22.04 for glibc 2.35, Windows cross-built with clang-cl and
xwin) after `scripts/build_layered.py pipeline`; the packages and
`SHA256SUMS.txt` land in `build/release/`.

## Bringing over your PS2 saves

Layered can import saves from a card image (`.mcd`, `.mc2`, `.ps2`) or a `.psu`.

1. Copy the file into the `memcard/` folder. It's beside `layered.exe` on
   Windows and in `~/.local/share/layered` on Linux. **DATA FOLDER** in the
   launcher opens the folder it's in, and in NEST it's **OPEN SAVES FOLDER**.
2. Start the game and load your save.

Only saves from the USA versions work: *Armored Core 3* (`BASLUS-20435`) and
*Silent Line* (`BASLUS-20644`). *Armored Core 2* and *Another Age* files are
imported too, as both games can take emblems from them. Saves you already have
are never overwritten: an imported one goes in the next free slot, and each game
shows up to 8. Your original file is moved to `memcard-imported/`, next to
`memcard/`. If a save doesn't show up, `layered.log` says why on the lines that
start with `[import]`.

## Status

`v0.4`, part of the [**Nest Program**](https://github.com/Zexyen/NEST)
alongside [Phobos](https://github.com/Zexyen/Phobos) (*Armored Core 2*) and
[Deimos](https://github.com/Zexyen/Deimos) (*Armored Core 2: Another Age*).

- **Both titles play their first mission from one binary (`layered`):**
  *Armored Core 3* (`SLUS_204.35`, 99.94% lifted) and *Silent Line*
  (`SLUS_206.44`, 99.95% lifted) go from boot through the opening FMV, title,
  NEW GAME setup and briefing into the first 3D mission with the AC moving, on
  the software GS and on Vulkan, with **100% AOT VU1 execution** from one
  deduplicated 30-program VU table (16 programs shared byte-for-byte).
  Scripted regression runs: `games/<id>/port/runs/first_mission.args`.
- **Native FMV:** the movies play through the engine's native libmpeg
  (`sceMpeg*`) HLE as progressive YUV on the GPU (`PS2HOST_NATIVE_VIDEO=0`
  falls back to the emulated IPU).
- **Native sound:** a shared sound core in `port/sound/` (from Deimos) with
  AC3's FSIOPSND / FSIOPAPM / ACIOPSS and Silent Line's FSSD on top: title BGM,
  menu SE and movie audio play natively in both games. `LAYERED_SOUND_VM=1`
  runs the original IOP modules instead.
- **Headphones (3D HRTF):** AUDIO > Output mode places the mission's sound
  effects around the player with Steam Audio's HRTF (enemies, shots,
  explosions, from the game's own 3D SE positions); music, radio and menus
  stay as they were. Stereo (Original), the default, is unchanged.
- **Widescreen:** the ASPECT setting (16:9, 21:9 or AUTO) gives Hor+ 3D in
  missions, cutscenes and the front end, with the HUD anchored to the corners
  (F10 moves each element) and menus kept at 4:3 in the centre. Movies stay
  4:3.
- **High frame rates:** the FRAME RATE setting (120 or the display's rate)
  draws interpolated pictures between the game's 60 steps in missions; menus,
  the garage, loading and movies stay at 60.
- **Controller layouts:** CONTROLS > Controller layout is Classic (the games'
  own), Classic + Analog (the in-game Key Assign buttons plus twin sticks) or
  Modern (an *Armored Core VI*-style twin-stick preset, with L1 + the D-pad
  purging parts) in missions and the arena; menus stay as they were. The twin
  sticks are analog: how far they are pushed sets the speed.
- **Resolution scaling:** RESOLUTION 1X to 6X (4K) from the engine's GPU
  renderer.
- **In-window dual-game launcher:** Launching `layered` opens the unified
  selector to pick *Armored Core 3* or *Silent Line* (with independent disc
  paths, SHA-256 verification, and a shared memory card directory for AC3 ->
  Silent Line save transfer), then boots the chosen title in the same window.
- **In-game PC settings:** F9 (or L3 + R3) opens PC SETTINGS docked left over
  the running game, in the launcher's Affogato look with the Python launcher's
  catalog (`launcher/settings.json`): each change applies live and is saved to
  `pc_settings.ini`, keys rebind on the KEYBOARD tab.
- **Fast dev iteration:** Pass `--games ac3` or `--games ac3sl` to link only
  one game while iterating, or `--games both` (default) for the unified binary.

Binary, IOP, and VU findings are documented in [docs/FINDINGS.md](docs/FINDINGS.md).

## Layout

```text
engine/             ps2-port-engine submodule (shared lifter, vurecomp, host, Vulkan GS)
port/               Shared C++ port layer linked once into `layered`
  layered_main.cpp  Unified entry point, CLI selector, disc auto-detection
  launcher.cpp      In-window dual-game selector & disc verification UI
  controls          Controller layouts: Classic, Classic + Analog, Modern
  settings_panel    In-game PC SETTINGS panel (F9) from launcher/settings.json
  common_overrides  Shared Vulkan / fast-load / VU1 / texture upscale defaults
  ac3/              Armored Core 3 (SLUS_204.35) overrides & IOP sound setup
  ac3sl/            Silent Line (SLUS_206.44) overrides & FSSD v2 IOP sound setup
  release/          The player's README.txt shipped in each package
games/
  ac3/              game.json and config/ for Armored Core 3 (SLUS_204.35)
  ac3sl/            game.json and config/ for Silent Line (SLUS_206.44)
scripts/
  build_layered.py  End-to-end extract -> analyze -> lift -> generate -> build -> run
  release.py        Release packages for Windows and Linux (build/release/)
docs/
  FINDINGS.md       Verified disc, ELF, VU, syscall, and IOP audio comparison
```

Generated lifted C++ (`games/*/src/`), extracted ELFs (`games/*/extracted/`),
and build artifacts (`build/`) are never committed.

## Requirements

- Linux x86-64 or Windows 10/11 x64
- Python 3.10+
- clang (Linux) or Visual Studio 2022 with C++ (Windows), plus CMake and Ninja
- A GPU with Vulkan 1.1+ and a 64-bit CPU with AVX2 (or `--sse4` for SSE4.1)
- Your own disc images of *Armored Core 3* (USA, `SLUS-20435`) and/or *Silent
  Line: Armored Core* (USA, `SLUS-20644`) as `.chd`, `.iso`, or `.cue`/`.bin`.

## Building

Clone with the engine submodule:

```sh
git clone --recursive https://github.com/Zexyen/Layered.git
cd Layered
```

Run the unified pipeline (pointing at your own disc images, or placing them at
the repository root as `Armored Core 3 (USA).chd` and
`Silent Line - Armored Core (USA).chd`):

```sh
python3 scripts/build_layered.py pipeline \
  --ac3-disc "/path/to/Armored Core 3 (USA).chd" \
  --sl-disc  "/path/to/Silent Line - Armored Core (USA).chd"
```

Fast single-game dev build:

```sh
python3 scripts/build_layered.py pipeline --games ac3   --ac3-disc "/path/to/Armored Core 3 (USA).chd"
python3 scripts/build_layered.py pipeline --games ac3sl --sl-disc  "/path/to/Silent Line - Armored Core (USA).chd"
```

## Running

```sh
# Open the unified in-window game selector (Armored Core 3 / Silent Line)
./build/layered

# Boot a specific title directly (disc path auto-discovered or passed via --disc)
./build/layered --title ac3   --disc "/path/to/Armored Core 3 (USA).chd" --window --gpu --audio
./build/layered --title ac3sl --disc "/path/to/Silent Line - Armored Core (USA).chd" --window --gpu --audio

# Auto-detect title directly from the disc image
./build/layered --disc "/path/to/Silent Line - Armored Core (USA).chd" --window --gpu --audio

# List compiled titles & lifted function counts
./build/layered --list-games
```

## Legal

This is an unofficial fan project, not affiliated with or endorsed by
FromSoftware, Agetec or Sony Interactive Entertainment. *Armored Core* is a trademark
of FromSoftware, Inc. and all other trademarks belong to their owners.

This repository contains original code and documentation only. It redistributes
no game code or assets and requires the player's own copy of the game(s).
Original code and documentation are licensed under the MIT License
([LICENSE](LICENSE)); the `engine` submodule carries its own MIT license.
