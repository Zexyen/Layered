/*
 * Silent Line's sound, native: FSSD (RPC 0x101A), From Software's v2 driver,
 * on the shared core in port/sound.
 *
 * FSSD is a dispatcher: a procedure's top nibble picks a plugin that
 * registered itself (fsiopsdRegister), 0 is FSSD's own. The plugins are
 * FSIOPSND cut in pieces and recompiled:
 *   4 FSSDSYTH  the synth, sequencer, SE path and libsd pass-throughs:
 *               FSIOPSND's procedures shifted left 4 (0x1080 -> 0x10800),
 *               arguments from the request's word 0 instead of word 1.
 *   5 FSSDADS   FSIOPSND's ADS stream (adsSetupWithLsn and the rest), which
 *               answers 1 for success where FSIOPSND answered 0.
 *   3 FSSDEVAG  the mission radio voices, vag.cpp's (ACIOPSS's acvag in AC3).
 * The 3D SE manager's tick (0x002DDB10, AC3's) is observed for the headphone
 * (HRTF) mode: spatial.h's ObserveSeManager.
 * Every answer is a 16-byte reply, the result in word 0 (0 when the original
 * stores none), or the table a procedure returns.
 *
 * LAYERED_SOUND_VM=1 runs Sony's modules in the IOP interpreter with FSSD
 * stubbed instead (FSSD needs sceSifBindRpc, which the VM lacks): no music.
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "sound/mixer.h"
#include "sound/sound.h"
#include "sound/spatial.h"

#include "ps2host/host.h"
#include "ps2host/iop_sound.h"
#include "ps2host/iop_vm.h"
#include "ps2rt/generated.h"

namespace layered_ac3sl {
void F_002DDB10(lifted::Context& c);
}

namespace layered {
namespace {

using sound::Arg;
using sound::Reply;

bool log_calls = false;
bool synth_up = false;  // synthInit runs once: 1 the first time, 0 after (FSSDSYTH 0x2624)
u32 se_buffer = 0;      // FSIOPSND's SE records, which FSSDSYTH hands out by 0x11D00 instead of init's reply
u16 ads_master = 0x3FFF;  // FSSDADS's core 1 master volume (0x50000), apart from the synth's
constexpr u32 kVagRecord = 0x01EEEE50;  // the EE's record of its FSSDEVAG clip (EE 0x30AAC8 fills it)

// FSSDSYTH's request with the EE-buffer word FSIOPSND's requests start with.
std::vector<u8> Shifted(const std::vector<u8>& data) {
    std::vector<u8> v(4, 0);
    v.insert(v.end(), data.begin(), data.end());
    return v;
}

u32 Result(const std::vector<u8>& reply) { return Arg(reply, 0); }

std::vector<u8> Synth(u32 p, const std::vector<u8>& data) {
    const u32 q = p & 0x00FFFF00;
    const u32 w0 = Arg(data, 0), w1 = Arg(data, 1);
    switch (q) {
    case 0x100: {
        if (synth_up) return Reply(0);
        synth_up = true;
        se_buffer = Result(sound::fs::Rpc(0x10, {}));
        return Reply(1);
    }
    case 0x200:
        synth_up = false;
        sound::fs::Rpc(0x20, {});
        return Reply(1);
    case 0x1300: {  // GetHdVolume (new in SL): a program's volume, 0x7F without a bank
        if (!w0) return Reply(0x7F);
        const u32 prog = w0 + sound::IopU32(w0 + sound::hd::kProg), offset = sound::hd::Offset(prog, w1);
        return Reply(offset == 0xFFFFFFFF ? 0x7F : sound::IopU8(prog + offset + sound::hd::prog::kVolume));
    }
    case 0x11D00: return Reply(se_buffer);  // hsynGetSeStreamBuffer
    case 0xFF00: return Reply(0);           // hsynSetDebugFlag
    case 0x11100: sound::syn::SetSeMode(w0, false); return Reply(0);  // SetCslMidiStream: the port back to MIDI
    case 0x411C00:  // GeEeVolumePack: 16 of {left, right, program, SE id, HD}, scaled by the program's volume
        for (u32 e = 0; e < 16 && e * 12 + 12 <= data.size(); ++e) {
            sound::fs::Surround* s = sound::fs::NextSurround();
            if (!s) break;
            const u8* d = data.data() + e * 12;
            const auto half = [&](u32 i) { return u16(d[i] | d[i + 1] << 8); };
            const u32 hd = Arg(data, e * 3 + 2), prog = hd + sound::IopU32(hd + sound::hd::kProg);
            const u32 offset = hd ? sound::hd::Offset(prog, u32(s16(half(4)))) : 0xFFFFFFFF;
            if (offset == 0xFFFFFFFF) continue;  // the entry keeps what it last held, as the original's
            const s32 pv = sound::IopU8(prog + offset + sound::hd::prog::kVolume);
            const auto scale = [&](u16 v) {  // bit 14 set: phase inverted, scaled toward 0x7FFF
                return u16(v & 0x4000 ? 0x7FFF - (0x7FFF - s16(v)) * pv / 127 : (v & 0x3FFF) * pv / 127);
            };
            *s = {0x10000000u + half(6), scale(half(0)), scale(half(2))};
        }
        return Reply(0);
    case 0x400700: return sound::fs::Rpc(q >> 4, data);  // the struct is the request itself, as FSIOPSND's
    }
    std::vector<u8> reply = sound::fs::Rpc(q >> 4, Shifted(data));
    switch (q) {  // the procedures whose result the original doesn't store: word 0 stays 0
    case 0x300: case 0x400: case 0x500: case 0xB00: case 0xC00: case 0xD00: case 0x1000: case 0x1200:
    case 0x10400: case 0x10500: case 0x11200: case 0x11300: case 0x11600: case 0x11B00:
        return Reply(0);
    case 0x10800: return Reply(0);  // FlushSe answers 0
    }
    return reply;
}

void AdsMasterVolume(u32 core) {
    const u16 v = core ? ads_master : 0x3FFF;
    sound::mixer::SetCoreMainVolume(core, v, v);
}

std::vector<u8> Ads(u32 p, const std::vector<u8>& data) {
    namespace ads = sound::ads;
    namespace mixer = sound::mixer;
    const u32 w0 = Arg(data, 0), w1 = Arg(data, 1), w2 = Arg(data, 2);
    const auto ok = [](int ret) { return Reply(ret == 0 ? 1 : 0); };  // FSSDADS: 1 success, 0 failure
    switch (p & 0x0FFF0000) {
    case 0x10000:  // adsSystemInit (FSSDADS 0x1054)
        mixer::SetEffectEndAddr(0, 0x1DFFFF);
        mixer::SetEffectEndAddr(1, 0x1FFFFF);
        mixer::SetCoreMix(0, 0x0FC0);
        mixer::SetCoreMix(1, 0x0FCC);
        for (u32 core = 0; core < 2; ++core) {
            mixer::SetCoreEffectVolume(core, 0, 0);
            mixer::SetCoreStreamVolume(core, 0, 0);
        }
        ads::Reset();
        ads_master = 0x3FFF;
        return Reply(1);  // adsSystemInit's result (FSSDADS 0x1184)
    case 0x30000:  // adsSystemStart: the playing streams' transfers again, the master volumes
        for (u32 core = 2; core-- > 0;) {
            ads::Restart(core, true);
            AdsMasterVolume(core);
        }
        return Reply(0);
    case 0x40000:  // adsSystemStop
        for (u32 core = 2; core-- > 0;) {
            mixer::SetCoreMainVolume(core, 0xFFFF, 0xFFFF);
            mixer::StopStream(core);
            mixer::SetCoreStreamVolume(core, 0, 0);
        }
        return Reply(0);
    case 0x50000:  // adsSetMasterVolume
        ads_master = u16(w0);
        AdsMasterVolume(0);
        AdsMasterVolume(1);
        return Reply(0);
    case 0x3020000: return ok(ads::SetWithLsn(w0, w1, w2));  // adsSetupWithLsn(ch, lsn, buffer size)
    case 0x3030000: return Reply(u32(ads::Sync()));
    case 0x3040000: return Reply(ads::Close(w0) == 0 ? 1 : 0);
    case 0x3060000: return ok(ads::Start(w0, w1));  // adsPlay(ch, loop)
    case 0x3070000: return ok(ads::Stop(w0));
    case 0x3080000: return ok(ads::Pause(w0));
    case 0x3090000: return ok(ads::Volume(w0, u16(w1), u16(w2)));
    case 0x30A0000:  // adsSetReverb(ch, on): the stream into the core's reverb, or not
        mixer::SetCoreMix(p & 1, w0 == 1 ? 0xFFC : 0xFCC);
        return Reply(0);
    case 0x30B0000: {  // adsCheckEndOfStream: 1 while set up, playing or paused
        const u32 state = ads::State(w0) & 0xF;
        return Reply((state >= 1 && state <= 3) || state == 5 || state == 6);
    }
    }
    // Open / SetBuff / Setup / Preset: the stream by file name, which Silent Line doesn't use.
    std::fprintf(stderr, "[sound] FSSDADS: procedure 0x%X not handled\n", unsigned(p));
    return Reply(0xFFFFFFFF);
}

std::vector<u8> Evag(u32 p, const std::vector<u8>& data) {
    namespace vag = sound::vag;
    const auto ok = [](bool done) { return Reply(done ? 1 : 0); };
    switch (p & 0x0FFF0000) {  // SetCoreVoice, SetSpu2Addr, TransFinish and Volume store no result
    case 0x10000: vag::Init(kVagRecord); return Reply(1);
    case 0x2000000: return ok(vag::Setup(Arg(data, 1), Arg(data, 2)));  // (IOP buffer, size, rate, half)
    case 0x2010000: return ok(vag::Start());
    case 0x2020000: case 0x2030000: case 0x2050000: return Reply(0);
    case 0x2060000: return ok(vag::Close());
    case 0x2070000: return Reply(vag::Status());
    case 0x2080000: vag::Volume(u16(Arg(data, 0)), u16(Arg(data, 1))); return Reply(0);
    case 0x2090000: return ok(vag::Pause());
    }
    return Reply(0xFFFFFFFF);
}

std::vector<u8> FssdRpc(u32 procedure, const std::vector<u8>& data) {
    ps2host::iop::SoundCatchUp();
    if (log_calls)
        std::fprintf(stderr, "[sound] FSSD 0x%08X %08X %08X %08X\n", unsigned(procedure), unsigned(Arg(data, 0)),
                     unsigned(Arg(data, 1)), unsigned(Arg(data, 2)));
    const u32 p = procedure & 0x0FFFFFFF;
    switch (procedure >> 28) {
    case 0:  // FSSD's own (EeToIopRpcDispatch, FSSD 0x144)
        switch (p) {
        case 0x10000: {  // InitSpu, once (FSSD 0x6D0 guard): libsd up, both cores' master volumes full
            static bool spu_up = false;
            if (!spu_up) {
                spu_up = true;
                sound::mixer::Init();
                sound::mixer::SetCoreMainVolume(0, 0x3FFF, 0x3FFF);
                sound::mixer::SetCoreMainVolume(1, 0x3FFF, 0x3FFF);
            }
            return Reply(0);
        }
        case 0x20000: return Reply(0);  // binds the EE's 0x102A server for FSSDEVAG's reads: vag.cpp reads EE RAM itself
        // shortcut: QueryMaxFreeMemSize's answer is a constant, not the IOP heap's; ask the VM if a caller relies on it.
        case 0x30000: return Reply(0x100000);
        case 0x40000: {  // SetMasterVolume(core, left, right)
            sound::mixer::SetCoreMainVolume(Arg(data, 0) & 1, u16(Arg(data, 1)), u16(Arg(data, 2)));
            return Reply(0);
        }
        }
        return Reply(0xFFFFFFFF);
    case 4: return Synth(p, data);
    case 5: return Ads(p, data);
    case 3: return Evag(p, data);
    }
    return Reply(0);  // a plugin slot nothing registered: FSSD skips the call, word 0 stays 0
}

std::vector<u8> FssdStub(u32 procedure, const std::vector<u8>&) {
    std::vector<u8> out(64, 0);
    if (procedure == 0x40000800u) out[0] = 1;  // VoiceTransStatus, which the EE polls until non-zero
    return out;
}

constexpr u32 kGp = 0x005A1FF0u;

void SeTick(lifted::Context& c) {
    layered_ac3sl::F_002DDB10(c);
    sound::spatial::ObserveSeManager({0x00543780u, kGp - 0x3C50u, kGp - 0x5084u});
}

}  // namespace

void RegisterAc3SlSound() {
    if (std::getenv("LAYERED_SOUND_VM")) {
        ps2host::iop::RunModule("MODMIDI.IRX");
        ps2host::iop::RunModule("MODHSYN.IRX");
        ps2host::iop::RunModule("MODSEIN.IRX");
        ps2host::iop::RunModule("SDRDRV.IRX");
        ps2host::RegisterRpcServer(0x101Au, FssdStub);
        return;
    }
    log_calls = std::getenv("LAYERED_SOUND_LOG") != nullptr;
    sound::fs::SetOwnsAds(false);
    sound::StartNativeSound();
    ps2host::RegisterRpcServer(0x80000701u, sound::sdr::Rpc);
    ps2host::RegisterRpcServer(0x101Au, FssdRpc);
    sound::spatial::InitFromSettings();
    ps2host::Override(0x002DDB10u, SeTick, "SL 3D sound: SE positions and listener after the SE tick");
}

}  // namespace layered
