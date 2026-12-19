#include "ac3/ac3_port.h"

#include "ps2host/iop_vm.h"
#include "ps2host/run.h"

namespace layered_ac3 {
extern const ps2host::FunctionEntry kGuestFunctions[];
extern const std::size_t kGuestFunctionCount;
}  // namespace layered_ac3

namespace layered {
namespace {

void RegisterAc3Overrides() {
    // Bring-up: run Armored Core 3's original IOP sound stack in the engine's
    // IOP VM until native drivers (shared synth/mixer + AC3 RPC adapter for
    // 0x1010 FSIOPSND / 0x1234 FSIOPAPM / 0x3000 ACIOPSS) are implemented.
    ps2host::iop::RunModule("MODMIDI.IRX");
    ps2host::iop::RunModule("MODHSYN.IRX");
    ps2host::iop::RunModule("MODSEIN.IRX");
    ps2host::iop::RunModule("SDRDRV.IRX");
    ps2host::iop::RunModule("FSIOPSND.IRX");
    ps2host::iop::RunModule("FSIOPAPM.IRX");
    ps2host::iop::RunModule("ACIOPSS.IRX");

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
