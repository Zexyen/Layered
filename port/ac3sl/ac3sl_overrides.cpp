#include "ac3sl/ac3sl_port.h"
#include "ac3sl/ac3sl_fmv.h"

#include <cstdio>
#include <vector>

#include "common_overrides.h"
#include "purge.h"
#include "ps2host/host.h"
#include "ps2host/iop_vm.h"
#include "ps2host/run.h"

namespace layered_ac3sl {
extern const ps2host::FunctionEntry kGuestFunctions[];
extern const std::size_t kGuestFunctionCount;
void F_003101B8(lifted::Context& c);
}  // namespace layered_ac3sl

namespace layered {

void RegisterAc3SlSound();  // ac3sl_sound.cpp
void RegisterAc3SlWidescreen();  // ac3sl_widescreen.cpp
void RegisterAc3SlHighFps();  // ac3sl_high_fps.cpp
void RegisterAc3SlMouse();  // ac3sl_mouse.cpp

namespace {

void NoOp(lifted::Context&) {}

void Ac3SlExecStoreImage(lifted::Context& c) {
    if (TryFastStoreImage(c)) return;
    layered_ac3sl::F_003101B8(c);
}

void RegisterAc3SlOverrides() {
    // Sony SDK 2.7.0 libkernl BIOS patchers (copy kernel-mode patch stubs to
    // 0x80076000 / 0x80075000 and invoke syscall 0x5B). ps2host already
    // implements the EE kernel services natively.
    ps2host::Override(0x00318E60u, NoOp, "SDK 2.7.0 _InitAlarm kernel patch (host alarms stand)");
    ps2host::Override(0x00319D10u, NoOp, "SDK 2.7.0 kernel 0x80075000 patch (host kernel stands)");
    ps2host::Override(0x003101B8u, Ac3SlExecStoreImage,
                      "sceGsExecStoreImage (async depth occlusion readback in real time)");

    RegisterAc3SlSound();
    RegisterAc3SlFmv();
    RegisterAc3SlWidescreen();
    RegisterAc3SlHighFps();
    RegisterAc3SlMouse();
    RegisterIlinkStub(0x0029C798u, 0x0029C628u, 0x0029C900u);
    // The keyboard's purge keys on player 1's Key Assign table (the AC at 0x003402C0, +0x700).
    // shortcut: player 1's AC only, give split screen's second AC if a keyboard drives it.
    RegisterPurgeKeys(0x003409C0u);

    // TODO(layered/ac3sl): Map SLUS_206.44 addresses for:
    //  - controls (twin-stick controller layout)
}

}  // namespace

GameSpec MakeAc3SlGameSpec() {
    GameSpec spec{};
    spec.id = GameId::kAc3Sl;
    spec.slug = "ac3sl";
    spec.short_name = "SILENT LINE";
    spec.title = "Silent Line: Armored Core";
    spec.subtitle = "SLUS-20644 (NTSC-U)";
    spec.executable = "SLUS_206.44";
    spec.sha256 = "50855902c33cf83b018f97650bd1ca5cd32f32fbc8e3f52bfd011ab892b017e4";
    spec.disc_setting = "disc_ac3sl";
    spec.functions = layered_ac3sl::kGuestFunctions;
    spec.function_count = layered_ac3sl::kGuestFunctionCount;
    spec.register_overrides = &RegisterAc3SlOverrides;
    return spec;
}

}  // namespace layered
