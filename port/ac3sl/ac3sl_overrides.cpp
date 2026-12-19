#include "ac3sl/ac3sl_port.h"
#include "ac3sl/ac3sl_fmv.h"

#include <cstdio>
#include <vector>

#include "common_overrides.h"
#include "ps2host/host.h"
#include "ps2host/iop_vm.h"
#include "ps2host/run.h"

namespace layered_ac3sl {
extern const ps2host::FunctionEntry kGuestFunctions[];
extern const std::size_t kGuestFunctionCount;
}  // namespace layered_ac3sl

namespace layered {
namespace {

void NoOp(lifted::Context&) {}

// Temporary bring-up stub for FSSD.IRX (RPC 0x101A, Silent Line's modular
// sound dispatcher) while native shared sound + FSSD v2 RPC adapter (or
// IOP-side sceSifBindRpc/sceSifCallRpc callbacks) is implemented.
std::vector<u8> FssdRpcStub(u32 procedure, const std::vector<u8>& /*data*/) {
    static u32 logged = 0;
    if (logged < 24) {
        ++logged;
        std::fprintf(stderr, "[layered/ac3sl] FSSD RPC 0x101A proc 0x%08X (stub)\n", procedure);
    }
    std::vector<u8> out(64, 0);
    // 0x40000800 (FSSDSYTH transfer/ready status poll): EE spins until non-zero.
    if (procedure == 0x40000800u) {
        out[0] = 1;
    }
    return out;
}

void RegisterAc3SlOverrides() {
    // Sony SDK 2.7.0 libkernl BIOS patchers (copy kernel-mode patch stubs to
    // 0x80076000 / 0x80075000 and invoke syscall 0x5B). ps2host already
    // implements the EE kernel services natively.
    ps2host::Override(0x00318E60u, NoOp, "SDK 2.7.0 _InitAlarm kernel patch (host alarms stand)");
    ps2host::Override(0x00319D10u, NoOp, "SDK 2.7.0 kernel 0x80075000 patch (host kernel stands)");
    ps2host::Override(0x00310D30u, TerminateThreadWorkaround,
                      "TerminateThread -> SuspendThread (prevents FMV defaultTh starvation)");

    // Bring-up: run Sony's SDRDRV/MOD* modules in the IOP VM, and stub FSSD
    // (0x101A) until native shared sound + FSSD v2 RPC adapter is implemented.
    ps2host::iop::RunModule("MODMIDI.IRX");
    ps2host::iop::RunModule("MODHSYN.IRX");
    ps2host::iop::RunModule("MODSEIN.IRX");
    ps2host::iop::RunModule("SDRDRV.IRX");
    ps2host::RegisterRpcServer(0x101Au, FssdRpcStub);
    RegisterAc3SlFmv();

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
