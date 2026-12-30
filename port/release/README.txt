Layered - Armored Core 3 and Silent Line: Armored Core, PC port, version {version}
==================================================================================

An unofficial, fan-made native PC port of two PS2 games in one program:
Armored Core 3 (NTSC-U, SLUS-204.35) and Silent Line: Armored Core (NTSC-U,
SLUS-206.44). The games' PS2 programs were statically recompiled to C++ and
compiled for modern PCs; they run natively on your machine, not in an
emulator.

This download contains NO game assets or disc data. You need your own copy of
the game or games: a disc image you made from your own disc of Armored Core 3
(USA, SLUS-204.35) and/or Silent Line: Armored Core (USA, SLUS-206.44). Other
releases (PAL, Japanese) are refused. Nothing of the games - no
textures, models, sounds, music, movies or disc files - is included, and none
is downloaded.

Not affiliated with, endorsed by or sponsored by FromSoftware, Agetec or Sony
Interactive Entertainment. Armored Core is a trademark of FromSoftware, Inc.
and all other trademarks belong to their owners.

This is an EARLY build: expect bugs and incomplete features.


What you need
-------------

* Windows 10/11 (64-bit) or Linux (x86-64, glibc 2.35 or later: Ubuntu 22.04,
  Debian 12, SteamOS, Fedora 36 and later)
* A 64-bit CPU with AVX2 (an SSE4.1 build, layered-sse4, is included and
  started automatically on older CPUs)
* A GPU with Vulkan 1.1 or later
* Your own disc image of Armored Core 3 (USA) and/or Silent Line: Armored
  Core (USA) as .chd, .iso or .cue/.bin


Getting started
---------------

1. Extract this archive somewhere writable (on Windows, avoid Program Files).
2. Run layered.exe (Windows), ./layered (Linux .tar.gz), or mark the AppImage
   executable and start it (chmod +x Layered-PC-*.AppImage, then run it).
3. In the launcher, choose your disc image on each game's card (or put the
   images beside the executable): Layered checks each one is the right game
   and release before it boots, and remembers it in pc_settings.ini. Then pick
   the game to play.

Both games share one memory card folder, so Silent Line can load an
Armored Core 3 save the way it does on a PS2.

Shortcuts:
  F9 (or L3 + R3)   PC settings panel (graphics, audio, controls, keys)
  F10               Move the HUD's elements (widescreen)
  F1                FPS counter
  Alt+Enter, F11    Fullscreen


Where your files go
-------------------

Windows: beside layered.exe. Linux: ~/.local/share/layered (or
$XDG_DATA_HOME/layered).

  pc_settings.ini      Your settings and the paths to your disc images
  memcard/             Virtual PS2 memory card (both games' saves)
                       To bring over PS2 saves, copy a card image (.mcd, .mc2,
                       .ps2) or a .psu in here and start the game (USA saves
                       only)
  memcard-imported/    The files your imported saves came from
  texture pack/        Optional HD texture replacement pack folder
  layered.log          The last run's log (attach it when reporting a bug)
  layered.prev.log     The run before's log (kept if a run crashed or froze)


Known issues
------------

* Headphones (3D HRTF) places the mission's sound effects only; 5.1 and 7.1
  output are not offered yet. Split screen stays stereo.
* Widescreen was checked in missions, cutscenes, the front end, garage, shop,
  pause menus and VS split screen (not yet in a real two-controller match).
* High frame rates apply to missions only: menus, the garage, loading and
  movies stay at 60. Link play and split screen stay at 60.


Source and bug reports
----------------------

Source code (original port code only, no game material):
  https://github.com/Zexyen/Layered
Report a problem at https://github.com/Zexyen/Layered/issues with
layered.log (or layered.prev.log after a crash).


Licences
--------

Layered's own code is under the MIT licence (it does not cover the games).
Third-party licences are in THIRD-PARTY-NOTICES.txt.
