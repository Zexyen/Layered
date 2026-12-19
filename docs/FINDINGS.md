# Layered: Armored Core 3 & Silent Line findings

Initial binary, disc, VU microcode, and IOP stack inspection comparing
*Armored Core 3* (`SLUS-20435`, NTSC-U) and *Silent Line: Armored Core*
(`SLUS-20644`, NTSC-U) for the unified **Layered** static recompilation.

## Discs and executables

| Field | Armored Core 3 (`SLUS-20435`) | Silent Line (`SLUS-20644`) |
| --- | --- | --- |
| **Disc volume** | 907,168 sectors (1.7 GiB, 64 files) | 834,720 sectors (1.6 GiB, 66 files) |
| **`SYSTEM.CNF`** | `BOOT2 = cdrom0:\SLUS_204.35;1`, `VER = 1.10`, `VMODE = NTSC` | `BOOT2 = cdrom0:\SLUS_206.44;1`, `VER = 1.00`, `VMODE = NTSC` |
| **ELF size** | 5,205,360 bytes | 4,865,548 bytes |
| **ELF SHA-256** | `4162d80ce7747b922e83d13e867295274a122b11c791684e512574e8f093914c` | `50855902c33cf83b018f97650bd1ca5cd32f32fbc8e3f52bfd011ab892b017e4` |
| **Entry / `gp`** | `0x00100008` / `0x005F59F0` | `0x00100008` / `0x005A1FF0` |
| **`PT_LOAD` segments** | 1 (`0x00100000`, `filesz=0x4F22A8`, `memsz=0x1DC6D30`, BSS end `0x01EC6D30`) | 2 (`0x00100000` R-X `0x23EAC0` + `0x0033EB00` RW- `0x1BBCEE8`, BSS end `0x01EFB9E8`) |
| **Stack / scratch (`game.json`)** | `stack_top = 0x01F00000` (`crt0`), `scratch = 0x01F40000` | `stack_top = 0x01F80000` (`crt0`, 512 KiB stack), `scratch = 0x01FA0000` |
| **PS2 SDK** | SDK 2.4.2 (`IOPRP242.IMG`, `PsII* 2400–2420`) | SDK 2.7.0 (`IOPRP270.IMG`, `PsII* 2700`) |
| **Data archive** | `AC3DATA.BIN` (766 MB, headerless offset/size TOC) | `AC3DATA.BIN` (788 MB, `BND\0LTL\0` binder, 6,694 entries) |
| **Streaming BGM** | `ADS/ADS0000.ADX`..`ADS0021.ADX` (Sony `SShd`/`SSbd` 48 kHz stereo PCM) | `ADS/ADS0000.ADX`..`ADS0023.ADX` (identical `SShd`/`SSbd` 48 kHz stereo PCM) |
| **FMV** | `MOVIE/AC3_OP.PSS`, `PROLOUGE.PSS`, `AC3_END.PSS`, `GAMEOVER.PSS` | `MOVIE/OPENING.PSS`, `ENDING.PSS`, `GAMEOVER.PSS` (byte-identical to AC3) |
| **Save paths** | `/BASLUS-20435*` (+ emblem import from AC2 `20014` & AC2:AA `20249`) | `/BASLUS-20644*` (+ save/emblem import from AC3 `20435`, AC2 `20014`, AC2:AA `20249`) |

## Lifter & VU microcode compatibility

Both games work with the unmodified `ps2-port-engine` lifter and VU recompiler:

- **Armored Core 3 (`SLUS_204.35`):**
  - `analyze.py`: 6,682 functions discovered (96.8% of `.text` proven code), 57 kernel syscalls named.
  - `lift.py`: **6,678 / 6,682 functions lifted (99.94%)**, 4 refused (`2 cfc2` unmodelled VU0 flag register, `1 vsqi.xyzw`, `1 vlqi.xyzw` — identical `libvu0` refusals to Deimos/AC2:AA).
  - `vudiscover.py` + `vurecomp.py`: **22 entry points** (21 unique microprograms, 2,640 instruction pairs), all compile cleanly.
- **Silent Line (`SLUS_206.44`):**
  - `analyze.py`: 7,860 functions discovered (96.2% of `.text` proven code), 60 kernel syscalls named (includes **all 57** AC3 syscalls + 3 extra).
  - `lift.py`: **7,856 / 7,860 functions lifted (99.95%)**, exact same 4 `libvu0` refusals.
  - `vudiscover.py` + `vurecomp.py`: **24 entry points** (23 unique microprograms, 2,847 instruction pairs), all compile cleanly.
