/*
 * Armored Core 3's sound, native: FSIOPSND (0x1010), FSIOPAPM (0x1234) and
 * SDRDRV (0x80000701) from the shared core in port/sound (AC3's FSIOPSND is
 * AC2:AA's plus a few SE procedures, see fs.cpp), and ACIOPSS (0x3000), From
 * Software's second ADS/VAG streamer, new in AC3.
 *
 * ACIOPSS's ADS is FSIOPSND's stream again with another face (acsnds_Dispatch,
 * ACIOPSS 0xA0): the EE lends the ring, the header and the preload run on a
 * CD callback thread, and the state it polls is its own (acadsFunc_GetStatus):
 * 0x2000/0x1000 busy bits over 1 opening, 3 ready, 4/5/7 playing (5 and 7
 * while a refill is read), 6 paused, 8 ended. Here it is ads.cpp's channel on
 * the same core, set up at once.
 *
 * Its acvag (0x2000..0x2090) is the mission radio voices, vag.cpp's.
 *
 * The 3D SE manager's tick (0x00137AF8) is observed for the headphone (HRTF)
 * mode: spatial.h's ObserveSeManager.
 *
 * LAYERED_SOUND_VM=1 runs the original IOP modules in the interpreter
 * instead, with ACIOPSS a stub (it needs cdvdman#37 sceCdCallback).
 */

#include <cstdio>
#include <cstdlib>
#include <vector>

#include "sound/mixer.h"
#include "sound/sound.h"
#include "sound/spatial.h"

#include "ps2host/host.h"
#include "ps2host/iop_sound.h"
#include "ps2host/iop_vm.h"
#include "ps2rt/generated.h"

namespace layered_ac3 {
void F_00137AF8(lifted::Context& c);
}

namespace layered {
namespace {

using sound::Arg;
using sound::Reply;

// ACIOPSS's own channels. Each is a core's sound-data input, which FSIOPSND's
// ADS uses too: the original keeps a table of its own (0x5C20), so its Setup
// takes the core over from a stream FSIOPSND left there instead of failing.
// shortcut: FSIOPSND's init (0x10, ads::Reset) still drops an ACIOPSS stream; give ads.cpp per-owner state if in-game music cuts out after one.
bool owned[2] = {};

constexpr u32 kVagRecord = 0x00623570;  // the EE's record of its acvag clip (EE 0x139860 fills it)

u32 AdsStatus(u32 ch) {
    switch (sound::ads::State(ch)) {
    case 0: return 0;
    case 2: return 3;  // ready
    case 3: return 4;  // playing
    case 4: return 8;  // played to the end
    case 5: return 6;  // paused
    default: return 0x2001;  // still setting up
    }
}

std::vector<u8> AciopssRpc(u32 procedure, const std::vector<u8>& data) {
    namespace ads = sound::ads;
    ps2host::iop::SoundCatchUp();
    const u32 w1 = Arg(data, 1), w2 = Arg(data, 2), w3 = Arg(data, 3), w4 = Arg(data, 4), ch = w1 & 1;
    static const bool log = std::getenv("LAYERED_SOUND_LOG") != nullptr;
    if (log)
        std::fprintf(stderr, "[sound] ACIOPSS 0x%X %08X %08X %08X %08X\n", unsigned(procedure), unsigned(w1),
                     unsigned(w2), unsigned(w3), unsigned(w4));
    switch (procedure & 0xFFFF0) {
    case 0x0:  // acadsFunc_Init (0x1FE4) + acvagFunc_Init: both channels idle at full volume
        for (u32 c = 0; c < 2; ++c) {
            if (owned[c] && ads::State(c)) ads::Close(c);
            owned[c] = false;
            if (!ads::State(c)) ads::Volume(c, 0x7FFF, 0x7FFF);  // (not a stream FSIOPSND is playing)
        }
        sound::vag::Init(kVagRecord);
        return Reply(0);
    case 0x30: return Reply(0);  // binds the EE's server 0x3010 for acvag's reads: vag.cpp reads EE RAM itself
    // shortcut: QueryMaxFreeMemSize's answer is a constant, not the IOP heap's; ask the VM if a caller relies on it.
    case 0x20: return Reply(0x100000);
    case 0x1000: {  // acadsFunc_Setup(ch, lsn, ring, size)
        if (!w3 || w3 + w4 > 0x1FFFFF) return Reply(0xFFFFFFFF);
        if (!owned[ch] && ads::State(ch)) ads::Close(ch);
        if (ads::SetWithLsn(ch, w2, w4, w3)) return Reply(0xFFFFFFFF);
        owned[ch] = true;
        while (!ads::Sync()) {}  // the header and the preload: the disc reads are instant
        return Reply(0);
    }
    case 0x1010: return Reply(u32(ads::Start(ch, w2 ? 1 : 0)));
    case 0x1020: return Reply(AdsStatus(ch));
    case 0x1030: return Reply(u32(ads::Pause(ch)));
    case 0x1040:
        if (!owned[ch] || !ads::State(ch)) return Reply(0xFFFFFFFF);
        owned[ch] = false;
        return Reply(u32(ads::Close(ch)));
    case 0x1050: return Reply(u32(ads::Volume(ch, u16(w2), u16(w3))));
    case 0x1060: return Reply(1);  // acadsFunc_OpenSync: 1, nothing left to open
    case 0x1070:  // acadsFunc_Reverb(core, on): the core's sound-data input into its reverb, or not
        sound::mixer::SetCoreMix(ch, (ch ? 0xFCC : 0xFC0) | (w2 ? 0x30 : 0));
        return Reply(0);
    }
    namespace vag = sound::vag;
    const auto ok = [](bool done) { return Reply(done ? 1 : 0xFFFFFFFF); };
    switch (procedure & 0xFFFF0) {  // acvag; SetCoreVoice, SetSpu2Addr, TransFinish and Volume store no result
    case 0x2000: return ok(vag::Setup(w2, w3));  // (IOP buffer, size, rate, half)
    case 0x2010: return ok(vag::Start());
    case 0x2060: return ok(vag::Close());
    case 0x2070: return Reply(vag::Status());
    case 0x2080: vag::Volume(u16(w1), u16(w2)); return Reply(0);
    case 0x2090: return ok(vag::Pause());
    }
    return Reply(0);
}

constexpr u32 kGp = 0x005F59F0u;

void SeTick(lifted::Context& c) {
    layered_ac3::F_00137AF8(c);
    sound::spatial::ObserveSeManager({0x004B2B80u, kGp - 0x54B8u, kGp - 0x422Cu});
}

}  // namespace

void RegisterAc3Sound() {
    if (std::getenv("LAYERED_SOUND_VM")) {
        ps2host::iop::RunModule("MODMIDI.IRX");
        ps2host::iop::RunModule("MODHSYN.IRX");
        ps2host::iop::RunModule("MODSEIN.IRX");
        ps2host::iop::RunModule("SDRDRV.IRX");
        ps2host::iop::RunModule("FSIOPSND.IRX");
        ps2host::iop::RunModule("FSIOPAPM.IRX");
        ps2host::RegisterRpcServer(0x3000u, [](u32, const std::vector<u8>&) { return std::vector<u8>(64, 0); });
        return;
    }
    sound::RegisterNativeSound();
    ps2host::RegisterRpcServer(0x3000u, AciopssRpc);
    sound::spatial::InitFromSettings();
    ps2host::Override(0x00137AF8u, SeTick, "AC3 3D sound: SE positions and listener after the SE tick");
}

}  // namespace layered
