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
| `TerminateThread` (`0x25`) / `DeleteThread` (`0x21`) | — | — | Now implemented in the engine (`host/src/threads.cpp`). Sony `mpegstr` tears its priority-0 decoder threads (`0x001617E0` AC3, `0x00299650` SL) down with them after every movie; without them they starved `main`. The earlier `SuspendThread` override is gone. |
| Mid-function entry (`atexit` after noreturn `abort`) | — | `0x003333A0` | Lifted via `games/ac3sl/config/discovered.txt` |
| IOP sound RPC (`LAYERED_SOUND_VM=1` only) | `0x3000` (`ACIOPSS.IRX`) | `0x101A` (`FSSD.IRX`) | In the VM, `ACIOPSS` needs `cdvdman#37` (`sceCdCallback`) and `FSSD` needs `sifcmd#15` (`sceSifBindRpc`), so they stay stubbed there; the default path is native (below). |
| Mid-function entry (method via pointer table `0x004BB360`) | `0x001527F8` | — | `games/ac3/config/discovered.txt`; static evidence, not hit yet |
| Per-mission setup function (entry 48 of the table at `0x004A6F20`) | `0x001340F0` | — | `games/ac3/config/discovered.txt`; crashed the MT training exercise mission (#15) |
| Shared function tail, jumped to with a plain `j` | — | `0x00139D00` | `games/ac3sl/config/discovered.txt`; crashed the Arena match against 7th Heaven (#19) |
| Other shared tails of the same kind | `0x002C1C00` | `0x00181288`, `0x00181290`, `0x00271D40` | each game's `discovered.txt`; static evidence (every `j` checked), not hit yet |
| Function after crt0's `Exit` stub (called via `0x0033EB2C`) | — | `0x001001D8` | `games/ac3sl/config/discovered.txt`; hit in the first mission |


## First mission

The engine's switch-table analysis (`engine/ps2decomp/analysis.py`) now also
resolves three GCC shapes it missed: a table `%hi` hoisted into a callee-saved
register in the prologue, a bound tested on the register the case number is
copied from, and a case number reloaded from the same stack slot. Seven jumps
changed (AC3 `0x001D8FAC`, `0x00274494`, `0x0028D2B8`, `0x002B82F0`; SL
`0x0019C30C`, `0x001A8604`, `0x0033A854`); AC2:AA's 223 tables are unchanged.
AC3 stopped at the mission briefing (`0x001D8FF8`) without it.

Both games reach their first mission with the scripts in
`games/<id>/port/runs/first_mission.args` (replace `{memcard}` with an empty
directory): AC3 the Raven test (moving through the city at frame ~6100), SL
"Eliminate Rogue Engineer" in Old Layered (walking to the A BLOCK gate at
~6900). Headless `--gpu` frames match the software GS (PSNR 34-39 dB). Both
scripts fire the rifle with Square, the default fire button in both games (R1
turns, Triangle changes weapon): holding it 300 frames takes the rifle from
200 to 107 rounds in AC3 and Silent Line alike.

## FMV (native libmpeg HLE)

`port/ac3/ac3_fmv.cpp` and `port/ac3sl/ac3sl_fmv.cpp` register the ten
`sceMpeg*` entry points, matched against AC2:AA's libmpeg by masked signature
and the movie players' call pattern, plus the FMV field kick (`port/fmv.cpp`,
Deimos's no-shake fix):

| Function | AC3 (PsIIlibmpeg 2420) | SL (PsIIlibmpeg 2700) |
| --- | --- | --- |
| `sceMpegInit` | `0x002E92B0` | `0x00320450` |
| `sceMpegCreate` | `0x002E9350` | `0x00320500` |
| `sceMpegDelete` | `0x002E9558` | `0x00320710` |
| `sceMpegGetPicture` | `0x002E9588` | `0x00320758` |
| `sceMpegGetPictureRAW8` | `0x002E95D0` | `0x003207A0` |
| `sceMpegSetDecodeMode` | `0x002E9668` | `0x00320848` |
| `sceMpegIsEnd` | `0x002E96A0` | `0x00320880` |
| `sceMpegIsRefIErr` | `0x002E96B0` | `0x00320890` |
| `sceMpegReset` | `0x002E96C0` | `0x003208A0` |
| `sceMpegAddCallback` | `0x002E9768` | `0x00320950` |
| FMV GIF field kick | `0x00162E28` | `0x00298C10` |
| Embedded `.m2v` Init / Decode / Upload / Draw / Close / Reset | `0x001D42F8` / `0x001D44C0` / `0x001D4578` / `0x001D45F8` / `0x001D47A0` / `0x001D47E8` | `0x001477A0` / `0x00147978` / `0x00147A30` / `0x00147AB0` / `0x00147C50` / `0x00147C98` |
| Embedded `.m2v` `sceMpeg` struct / active flag | `0x0070A520` / `0x005F0B40` | `0x005C3910` / `0x0059C9A8` |

The games demux PSS themselves (mpegstr style) and feed the IPU over DMA4, so
no demux functions are hooked. Movie audio goes through `SDRDRV`
(`0x80000701`). Mail video attachments and AC3's embedded logo loop use a
separate in-memory `.m2v` texture player (`ac_mpeg`), not a blocking
fullscreen movie player: `port/fmv.cpp` (`RegisterEmbeddedMpeg`) decodes it
natively into the guest image buffer as column-major 16x16 RGBA32 macroblocks
(alpha `0x80`) with a 0-based `mp->frameCount` (preserving `mp->width` /
`mp->height` on `Reset` so AC3's same-frame upload and draw work), keeping the
fullscreen GPU YUV420 presenter strictly for `mpegstr` FMVs.

## Widescreen

`port/widescreen.cpp` follows the engine's `aspect` setting (`--setting
aspect=16:9` headless). At 4:3 every hook calls the game's own code untouched
(first-mission frames byte-identical to the unhooked build). Wider pictures get
Hor+ 3D, narrower ones Vert+. The 2D is moved in the GIF packets as they are
sent (Deimos's AC2:AA design): the HUD by `ps2host::hud` anchors (F10 editor,
corners by default), menus, titles and splash art kept 4:3 in the middle,
full-width fills and strip backdrops stretched (also inside marker scopes:
AC3's cutscene fades go out under `0x00158D58`), sprites tied to the 3D (lock
markers) brought to 4:3 about the marker's projected point where it is known
(SL), else each about its own centre. Movies switch the picture to
4:3 while they play. Both games draw 2D in a 640x224 field at XYOFFSET
(1728, 1936), so GS (2048, 2048) is the screen's middle.

| Role | AC3 (`SLUS_204.35`) | SL (`SLUS_206.44`) |
| --- | --- | --- |
| `sceVu0ViewScreenMatrix` (a0 dst, f12 scrz, f13 ax, f14 ay, f15/f16 cx/cy) | `0x002E6858` | `0x0031D950` |
| Main projection, rebuilt each frame (gameplay, cutscenes; widened) | `0x00427480` | `0x0035F400` |
| Front-end / menu / garage cameras (widened, off-centre cx moved in) | ra `0x002C4C18` (`F_002C4A80`, objects `0x005CAD80`, `0x005CAF00`) | ra `0x00276970` (`F_002767D8`) |
| Left untouched (offscreen, ay +-1) | `0x00427500`, `0x01C1xxxx` RTT, stack (`F_002C4FD8`), `0x0048E350` pad camera | env map `0x005C9090/9190`, shadows `0x005CA880`, `0x0035F780`, `0x004E9C00`, `0x003A9FD0`, `F_00198CD8` |
| Camera array, scrz (FOV) at +0xEC | `0x00427900`, stride 0x100 | `0x0034B280`, stride 0x100 |
| 4:3 cull frustum from 320/scrz, 224/scrz (run with scrz x Squeeze) | `0x0026C450` (camera `*0x005F1780`) | `0x00193F40` (camera `*0x0059CF18`) |
| 2D GIF send (a0 address, a1 qwc): scratchpad / RAM | `0x00261440` / `0x002615B0` | `0x00189A80` / `0x00189BE8` |
| Front-end GIF send (a0 end; start table / index) | `0x0027F8A8` (`0x005F1A20` / `0x005F1A28`) | `0x001F76C0` (`0x0059D760` / `0x0059D768`) |
| Mission HUD scope (anchors by cell) | `0x00140080` (script interpreter, handlers at `0x004B81A0`; one override shared with high fps in `ac3_high_fps.cpp`) | `0x002E8B68`; layout list `0x002F9BC8`, radar `0x002EEEF0`, weapons `0x002F7EE0` (split screen `0x002F83F8`) |
| MESSAGE box | `0x0013E4E8` | `0x002F1DF8` |
| Cockpit (`Draw::kCockpit`); its display texture cleared / drawn (`Draw::kOffscreen`) | | `0x002F7C48`; `0x002F75F8` / `0x002F77C8` |
| Pause menu draw (Mission / Arena / Versus, `Draw::kMenu`) | `0x002728F0` | `0x001AD2C0` |
| 3D markers (lock boxes, LOCK) | `0x002725A0`, `0x00158D58`, `0x0012B130` | `0x001A79C0` |
| Lock-marker loop (entry stride 0x80; its point projected by `0x00189C48` from ra `0x002ED238`, smoothed GS x/y kept at entry+0x70/+0x74) | | `0x002ED170` |
| Blocking movie players (4:3 while playing) | `0x00161018` | `0x002992A8` |
| Embedded `.m2v` sprite draw (`Draw::kMenu`, e.g. Mail video) | `0x001D45F8` | `0x00147AB0` |

The FCS lock box is left as drawn: in the 16:9 runs it narrows by 3/4 with
the Hor+ projection in both games (SL's `F_002EDB20` under `0x001A79C0`, AC3's
line packets under `0x002725A0 > 0x00126988`), so it is projected from the 3D
and keeps matching the lock cone.

The AC3 briefing (`0x0013B208`) writes the GIF's DMA registers inline from its
emitters (`0x0013C400`, `0x0013C6D8`, `0x0013CA38`, `0x0013CD88`, `0x0013BE48`,
`0x0013C1E0`, `0x0013D0A0`), so there is no send function to hook: its scope
places the GIF channel's transfers as they go (the engine's `SetPath3Filter`,
active only inside such a scope). Its blue backdrop is a 5x5 grid of 128x48
sprites, left stretched; the text, logo and frame are 4:3 in the middle. About
80 AC3 functions write the GIF registers inline; others found stretched take
the same `InlineScopedOverride`.

Silent Line's cockpit view (HUD layouts 5 and 6 at `gp-0x3AEC`, files `0x23` and
`0x24`) is 4:3 screen-space sprites and polygons around the HUD. Over 4:3 its
sides (250 of 640 units each) move out with the HUD's corners in their own
shape, so the AP and radar stay in their frames, and the middle stretches
between them. Its display panels show a 256x256 texture the HUD's layout list
draws into. Its XYOFFSET goes out in another packet, so the 2D placement can't
tell it from the screen: that draw has its own scope and stays untouched,
otherwise the texture came out squeezed and partly uncleared (#36).

VS split screen is two 320-wide views, each with its own HUD. Over 4:3 player
1's radar and weapon list stay at the middle, player 2's go right (#30). At 4:3
the FCS lock box is wider than one view, so only its top and bottom lines show:
the game's own layout, untouched.

Menu UI alignment & HD texture fixes over 4:3 (issue #5):
- **Pause menu (`Draw::kMenu`)**: AC3 (`0x002728F0`) and Silent Line (`0x001AD2C0`)
  draw the in-mission and Arena/Versus pause modal (dark backdrop, header/button
  sprites, prompt text, and 6 border lines) via `SendSpr`/`SendRam` outside any
  widescreen scope; scoping both as `Draw::kMenu` centers the modal at 4:3
  (`200..440` at 16:9) and normalizes AC3's `+0.5` texel UVs so the adjacent
  atlas row below `QUIT MISSION` / `QUIT VERSUS` no longer bleeds in.
- **PATH 2 menu sprites (`EnableMenuPath2`)**: both games emit the shop/assembly
  part-preview backdrop and Z-buffer clear (`prim = 0x156`, `FST=1`) over VIF1
  DIRECT (PATH 2), bypassing `MenuSend`. A persistent-`XYOFFSET_1/2` PATH 2
  filter places only `FST=1` textured 2D sprites on the `(1728, 1936)` screen
  field and skips offscreen `(2016, 2016)` envmap draws.
- **3D menu floor shadow double-scale**: the AC's soft floor shadow
  (`prim = 0x5C`, `FST=0`, perspective `Q != 1`) is already projected by the
  widened 3D menu camera before `MenuSend` submits it; `Draw::kMenu` now skips
  non-sprite primitives with perspective `Q` so X is not scaled twice, while
  still placing 2D UV triangles (`0x14C`, `0x15C`).
- **Half-texel sprite UV normalization (`NormalizeSpriteUv`)**: hundreds of 2D
  sprites specify `u = I+0.5 .. J+0.5` (and menu font foregrounds `v0` ending
  in `.25`, `v1` ending in `.50`), which wrap/bleed under `REPEAT` once
  widescreen shrinks X (`tex_per_px > 1.05`). Subtracting `0.5` texel (8 units
  in 10.4 fixed point) for placed multi-texel `FST=1` sprites removes the
  hairline fringes and keeps HD texture sampling aligned.
- **HD UI atlas cleanup (`port/prompts.cpp`)**: when built-in HD texture
  upscaling is active without a user texture pack, three shared 256x256 atlases
  get cell-clamped alpha-weighted 4x overrides (toggled live with `Tab`):
  the menu font `344246b9d5b735c2` (strips opaque green margin filler and
  clamps per glyph cell), menu chrome `cc95c7ca3d7eec81` (clamps sub-region
  seams including PlayStation prompts without replacing the PS button strip),
  and AC3 selection glow `a0d0943a0ba42210` (clamps `x=96` and `y=192` splits
  so wrap-around text cannot bleed into the glow box).

## Native sound

`port/sound/` is Deimos's native sound core (FSIOPSND, FSIOPAPM, SDRDRV, ADS,
synth, sequencer, mixer, Steam Audio spatial) in `layered::sound`, with two
adapters:

- **AC3** (`port/ac3/ac3_sound.cpp`): FSIOPSND `0x1010` (AC2:AA's protocol plus
  `0x1120`-`0x1170`, `0x11B0`, `0x411C0`, `0x81110`, `0x81180`), FSIOPAPM
  `0x1234`, and ACIOPSS `0x3000`'s ADS (`0x1000`-`0x1070`) over the same core
  stream inputs. ACIOPSS takes a core over from an FSIOPSND stream rather than
  failing, as its own channel table does.
- **Silent Line** (`port/ac3sl/ac3sl_sound.cpp`): FSSD `0x101A`, whose top
  nibble picks the plugin: FSSDSYTH 4 (FSIOPSND's procedures shifted left 4),
  FSSDADS 5 (1 success, 0 failure), FSSDEVAG 3.

**Radio voices** (`port/sound/vag.cpp`): the mission briefing and in-mission
radio voices are ACIOPSS's `acvag` in AC3 and FSSDEVAG in Silent Line, the
same module built twice (AC3 answers -1 for failure, Silent Line 0). The clip
is a headerless VAG body the EE holds in its own RAM, clips back to back; the
module plays it on core 1 voice 23 from a two-half ring in SPU RAM
(`0x1E0000`), pitch `rate * 4096 / 48000`, ADSR `0x80FF`/`0xDFE0`, no reverb.

| AC3 `0x3000` | SL `0x101A` | what it does |
|---|---|---|
| `0x0` (with acads) | `0x30010000` | vagInit: idle, core 1 voice 23, volume 0 (SL answers 1) |
| `0x30` | `0x20000` (FSSD's) | binds the EE's server: AC3 `0x3010`, SL `0x102A` |
| `0x2000` | `0x32000000` | Setup(IOP buffer, size, rate, half): reads the first two halves, status `0x4002`; 1, or failure while busy |
| `0x2010` | `0x32010000` | Start: from 3 or 6, keys the voice on |
| `0x2020`/`0x2030` | `0x32020000`/`0x32030000` | SetCoreVoice / SetSpu2Addr |
| `0x2050` | `0x32050000` | TransFinish: the EE's DMA of a half is done |
| `0x2060` | `0x32060000` | Close |
| `0x2070` | `0x32070000` | GetStatus |
| `0x2080` | `0x32080000` | Volume(left, right): the voice's VOLL/VOLR at once |
| `0x2090` | `0x32090000` | Pause: volume 0, key off, status 6 |

The IOP pulls the clip: for each half it calls the EE's server (AC3 procedure
`0x2040`, SL plugin 3's `0x2040000`) with (read position, size); the EE copies
that much from its record's clip address (word +8 of AC3's `0x623570`, SL's
`0x1EEEE50`) into the IOP buffer by SIF DMA and, when its per-frame tick sees
the DMA done, sends TransFinish. The EE's tick polls GetStatus every frame:
3 (the first two halves are in SPU RAM) -> Start; 8 -> Close. The module sets
8 at the IRQ it arms last, when the voice reaches the clip's second to last
block. In between the status is 4/5/7 (`0x4000` while a read is out) or `0xA`
(waiting for the next half's IRQ). With Setup failing (the old stub answered
0) the EE closed every clip at once: no voices.

Native, Setup decodes the whole clip from the EE record's address (the host
has no IOP-to-EE RPC, and the EE holds the clip before Setup), and `vag::Mix`
plays it into core 1's dry mix beside FSIOPAPM, through core 1's main volume.
Status 3 at once, `0xA` while playing, 8 at the second to last block. The
game's own volume (its voice setting scaled into Volume) applies as VOLL/VOLR.
In the first missions every clip plays out at its own length (AC3 10 clips,
SL 7, the briefing ones cut by the script's Cross presses as the game's
skip), the mix gains exactly the clip decoded from EE RAM (correlation
> 0.999), nothing else in the audio changes, the frames stay identical, and
the same holds at `PS2HOST_FRAME_RATE=120`. AC3's mission briefings (Defend
the Arena, from a save) are acvag clips too; no AC3 run here calls FSIOPAPM
(its `0x1234` bind, EE `0x2D2368`, has no direct caller).

**SE ports** (the surround sound setting): with the game's sound option on
its third mode (the EE's `0x001376D0` with 2, AC3; the save's setting), the
EE sets stereo, then turns synth ports 4 and 6 into SE ports (AC3
`0x1160`(port, MODSEIN context), SL `0x11600`; SL's `0x11100` turns a port
back to MIDI). MODHSYN parses an SE port's stream with its SE parser
instead of the MIDI one (the port's `portMode` byte 1): MIDI bytes there are
skipped, so the MIDI-format records the EE still sends those ports (a few
looped notes at the mission's start and their FD updates) are dropped, as
the original's. A record is `FE`, a flag, a 32-bit id (`0x10000000 + n`), a status
whose low nibble names the **bank slot**, then for `9x` (note on) and `Ax`
(note on, off at velocity 0): program, key, velocity, the pan if the flag is
set, and a 14-bit raw SPU pitch (0: from the key). The note plays that slot's
program on channel 0 like a MIDI note (splits, samples, voice allocation,
ADSR), its velocity through the sample set's velocity curve (low nibble:
identity, `0x80 - v`, `v*v/127` and their mirrors; the EE keys every SE at
velocity 1, which the SE banks' curve makes full volume). A note-off releases the
held voices of that slot, program, key and id. `Bx`/`Cx` records (SE
controls) are not sent by AC3 and are skipped.

The SE's volume and pan come from the EE, every frame: AC3 `0x411C0`
(`s16 left[15], right[15], base, count`: ids `base * 15 + i`), SL
`0x411C00` (16 of `{left, right, program, id, HD}`, scaled by the program's
volume / 127, phase-inverted values toward `0x7FFF`), and `0x11B0` for one
id. They queue up to 127 entries; at the end of the tick FSIOPSND's
`atick_SetSurroundVol` finds each id's voices on every port
(`sceHSyn_SERetrieveVoiceNumberByID`, also RPC `0x1170`(port, n) with the
voice numbers `core * 24 + voice` in `0x81180`'s table) and writes VOLL/VOLR
directly; the synth's own volume writes only happen when its value changes,
so the EE's stay. Before this the SE ports stayed MIDI ports: every mission
SE sent as an FE record (weapons, hits, explosions, boost) was dropped,
"no SFX in mission" for a player with that setting. From a save with it
(AC3's Defend the Arena), the mission's level now follows the original
modules' (`LAYERED_SOUND_VM=1`) within 0.3 dB in every 25-frame window
(before: 3.3 dB under it, nothing over the music), each Square press fires
port 4 program 45 every 25 frames, the frames and the radio clips are
unchanged. At `PS2HOST_FRAME_RATE=144` the SE goes out once a game step: in a
run with no input the SE records are the same ones in the same order as at
60 fps; with input (firing, boosting) the gameplay diverges, so the records
do too, but the per-step counts match (8081 vs 8080 SE flushes, 14135 vs
14130 `0x411C0` volume packs) and nothing doubles. The first-mission scripts (stereo) are
bit-identical in both games.

**Headphones (3D HRTF)** (`audio_mode=hrtf`, AUDIO > Output mode, switched
live): AC3 and Silent Line keep AC2's 3D SE manager, grown: 63 slots of 0x80
bytes (AC3 `0x004B2B80`, SL `0x00543780`) that the EE's SE tick (AC3
`0x00137AF8`, SL `0x002DDB10`) walks every game step. A slot is `s8` active,
`s8` type (2 positional; 0 a plain timed SE; 100 fading out), +4 the address of
its emitter's live position (an AC, a shot, an explosion), +8 the audible
radius, +0xE the volume, +0x3A the pan, +0x36 the voice handle, +0x28 ticks
since it started. For a positional slot the tick (AC3 `0x00138DB8`) takes the
distance and the bearing `atan2(dx, dz)` from its listener: the camera
(`0x427910 + index * 0x100`, eye at +0, yaw at +0x14) pushed forward along the
yaw by the sound config's +0xC4, left at config + 0xA0 (yaw + 0xB0; config is
AC3 `*(gp - 0x54B8)`, SL `*(gp - 0x3C50)`). Volume falls linearly from full at
10 units to 0 at the radius; pan is `64 + sin(bearing) * k` (0..127, the rear
folded to the front) in stereo, a Pro Logic style ±0x1FF (the rear phase
inverted on one side) on the surround setting; pitch gets a doppler from the
distance's change. With 2 players (`*(gp - 0x422C)`, SL `*(gp - 0x5084)`) the
tick drops the bearing: volume and pan come from the two cameras' distances. The world is
AC2's: Y down, +X right of a camera at yaw 0 looking down +Z.

An SE's id is its slot: the stereo setting's FD note-on carries it as the FD
id, the surround setting's FE record as `0x10000000 + slot`. So
`spatial::ObserveSeManager` reads the table read-only after each SE tick
(an override of it, native sound only): listener, each positional slot's
position (a slot whose ticks go back started a new SE), and syn's key-on binds
the voice to its slot. In HRTF mode the mixer takes such a voice's level from
its louder side (the near side keeps the full level under both settings'
pans, the far one maybe phase inverted) and Steam Audio's binaural effect
gives it a direction only: the game's distance volume and doppler stay, its
pan goes. Everything else (BGM, radio, menus, 2D SE, the reverb) is mixed as
in stereo. The game's L/R matched the HRTF's side in every logged SE (game pan
> 64 <-> source to the right). 5.1/7.1 (the core has them) are not offered:
`--audio-wav` records only 2 channels (the first writer locks it), so they
weren't checked end to end. Split screen is stereo. Switching back to stereo
live flushes the part-mixed 256-frame HRTF block (dropping it spliced the
output: a 33389 step), so a mid-mission HRTF -> stereo switch keeps every
sample and rejoins the stereo run bit for bit 80 samples later; the 3D voices'
HRTF tails are cut there.

Checked (`LAYERED_SPATIAL_LOG=1` logs each 3D voice's 256-frame block,
direction and level; `LAYERED_SPATIAL_SOLO=1` outputs the 3D voices alone):
with `audio_mode=stereo` both first missions and AC3's Defend the Arena from a
save (surround setting) are bit-identical to before, audio and frames. In HRTF
mode the frames stay identical; blocks one SE dominates give, from the WAV, a
source on the left 3.4 dB louder in the left ear and 0.56 ms earlier there
(Defend the Arena, 304 blocks), one on the right 4.1 dB louder and 0.48 ms
earlier on the right (AC3's first mission, 191 blocks), ahead and behind
within 1.2 dB and 0.04 ms. Turning the AC (Left held) sweeps an enemy from
x -0.99 to +0.6 and the mix from +3.0 dB / 0.7 ms left to centre. Loudness per
0.5 s stays within 1.6 dB of stereo (median 0.00 dB); stretches 2 s from any
3D SE correlate 1.000000 with stereo, and with no listener the HRTF path
equals stereo but for clipped samples. The same at `PS2HOST_FRAME_RATE=144`
(left 3.4 dB / 0.69 ms). In real time (`--audio` with
`PS2HOST_AUDIO_MUTE=1`) Defend the Arena takes the same CPU in both modes (590
s user over 150 s) and the ring never runs dry in the mission. Steam Audio logs
`[sound] Steam Audio 4.8.1 loaded` at the switch.

Title BGM matches the disc's ADS decode (SNR ~20 dB) in both games, AC3 native
matches the IOP VM path, and menu SE plays. Not done yet: SE controls (`Bx`,
`Cx` records), user velocity tables, and an in-game check of ACIOPSS's ADS
streams. `LAYERED_SOUND_LOG=1` logs every call, every SE record
(`[sound] SE port n at T us: bytes`) and the radio clips with their times.
`layered_sound_tests` holds the core's tests (native against SPU2 parity, the
radio voice stream, an SE port, the SE manager feed to HRTF and the setting).

## High FPS

The FRAME RATE setting (60, 120, display) works in both games' missions:
`port/high_fps.cpp` on the engine's `ps2host/high_fps.h`, the addresses in
`port/ac3/ac3_high_fps.cpp` and `port/ac3sl/ac3sl_high_fps.cpp`. Both mission
loops run one step and one picture a pass (no counted step loop), and both
already have a "draw without stepping" path, link play's wait for the other
console: a picture between steps takes it, so a step runs as at 60 by
construction. Menus, garage, briefing, loading and movies are other loops
and stay at 60 (the flip's other call sites leave; link play, split screen,
pause and loading inside the loop too).

Both draw a frame's 3D list at the **next** frame's start, and the list reads
by address (DMA CALL / REF): the view slot's half for the camera (VU1 0x00 /
0x1C) and the objects' matrices. So a picture between steps is placed right
around that kick, between the slot's two halves (this step's and the last)
and between the last two steps' matrices, and put back after it: nothing in
a step ever sees a placed value. The draw's own copies of the camera
(`0x00427600` / `0x0035F600` ...) are placed too, for the CPU and HUD.

| Role | AC3 (`SLUS_204.35`) | Silent Line (`SLUS_206.44`) |
| --- | --- | --- |
| Mission loop (flip's call site) | `0x00271560` (`0x002720E0`) | `0x001A6A30` (`0x001A6AC4`) |
| Flip | `0x00261230` | `0x00189848` |
| `sceGsSyncV` (the blank) | `0x002D8CC8` | `0x0030F960` |
| ...its two loops polling `INTC_STAT` | `0x002DA730`, `0x002DA7D0` | `0x003113B0`, `0x00311450` |
| List kick at the frame's start (call site) | `0x00264380` (`0x0026F970`, after the bone copy `0x0025F2F8`) | `0x001A64D8` (`0x001A6B60`, copies pool 2 to pool 3) |
| Frame start: pad, skipped between steps | `0x0026F980` (`0x00271680`) | `0x001A4610` (`0x001A6B68`) |
| Step gate | `0x00128FB8` (`0x002718D4`): fp (`$s8`) = 0 | `0x001A6FE0` (`0x001A6B70`): `GS+0x10` = 0 |
| Game's step counter | `gp-0x5770` `0x005F0280` + fp | `gp-0x4DC4` `0x0059D22C` + `GS+0x10` |
| After the steps / the draw | `0x00158CE8` (`0x00271DDC`) / `0x00267D98` (`0x00271E28`) | `0x00191318` (`0x001A6E44`) |
| View slot copy-out (a0 view, a1 dst, a2 kind, a3 half) | `0x0025D6A8` | `0x00198320` |
| View slots (stride `0x1A0`, VP/View/InvRot `+0x20/+0xA0/+0x120` + half `* 0x40`) | `*(gp-0x42F0)` | `*(gp-0x4F98)` |
| Matrices the kick reads | bones +0x00 (copied from +0x40), object lists `gp-0x5768/-0x5764/-0x5760`, ACs `0x005C0F00`, parts `0x005C1500`, misc `0x005C82A0` | matrix pool 2 (`*(gp-0x4D34)` entry 2, `0x018F9F00`) |
| Sprites the draw places itself: pointers / count (sprite `+0x18` type, `+0x1C` parent matrix or 0, `+0x40` position), drawn by | `0x00559980` / `gp-0x50BC`, `0x0017FFC8` | `0x00541120` / `gp-0x3D34`, `0x002BE820` |
| Once a step (skipped between steps) | sound `0x00137058`, `0x0013A998`; easing `0x001549D0`; task updates `0x00158CE8` (`0x00271DDC`) | checks `0x00173FA0`; easing `0x0017EF48`; sound `0x002DD670`, `0x002DD318`; task updates `0x002EB060` (`0x001A6DF0`) |
| Task list (count at -0x10, stride 0x20, +0x0C update, +0x08 draw: fades are drawn every picture) | `0x006FE610`, draws `0x00158D58` | `0x01E10540`, draws `0x002EB0D0` |
| Drawn each picture, state kept | the ACs' draws `0x001158B8` (`0x01E52500`-`0x01E58C00`), `0x001BF358` (`0x005F242C`), `0x00140080` (`0x004B82F0`) | - |
| Not single player (60) | game `0x005B5690`: `+0x08` >= 2, `+0x13`, `+0x1F`; views `gp-0x422C` != 1 | `GS` `0x004D1A00`: `+0x1B` 4/5, `+0x12`, `+0x20`, `+0x50`; views `gp-0x5084` != 1 |

Effect sprites (booster flames, muzzle flashes) are not in the list by
address: the draw itself makes their matrices from its copy of the camera and
the matrix each hangs from (a mount on the AC, outside the bones and pool 2).
So those parents are placed between the steps for the draw too. With the camera
placed and the parents left at the last step, the flames shook against the AC
on every picture between steps, up to 14 lines of 448 in a boost jump.

Those two loops are idle loops (`AddIdleLoop`) in real time alone, so the wait
for the blank sleeps instead of spinning a core. In virtual time they would
move the blanks and change the 60 runs.

Known limits: Silent Line's pool 2 is bump-allocated each step, so a step
that changes its size (a shot, a kill) is shown unblended (the larger
`frame_motion.py steps` every ~10 steps in its mission are not that: 60 has
them too, the game's own); effects and
projectiles placed in the world (no parent) and the lock box step at 60.
The VP half is a projection: its w column has to be blended with the rest
(kept from the step, AC3's pictures between steps came out zoomed out).

## Keyboard purge bindings

`port/purge.cpp` provides three optional, keyboard-only one-key purge bindings
(`bind.keyboard.game.purge_weapon`, `bind.keyboard.game.purge_left_arm`,
`bind.keyboard.game.purge_extension`, all `NONE` by default so nothing purges
unintentionally). Each holds the game's fixed shoulder chord (`L1 + R1 + L2 + R2`,
`0x0F00`) plus the live button mask from player 1's Key Assign table for 6 pad
reads (so a 1-frame tap still registers cleanly even at 144 fps, while a held key
only triggers once on the button's press edge):

- Action `4` (Weapon change, default `Triangle`): right arm / back / inside weapon
- Action `7` (default `Circle`): left arm part
- Action `13` (default `L3`): extension

| Role | AC3 (`SLUS_204.35`) | Silent Line (`SLUS_206.44`) |
| --- | --- | --- |
| Player-1 Key Assign table (16 × `u16`) | `0x004F57E0` (`0x004F50A0 + 0x740`) | `0x003409C0` (`0x003402C0 + 0x700`) |
| Verified purge check disassembly | `0x001746F0` (`+0x75A` action 13, `& 0x0F00`) | `0x0011B240` (`0x0F00`) |

Opening the F9 settings panel clears any pending purge hold counters so binding
a purge key cannot leak a press back into gameplay when closing the panel.
Binding a purge key in the F9 panel also clears any other purge row using the
same key.

## Native mouse camera

`port/mouse_camera.cpp` (configured per title in `port/ac3/ac3_mouse.cpp` and
`port/ac3sl/ac3sl_mouse.cpp`) provides native raw mouse look and mouse weapon
bindings (`mouse_look`, `mouse_sensitivity`, `invert_mouse_y`, exposed in the
F9 PC SETTINGS panel's CONTROLS tab and `recomplauncher.json`):

- Raw relative deltas (`dx`, `dy`) write directly to the local AC's yaw (`+0x64`)
  and pitch (`+0x30`) right after the digital pitch update, zeroing angular
  velocities (`+0xA8`, `+0x40`) and pitch lockout (`+0x24`), and resetting the
  30 s idle timer only in state 0.
- In 3rd-person camera mode (`mode == 0`), both `prev_eye` (`cam + 0x10`) and
  `prev_target` (`cam + 0x30`) are rotated around the AC camera pivot so
  translational follow smoothing and wall raycast stay intact with zero angular
  lag; 1st-person mode (`mode == 1`) aims directly from `ac->yaw` and `ac->pitch`.
- Mouse buttons read the AC's live Key Assign table: LMB fires right/active
  weapon (action `6`), RMB triggers left arm / blade / event (action `7`), MMB
  centers the camera (actions `10 | 11`), and the scroll wheel pulses weapon
  change (action `4`) with a 1-frame gap for rising-edge detection.
- Relative capture activates only during live controllable gameplay (1P/splitscreen
  local human AC, alive, `cam_mode <= 1`, not replay/i.Link/cutscene) and releases
  automatically in menus, pause, map, F9 settings, F10 HUD editor, or focus loss.
  High-FPS grace frames prevent capture flicker between 60 Hz steps.
- The 3D overlay pass draws the targeting reticle (lock box) using the previous
  step's `ViewProj` matrix (`SlotCopy(..., which=1)`, matching the 1-frame-pipelined
  3D framebuffer) while reading the current step's `ac->yaw` and `ac->pitch`.
  `OnReticleDraw` subtracts the current step's mouse angular delta for the local
  AC so the lock box stays aligned with the displayed camera without judder,
  leaving controller/keyboard turning untouched.
- Both games solve the arm joints toward a world point (the lock's, or one straight
  ahead of the AC) in the AC input update, against body bones that only turn later in
  the step. The arms so lead the body by about a third of the step's turn. Buttons turn
  at a steady speed, so the lead is constant, but uneven mouse steps made the gun jump
  (#36). `OnAimPoint` turns the point back by the step's mouse yaw for the arm poses
  only, shots still use the real one. The body doesn't pitch, so pitch needs nothing.
- Mouse free camera (`mouse_free_camera`, off by default): the mouse moves only the
  camera, up to 90 degrees ahead of the AC. The lead is added to the AC's yaw and
  pitch only while the camera update runs. The port holds the game's turn button so
  the AC enters its own turn states, and `OnAcTurnUpdate` picks the step the turn
  function takes, to stop on the target. Both games read buttons through an 8-entry
  delay ring (AC3 `ac + 0xC0`, SL `F_0011EBC8`), so the AC still turns for about 4
  steps after the button's release. A hit that stops the AC turning (AC3
  `ac + 0x1BC4`, SL `F_0011C220(ac) + 0x20`) stops the follow too. Lock-on and the
  lock box use the AC's own angles, so the box trails the view. While a target is
  locked the camera also leans toward it by half its offset from the AC's aim, the
  games' own behavior, which can pull a leading view a few degrees until the box
  leaves the target.

| Role | AC3 (`SLUS_204.35`) | Silent Line (`SLUS_206.44`) |
| --- | --- | --- |
| AC input update (live call site) | `0x00167878` (`ra == 0x0026FC60`) | `0x001166E8` (`ra == 0x001A76F8`) |
| AC pitch update | `0x0016E188` | `0x00118988` |
| AC turn function (`f12` acceleration, `f13` top speed; every AC state) | `0x001709F8` | `0x0011B598` |
| AC movement function (`r5` world acceleration, `f12` top speed) / 8-direction mover | `0x00170CA8` / `0x00170B48` | `0x0011AED0` / `0x0011B780` |
| Camera update (camera, ...); its AC index at `+0x02` | `0x001968F0` | `0x00122080` |
| Targeting reticle (lock box) draw / FCS offset | `0x001274B0` (`+0x100`) | `0x002EDB20` (`+0xC0`) |
| Aim point (out, AC) / the arm poses' return addresses | `0x001773B8` / `0x0017A2D4`, `0x0017A34C`, `0x0017A5C4`, `0x0017A830` | `0x00110B10` / `0x00114270`, `0x001142EC`, `0x0011457C`, `0x00114810` |
| Pause menu / Map screen | `0x002727E8` / `0x0010E3B0` | `0x001AD188` / `0x0019FA78` |
| AC array (stride) | `0x004F50A0` (`0x2EC0`) | `0x003402C0` (`0x22A0`) |
| AC Key Assign / cam Y / idle timer | `+0x740` / `+0xCD0` / `+0xD14` | `+0x700` / `+0xC54` / `+0xC5C` |
| Pitch constants (acceleration `+0x04`, top speed `+0x0C`, clamp `+0x10`/`+0x14`) | `0x004F4A40` (`±1.1781`) | `0x003401E0` (`±1.1781`) |
| Camera array (stride `0x100`) | `0x00427900` | `0x0034B280` |
| Game state (`loading`/`mode`/`pause`/`local`) | `0x005B5690` (`+0x13`/`+0x1C`/`+0x1F`/`+0x28` s16) | `0x004D1A00` (`+0x12`/`+0x1B`/`+0x20`/`+0x28` s8, replay `+0x1D`) |
| Pads as last read (stride `0x24`: `+0` status, `+1` mode, `+4` sticks) | `0x005B01A0` | `0x0035AEC0` |
| Human player count (`*(gp - ...)`) | `0x005F1804` (`gp - 0x41EC`) | `0x0059D284` (`gp - 0x4D6C`) |

## Controller layouts

`port/controls.cpp` (settings `controller_layout`, `invert_look_y`; from Phobos
and Deimos) translates a player's controller in the live AC input update above:

- **Classic + Analog** keeps every button (the in-game Key Assign's) and adds
  twin sticks: left moves and strafes, right turns and looks.
- **Modern** replaces the controller's buttons with *Armored Core VI*'s TYPE A: R2
  fire, L2 / Triangle left arm, R1 weapon change, L1 extension, Cross / Circle
  boost, L3 Over Boost, R3 centre camera, through the live Key Assign table.
- Both games only read turning, looking and moving as buttons, so the sticks still
  hold those, and their travel scales the top speed the buttons build up to: the
  turn function's `f13`, the pitch top speed (shared by all ACs, so only changed
  around the player's own pitch update) and the movement function's `f12`. Full
  travel is the games' own speed, and a held turn, look or direction button keeps it.
- Movement is one of 8 directions (unit vectors at AC3 `0x004F5040`, SL `0x00340260`;
  `-z` forward, `+x` left). The port turns the movement function's acceleration to the
  left stick's angle in AC states `1`/`3` (walk), `5` (boost) and `8` (airborne), only
  for calls from walking and the 8-direction mover: AC3 also calls it to push an AC
  around (`F_0016E5C0`, `F_00178780`). The walk animation
  keeps its own pace.
- Replays only record the buttons, so one of an AC driven by partly pushed sticks
  does not follow the same path (the mouse camera has the same limit).
- Both games add D-pad bits for the left stick (beyond `0x40` of centre) to the
  buttons before the AC reads them: AC3 `F_00257860`, Silent Line `F_0014A190`.
  Both layouts take them out, or strafing would turn as well.
- The caller records its own copy of the buttons for the replay after the update
  (AC3 at `0x0026FC60`, Silent Line `F_001AD960`), so the translated ones are
  written back to it (the caller's `s0`).
- Key Assign's table holds 14 actions: forward, back, turn left, turn right,
  weapon change, boost, fire, left arm, strafe left, strafe right, look up, look
  down, Over Boost, extension. A new game's (both games, read in the first mission):
  Up, Down, Left, Right, Triangle, Cross, Square, Circle, L1, R1, L2, R2, R3, L3.
- Purging a part takes L1 + R1 + L2 + R2 held (`0x0F00`, whatever Key Assign
  says) as its action's button goes down (AC3 reads held at AC `+0xB4`, pressed at
  `+0xB8`). Modern gives those buttons other actions, so L1 + its D-pad purges:
  Right the weapon (action 4), Left the left arm (7), Down the extension (13). A
  press holds the shoulders one step, then the action too for one; one still held
  from a menu, or of two directions, does nothing.
- Modern's L1 alone is the extension as it is let go, so that a purge does not use
  it first. Both games take the extension as its button goes down (AC3 `F_001746F0`,
  Silent Line `F_00101E10`), so holding it never mattered.
