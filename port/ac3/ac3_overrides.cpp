#include "ac3/ac3_port.h"
#include "ac3/ac3_fmv.h"

#include <cstdio>
#include <vector>

#include "common_overrides.h"
#include "purge.h"
#include "ps2host/host.h"
#include "ps2host/iop_vm.h"
#include "ps2host/run.h"

namespace layered_ac3 {
extern const ps2host::FunctionEntry kGuestFunctions[];
extern const std::size_t kGuestFunctionCount;
void F_002D9520(lifted::Context& c);
}  // namespace layered_ac3

namespace layered {

void RegisterAc3Sound();  // ac3_sound.cpp
void RegisterAc3Widescreen();  // ac3_widescreen.cpp
void RegisterAc3HighFps();  // ac3_high_fps.cpp
void RegisterAc3Mouse();  // ac3_mouse.cpp

namespace {

void NoOp(lifted::Context&) {}

void Ac3ExecStoreImage(lifted::Context& c) {
    if (TryFastStoreImage(c)) return;
    layered_ac3::F_002D9520(c);
}

void RegisterAc3Overrides() {
    // Sony SDK 2.4.2 libkernl BIOS patchers (copy kernel-mode patch stubs to
    // 0x80076000 / 0x80075000 and invoke syscall 0x5B). ps2host already
    // implements the EE kernel services natively.
    ps2host::Override(0x002DAFB8u, NoOp, "SDK 2.4.2 _InitAlarm kernel patch (host alarms stand)");
    ps2host::Override(0x002E2A38u, NoOp, "SDK 2.4.2 kernel 0x80075000 patch (host kernel stands)");
    ps2host::Override(0x002D9520u, Ac3ExecStoreImage,
                      "sceGsExecStoreImage (async depth occlusion readback in real time)");

    RegisterAc3Sound();
    RegisterAc3Fmv();
    RegisterAc3Widescreen();
    RegisterAc3HighFps();
    RegisterAc3Mouse();
    RegisterIlinkStub(0x0015A168u, 0x0015A000u, 0x0015A2C8u);
    // The keyboard's purge keys on player 1's Key Assign table (the AC at 0x004F50A0, +0x740).
    // shortcut: player 1's AC only, give split screen's second AC if a keyboard drives it.
    RegisterPurgeKeys(0x004F57E0u);

    // TODO(layered/ac3): Map SLUS_204.35 addresses for:
    //  - controls (twin-stick controller layout)
}

}  // namespace

GameSpec MakeAc3GameSpec() {
    GameSpec spec{};
    spec.id = GameId::kAc3;
    spec.slug = "ac3";
    spec.short_name = "ARMORED CORE 3";
    spec.title = "Armored Core 3";
    spec.subtitle = "SLUS-20435 (NTSC-U)";
    spec.executable = "SLUS_204.35";
    spec.sha256 = "4162d80ce7747b922e83d13e867295274a122b11c791684e512574e8f093914c";
    spec.disc_setting = "disc_ac3";
    spec.functions = layered_ac3::kGuestFunctions;
    spec.function_count = layered_ac3::kGuestFunctionCount;
    spec.register_overrides = &RegisterAc3Overrides;
    return spec;
}

}  // namespace layered