- **Combined deduplicated VU table:** Passing both manifests to `vurecomp.py` produces **30 programs (3,515 pairs)** — **16 of 22 AC3 entry points (15 of 21 unique blobs, 1,972 pairs) are byte-for-byte identical in Silent Line**.
- **Kernel & ABI parity:** Both games use modern SDK 2.4+/2.7 `libkernl` alarm syscalls (`0xFC`/`0xFD`/`-0xFE`/`-0xFF`), plain C (Silent Line's `.ctors`/`.dtors` are empty `FFFFFFFF 00000000` sentinels), and `ps2host`'s multi-`PT_LOAD` ELF loader handles both cleanly.

## IOP modules & audio stack divergence

Both titles use the same underlying Sony audio modules (`LIBSD.IRX`, `MODHSYN.IRX`, `MODMIDI.IRX`, `MODSEIN.IRX` [added since AC2/AC2:AA], and `SDRDRV.IRX` on RPC `0x80000701`), but FromSoftware rewrote their IOP RPC wrapper layer between AC3 and Silent Line:

- **Armored Core 3 (3 custom sound RPC servers):**
  - `FSIOPSND.IRX` (`fslibsnd_driver`, RPC `0x1010`) — imports `libsd`, `modmidi`, `modhsyn`, `modsein`, `cdvdman`, `timrman`.
  - `FSIOPAPM.IRX` (RPC `0x1234`) — ADPCM voice streaming, imports `cdvdman`, `libsd`, `modhsyn`, `ioman`.
  - `ACIOPSS.IRX` (`acsnds_driver`, 119 KiB, RPC `0x3000`) — AC3 sound/ADS streamer, imports `libsd`, `cdvdman`, `modhsyn`.
  - Other custom RPCs: `ACIOPUTL.IRX` (`0x5000`), `FSIOPCOM.IRX` (`0x1030`), `FSIOPUSB.IRX` (`0x1020`), `FSIOPUMS.IRX` (`0x1021`).
- **Silent Line (modular `FSSD` v2, 1 unified sound RPC server):**
  - `FSSD.IRX` (RPC `0x101A`, exports `fssd@0x0201`) — core sound RPC dispatcher.
  - `FSSDADS.IRX` — ADS (`SShd`/`SSbd`) streaming plugin importing `fssd@0x0201`, `cdvdman`, `libsd`.
  - `FSSDEVAG.IRX` — VAG ADPCM voice streaming plugin importing `fssd@0x0201`, `libsd`.
  - `FSSDSYTH.IRX` — synth/MIDI/SE plugin importing `fssd@0x0201`, `modmidi`, `modhsyn`, `modsein`, `libsd`, `timrman`.
  - Other custom RPCs: `ACIOPUTL.IRX` (`0x5000`), `FSIOPCOM.IRX` (`0x1030`), `FSIOPUSB.IRX` (`0x1020`), `FSIOPUMS.IRX` (`0x1021`), `ILTRANS.IRX` (`0x80000BE7`–`0x80000BE9`).

**Porting plan for audio:** Both titles start on `ps2host`'s IOP VM (`RunModule`) for immediate bring-up. When moving to native sound, the mixer, synth (`MODHSYN`/`MODMIDI`/`MODSEIN`), `SDRDRV`, `ADS` PCM streamer, and `VAG` decoder live once in `port/sound/`, with two thin RPC frontends (`ac3` for `0x1010`/`0x1234`/`0x3000` and `ac3sl` for `0x101A`).

## Codegen & guest-address mapping

Despite high engine/string overlap (68.4% of AC3 strings appear in Silent Line), upgrading from SDK 2.4.2 to SDK 2.7.0 recompiled the binary with a newer EE-GCC (~1,180 additional functions), so only ~9.6% of functions match strictly after masking relocations. All guest-address hooks (`libmpeg`/FMV, controls, widescreen, high FPS, prompts, HD fonts) therefore use per-game address tables in `port/ac3/` and `port/ac3sl/` while sharing implementation logic in `port/`.

## Bring-up milestones & mapped addresses

Both titles boot from one unified `layered` executable with **100% AOT VU1 execution** (identical VU1 entry points `0x1000` and `0x1590`) through `crt0`, IOP reboot, `AC3DATA.BIN` loading, Agetec / FromSoftware splash screens, opening FMVs (`AC3_OP.PSS` / `OPENING.PSS`), and into the title screens:

| Role | AC3 (`SLUS_204.35`) | Silent Line (`SLUS_206.44`) | Notes |
| --- | --- | --- | --- |
| SDK `_InitAlarm` BIOS patcher (`0x80076000`) | `0x002DAFB8` | `0x00318E60` | Overridden to no-op; `ps2host` provides native alarms |
| SDK kernel BIOS patcher (`0x80075000`) | `0x002E2A38` | `0x00319D10` | Overridden to no-op; `ps2host` provides native EE kernel |
| `TerminateThread` (`0x25`) FMV teardown workaround | `0x002DA0B0` | `0x00310D30` | `ps2-port-engine` lacks syscall `0x25`, leaving Sony `mpegstr`'s priority-0 `defaultTh` (`0x001617E0` in AC3) starving `main` (priority 3) after FMV exit. Routed to `SuspendThread` (`0x37`) until upstream implements `TerminateThread`/`DeleteThread`. |
| Mid-function entry (`atexit` after noreturn `abort`) | — | `0x003333A0` | Lifted via `games/ac3sl/config/discovered.txt` |
| Bring-up IOP sound RPC stub | `0x3000` (`ACIOPSS.IRX`) | `0x101A` (`FSSD.IRX`) | AC3's `ACIOPSS` calls unimplemented `cdvdman#37` (`sceCdCallback`); SL's `FSSD` calls unimplemented `sifcmd#15` (`sceSifBindRpc`) and polls `0x40000800` until non-zero (`1`). Both stubbed cleanly until native `port/sound/` is wired. |

