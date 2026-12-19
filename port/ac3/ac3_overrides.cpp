#include "ac3/ac3_port.h"

#include <cstdio>
#include <vector>

#include "common_overrides.h"
#include "ps2host/host.h"
#include "ps2host/iop_vm.h"
#include "ps2host/run.h"

namespace layered_ac3 {
extern const ps2host::FunctionEntry kGuestFunctions[];
extern const std::size_t kGuestFunctionCount;
}  // namespace layered_ac3

namespace layered {

void RegisterAc3Sound();  // ac3_sound.cpp

namespace {

void NoOp(lifted::Context&) {}

void RegisterAc3Overrides() {
    // Sony SDK 2.4.2 libkernl BIOS patchers (copy kernel-mode patch stubs to
    // 0x80076000 / 0x80075000 and invoke syscall 0x5B). ps2host already
    // implements the EE kernel services natively.
    ps2host::Override(0x002DAFB8u, NoOp, "SDK 2.4.2 _InitAlarm kernel patch (host alarms stand)");
    ps2host::Override(0x002E2A38u, NoOp, "SDK 2.4.2 kernel 0x80075000 patch (host kernel stands)");
    ps2host::Override(0x002DA0B0u, TerminateThreadWorkaround,
                      "TerminateThread -> SuspendThread (prevents FMV defaultTh starvation)");

    RegisterAc3Sound();

    // TODO(layered/ac3): Map SLUS_204.35 addresses for:
    //  - libmpeg (PsIIlibmpeg 2420) native progressive video HLE + FMV kick
    //  - controls (twin-stick / mouse look / Key Assign prompts)
    //  - widescreen (Hor+ / Vert+ projection & HUD/menu layout)
    //  - high_fps (60Hz sim + interpolated rendering)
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
