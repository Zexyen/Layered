#include "ac3sl/ac3sl_port.h"

#include "ps2host/iop_vm.h"
#include "ps2host/run.h"

namespace layered_ac3sl {
extern const ps2host::FunctionEntry kGuestFunctions[];
extern const std::size_t kGuestFunctionCount;
}  // namespace layered_ac3sl

namespace layered {
namespace {

void RegisterAc3SlOverrides() {
    // Bring-up: run Silent Line's original FSSD v2 IOP sound stack in the
    // engine's IOP VM until native drivers (shared synth/mixer + Silent Line
    // RPC adapter for 0x101A FSSD) are implemented.
    ps2host::iop::RunModule("MODMIDI.IRX");
    ps2host::iop::RunModule("MODHSYN.IRX");
    ps2host::iop::RunModule("MODSEIN.IRX");
    ps2host::iop::RunModule("SDRDRV.IRX");
    ps2host::iop::RunModule("FSSD.IRX");
    ps2host::iop::RunModule("FSSDADS.IRX");
    ps2host::iop::RunModule("FSSDEVAG.IRX");
    ps2host::iop::RunModule("FSSDSYTH.IRX");

    // TODO(layered/ac3sl): Map SLUS_206.44 addresses for:
    //  - libmpeg (PsIIlibmpeg 2700) native progressive video HLE + FMV kick
    //  - controls (twin-stick / mouse look / Key Assign prompts)
    //  - widescreen (Hor+ / Vert+ projection & HUD/menu layout)
    //  - high_fps (60Hz sim + interpolated rendering)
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
