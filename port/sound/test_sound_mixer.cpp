/*
 * Parity, functional, and performance tests for the native host audio mixer
 * (port/sound/mixer.cpp, from Deimos) against the emulated SPU2 reference.
 *
 * Uses 100% synthetic clean-room banks, ADPCM waveforms, SQ sequences, ADS
 * disc streams, and SDR movie PCM rings.
 */

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "mixer.h"
#include "sound.h"
#include "spatial.h"

#include "ps2host/disc.h"
#include "ps2host/host.h"
#include "ps2host/iop_sound.h"
#include "ps2host/iop_vm.h"
#include "ps2host/memory.h"
#include "ps2host/run.h"
#include "ps2host/settings.h"

// Internal engine header (in engine/host/src) for capturing Spu2 reference output.
#include "iop_vm_internal.h"
#include "spu2.h"

namespace {

int g_failures = 0;

void Check(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++g_failures;
    } else {
        std::printf("  ok: %s\n", what);
    }
}

void WriteWav(const std::string& path, const std::vector<s16>& stereo) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return;
    const u32 data_bytes = u32(stereo.size() * 2);
    const u32 riff_size = 36 + data_bytes;
    unsigned char h[44] = {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ',
                           16, 0, 0, 0, 1, 0, 2, 0, 0x80, 0xBB, 0, 0, 0, 0xEE, 2, 0,
                           4, 0, 16, 0, 'd', 'a', 't', 'a', 0, 0, 0, 0};
    std::memcpy(h + 4, &riff_size, 4);
    std::memcpy(h + 40, &data_bytes, 4);
    std::fwrite(h, 1, 44, f);
    if (!stereo.empty()) std::fwrite(stereo.data(), 2, stereo.size(), f);
    std::fclose(f);
}

struct HeldClock {
    HeldClock() {
        const u64 now = ps2host::ClockNs();
        ps2host::SetVirtualClock(true);
        ps2host::AdvanceClock(now - 1'000'000'000ull);
        (void)ps2host::iop::NowUs();          // latch TheVm()'s base timestamp
        ps2host::AdvanceClock(1'000'000ull);  // ensure NowUs() > 0 before tests start
    }
    ~HeldClock() { ps2host::LeaveVirtualClock(); }
};

void WriteIopBytes(u32 addr, const void* src, u32 size) {
    u8* dst = layered::sound::Iop(addr, size);
    if (dst && src && size) std::memcpy(dst, src, size);
}

void WriteIopU8(u32 addr, u8 v) { WriteIopBytes(addr, &v, 1); }
void WriteIopU16(u32 addr, u16 v) { WriteIopBytes(addr, &v, 2); }
void WriteIopU32(u32 addr, u32 v) { WriteIopBytes(addr, &v, 4); }

std::vector<u8> MakeRpcWords(std::initializer_list<u32> words) {
    std::vector<u8> buf(words.size() * 4);
    u32 i = 0;
    for (u32 w : words) {
        std::memcpy(buf.data() + i * 4, &w, 4);
        ++i;
    }
    return buf;
}

u32 ReplyWord(const std::vector<u8>& reply) {
    u32 v = 0;
    if (reply.size() >= 4) std::memcpy(&v, reply.data(), 4);
    return v;
}

struct CaptureSession {
    layered::sound::mixer::Backend backend;
    std::vector<s16> pcm;

    explicit CaptureSession(layered::sound::mixer::Backend b) : backend(b) {
        layered::sound::mixer::ResetForTest();
        // Reset emulated SPU2 cleanly too so both runs start from identical state.
        ps2host::iop::TheSpu2() = ps2host::iop::Spu2();
        layered::sound::mixer::InitBackend(b);
        auto sink = [this](const s16* frames, u32 count) {
            pcm.insert(pcm.end(), frames, frames + std::size_t(count) * 2);
        };
        if (b == layered::sound::mixer::Backend::Native) {
            layered::sound::mixer::NativeInstance()->SetOutput(sink);
            ps2host::iop::TheSpu2().SetOutput(nullptr);
        } else {
            layered::sound::mixer::NativeInstance()->SetOutput(nullptr);
            ps2host::iop::TheSpu2().SetOutput(sink);
        }
        ps2host::iop::SetSoundTicker(0, nullptr);
        ps2host::iop::EnableNativeSound(true);
    }

    ~CaptureSession() {
        ps2host::iop::SetSoundTicker(0, nullptr);
        ps2host::iop::EnableNativeSound(false);
        layered::sound::mixer::NativeInstance()->SetOutput(nullptr);
        ps2host::iop::TheSpu2().SetOutput(nullptr);
        layered::sound::mixer::InitBackend(layered::sound::mixer::Backend::Native);
    }
};

struct DiffStats {
    std::size_t samples = 0;
    s32 max_abs_diff = 0;
    double rms_a = 0.0, rms_b = 0.0, rms_diff = 0.0, corr = 0.0;
};

DiffStats ComparePcm(const std::vector<s16>& a, const std::vector<s16>& b) {
    DiffStats s;
    const std::size_t n = std::min(a.size(), b.size());
    s.samples = n;
    if (!n) return s;
    double sum_a2 = 0, sum_b2 = 0, sum_d2 = 0, sum_ab = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const double va = a[i], vb = b[i];
        const s32 d = std::abs(s32(a[i]) - s32(b[i]));
        if (d > s.max_abs_diff) s.max_abs_diff = d;
        sum_a2 += va * va;
        sum_b2 += vb * vb;
        sum_d2 += double(d) * double(d);
        sum_ab += va * vb;
    }
    s.rms_a = std::sqrt(sum_a2 / double(n));
    s.rms_b = std::sqrt(sum_b2 / double(n));
    s.rms_diff = std::sqrt(sum_d2 / double(n));
    s.corr = (sum_a2 > 0 && sum_b2 > 0) ? sum_ab / std::sqrt(sum_a2 * sum_b2) : 1.0;
    return s;
}

/* Build a synthetic multi-block ADPCM waveform. */
std::vector<u8> MakeAdpcmWave(u32 blocks, bool loops, u32 loop_start_block, u8 filter_seed) {
    std::vector<u8> out(blocks * 16, 0);
    for (u32 b = 0; b < blocks; ++b) {
        u8* blk = out.data() + b * 16;
        const u8 filter = u8((b + filter_seed) % 5);
        const u8 shift = u8(2 + (b % 4));
        blk[0] = u8((filter << 4) | shift);
        u8 flags = 0;
        if (loops && b == loop_start_block) flags |= 0x04;
        if (loops) flags |= 0x02;
        if (b + 1 == blocks) flags |= 0x01;
        blk[1] = flags;
        for (u32 i = 2; i < 16; ++i) {
            const u8 lo = u8(((b * 7 + i * 3 + filter_seed) & 7) + 1);
            const u8 hi = u8((15 - ((b * 5 + i * 2) & 7)) & 15);
            blk[i] = u8(lo | (hi << 4));
        }
    }
    return out;
}

/* ------------------------------------------------------------------------- */
/* 1. ads::SelfCheck under both Native and Spu2 backends                     */
/* ------------------------------------------------------------------------- */
void TestAdsSelfCheckBothBackends() {
    std::printf("[test] ads::SelfCheck (Native & Spu2)\n");
    {
        CaptureSession s(layered::sound::mixer::Backend::Native);
        Check(layered::sound::ads::SelfCheck(), "ads::SelfCheck passes on Native mixer");
    }
    {
        CaptureSession s(layered::sound::mixer::Backend::Spu2);
        Check(layered::sound::ads::SelfCheck(), "ads::SelfCheck passes on Spu2 fallback");
    }
    ps2host::GuestDisc().Use({});
}

/* ------------------------------------------------------------------------- */
/* 2. Direct voice playback parity: one-shots, loops, Gaussian, ADSR, ENDX   */
/* ------------------------------------------------------------------------- */
void TestVoiceAdpcmParity() {
    std::printf("[test] VAG/ADPCM voice playback, pitch, ADSR, ENVX/ENDX parity\n");
    HeldClock held;
    const u32 iop_buf = ps2host::iop::Allocate(0x2000);

    const std::vector<u8> oneshot = MakeAdpcmWave(6, false, 0, 1);
    const std::vector<u8> looping = MakeAdpcmWave(5, true, 1, 2);
    // Single-block loop with filter 0 (exact DC/square step).
    std::vector<u8> single_loop(16, 0x11);
    single_loop[0] = 0x00;
    single_loop[1] = 0x07;

    struct RunOut {
        std::vector<s16> pcm;
        std::vector<u16> envx;
        std::vector<u32> endx;
    };

    auto run = [&](layered::sound::mixer::Backend b) -> RunOut {
        RunOut r;
        CaptureSession s(b);
        using namespace layered::sound::mixer;
        Init();
        ResetVoiceRouting();
        SetCoreMainVolume(0, 0x3FFF, 0x3FFF);
        SetCoreMainVolume(1, 0x3FFF, 0x3FFF);
        SetCoreMix(0, 0xFF0);
        SetCoreMix(1, 0xFFC);

        // Upload all 3 VAG samples to bank addresses 0x6000, 0x6200, 0x6400.
        WriteIopBytes(iop_buf, oneshot.data(), u32(oneshot.size()));
        UploadSampleData(0, 0, iop_buf, 0x6000, u32(oneshot.size()));
        WriteIopBytes(iop_buf, looping.data(), u32(looping.size()));
        UploadSampleData(0, 0, iop_buf, 0x6200, u32(looping.size()));
        WriteIopBytes(iop_buf, single_loop.data(), u32(single_loop.size()));
        UploadSampleData(0, 0, iop_buf, 0x6400, u32(single_loop.size()));

        ps2host::iop::SoundCatchUp();

        // Voice 0 (core 0): one-shot with attack + decay + sustain, fractional pitch.
        SetVoiceVolume(0, 0, 0x3000, 0x1800);
        SetVoicePitch(0, 0, 0x1357);
        SetVoiceSample(0, 0, 0x6000);
        SetVoiceAdsr(0, 0, 0x1A48, 0x1FC6);
        SetVoiceRouting(0, 0, true, true, false, false);
        KeyOn(0, 0);

        // Voice 1 (core 1): looping sample with intro + loop, pitch bend halfway through.
        SetVoiceVolume(1, 1, 0x1200, 0x2E00);
        SetVoicePitch(1, 1, 0x0C93);
        SetVoiceSample(1, 1, 0x6200);
        SetVoiceAdsr(1, 1, 0x0C3A, 0x1FC8);
        SetVoiceRouting(1, 1, true, true, false, false);
        KeyOn(1, 1);

        // Voice 2 (core 1): single-block loop at fast pitch (2.5x).
        SetVoiceVolume(1, 2, 0x2000, 0x2000);
        SetVoicePitch(1, 2, 0x2800);
        SetVoiceSample(1, 2, 0x6400);
        SetVoiceAdsr(1, 2, 0x000F, 0x1FC4);
        SetVoiceRouting(1, 2, true, true, false, false);
        KeyOn(1, 2);

        for (int step = 0; step < 30; ++step) {
            ps2host::AdvanceClock(4'194'659ull);
            ps2host::iop::SoundCatchUp();
            r.envx.push_back(GetVoiceEnv(0, 0));
            r.envx.push_back(GetVoiceEnv(1, 1));
            r.envx.push_back(GetVoiceEnv(1, 2));
            r.endx.push_back(GetCoreEndMask(0));
            r.endx.push_back(GetCoreEndMask(1));
            if (step == 10) SetVoicePitch(1, 1, 0x1540);
            if (step == 15) KeyOff(1, (1u << 1) | (1u << 2));
            if (step == 20) SetVoiceAdsr2(1, 2, 0xC021);  // fast release
        }
        r.pcm = std::move(s.pcm);
        return r;
    };

    const RunOut spu = run(layered::sound::mixer::Backend::Spu2);
    const RunOut nat = run(layered::sound::mixer::Backend::Native);
    ps2host::iop::Free(iop_buf);

    Check(spu.pcm.size() == nat.pcm.size() && !nat.pcm.empty(), "voice parity: identical sample count");
    Check(spu.envx == nat.envx, "voice parity: ENVX snapshots bit-exact across all ticks");
    Check(spu.endx == nat.endx, "voice parity: ENDX bitmasks bit-exact across all ticks");
    const DiffStats ds = ComparePcm(spu.pcm, nat.pcm);
    std::printf("    samples=%zu rms_spu=%.1f rms_nat=%.1f max_diff=%d corr=%.6f\n",
                ds.samples, ds.rms_a, ds.rms_b, ds.max_abs_diff, ds.corr);
    Check(ds.rms_b > 100.0, "voice parity: non-silent audio produced");
    Check(ds.max_abs_diff == 0, "voice parity: 100% bit-exact stereo PCM vs Spu2");
}

/* ------------------------------------------------------------------------- */
/* 3. End-to-end FSIOPSND + MODMIDI + MODHSYN + SE + voice stealing parity   */
/* ------------------------------------------------------------------------- */
void TestEndToEndFsSynSeqParity(const std::string& dump_dir) {
    std::printf("[test] End-to-end FSIOPSND + MODMIDI + MODHSYN parity\n");
    HeldClock held;
    layered::sound::fs::Init();

    // Build a synthetic Sony HD bank + BD VAG bank + SQ MIDI sequence in IOP RAM.
    const u32 hd_addr = ps2host::iop::Allocate(0x800);
    const u32 bd_iop = ps2host::iop::Allocate(0x400);
    const u32 sq_addr = ps2host::iop::Allocate(0x400);
    std::memset(layered::sound::Iop(hd_addr, 0x800), 0, 0x800);
    std::memset(layered::sound::Iop(sq_addr, 0x400), 0, 0x400);

    // BD: 2 VAG samples (0x000: looping synth tone, 0x060: percussive one-shot).
    const std::vector<u8> vag0 = MakeAdpcmWave(6, true, 1, 0);
    const std::vector<u8> vag1 = MakeAdpcmWave(4, false, 0, 3);
    WriteIopBytes(bd_iop, vag0.data(), u32(vag0.size()));
    WriteIopBytes(bd_iop + 0x60, vag1.data(), u32(vag1.size()));

    // HD layout: Vers@0x00, Head@0x10, Prog@0x40, Sset@0xC0, Smpl@0x120, Vagi@0x1C0
    WriteIopBytes(hd_addr + 0x00, "IECSsreV", 8);
    WriteIopBytes(hd_addr + 0x10, "IECSdaeH", 8);
    WriteIopU32(hd_addr + 0x24, 0x40);   // kProg
    WriteIopU32(hd_addr + 0x28, 0xC0);   // kSset
    WriteIopU32(hd_addr + 0x2C, 0x120);  // kSmpl
    WriteIopU32(hd_addr + 0x30, 0x1C0);  // kVagi

    // Prog chunk @ +0x40: 2 programs (prog 0 at +0x18, prog 1 at +0x50)
    const u32 prog_chunk = hd_addr + 0x40;
    WriteIopBytes(prog_chunk, "IECSgorP", 8);
    WriteIopU32(prog_chunk + 0x0C, 1);      // max index = 1
    WriteIopU32(prog_chunk + 0x10, 0x18);   // offset[0]
    WriteIopU32(prog_chunk + 0x14, 0x50);   // offset[1]
    for (u32 p = 0; p < 2; ++p) {
        const u32 pr = prog_chunk + (p == 0 ? 0x18 : 0x50);
        WriteIopU32(pr + 0x00, 0x24);       // splits offset from prog
        WriteIopU8(pr + 0x04, 1);           // splitCount = 1
        WriteIopU8(pr + 0x06, 0x7F);        // volume
        WriteIopU8(pr + 0x07, 0x40);        // pan center
        const u32 sp = pr + 0x24;
        WriteIopU16(sp + 0x00, u16(p));     // sset index
        WriteIopU8(sp + 0x02, 0);           // keyLow
        WriteIopU8(sp + 0x04, 127);         // keyHigh
        WriteIopU16(sp + 0x06, 256);        // bendDown (2 semitones)
        WriteIopU16(sp + 0x08, 256);        // bendUp
        WriteIopU8(sp + 0x10, 0x7F);        // split volume
        WriteIopU8(sp + 0x11, 0x40);        // split pan
    }

    // Sset chunk @ +0xC0: 2 sample sets
    const u32 sset_chunk = hd_addr + 0xC0;
    WriteIopBytes(sset_chunk, "IECStesS", 8);
    WriteIopU32(sset_chunk + 0x0C, 1);
    WriteIopU32(sset_chunk + 0x10, 0x18);
    WriteIopU32(sset_chunk + 0x14, 0x24);
    for (u32 i = 0; i < 2; ++i) {
        const u32 ss = sset_chunk + (i == 0 ? 0x18 : 0x24);
        WriteIopU8(ss + 0x01, 0);           // velLow
        WriteIopU8(ss + 0x02, 127);         // velHigh
        WriteIopU8(ss + 0x03, 1);           // sampleCount
        WriteIopU16(ss + 0x04, u16(i));     // sample index
    }

    // Smpl chunk @ +0x120: 2 samples
    const u32 smpl_chunk = hd_addr + 0x120;
    WriteIopBytes(smpl_chunk, "IECSlpmS", 8);
    WriteIopU32(smpl_chunk + 0x0C, 1);
    WriteIopU32(smpl_chunk + 0x10, 0x18);
    WriteIopU32(smpl_chunk + 0x14, 0x48);
    for (u32 i = 0; i < 2; ++i) {
        const u32 sm = smpl_chunk + (i == 0 ? 0x18 : 0x48);
        WriteIopU16(sm + 0x00, u16(i));         // vagi index
        WriteIopU8(sm + 0x02, 0);               // velLow
        WriteIopU8(sm + 0x04, 127);             // velHigh
        WriteIopU8(sm + 0x0B, 60);              // baseNote = C4
        WriteIopU8(sm + 0x0D, i == 0 ? 0x30 : 0x50);  // pan
        WriteIopU8(sm + 0x0F, u8(10 + i));      // priority
        WriteIopU8(sm + 0x10, 0x7F);            // volume
        WriteIopU16(sm + 0x12, i == 0 ? 0x104A : 0x002F);  // adsr1
        WriteIopU16(sm + 0x14, i == 0 ? 0x1FC6 : 0x1FC4);  // adsr2
        WriteIopU8(sm + 0x29, 0x03);            // spuAttr: dry L + dry R (no reverb in exact dry check)
    }

    // Vagi chunk @ +0x1C0: 2 entries
    const u32 vagi_chunk = hd_addr + 0x1C0;
    WriteIopBytes(vagi_chunk, "IECSigaV", 8);
    WriteIopU32(vagi_chunk + 0x0C, 1);
    WriteIopU32(vagi_chunk + 0x10, 0x18);
    WriteIopU32(vagi_chunk + 0x14, 0x20);
    WriteIopU32(vagi_chunk + 0x18 + 0, 0x000);
    WriteIopU16(vagi_chunk + 0x18 + 4, 22050);
    WriteIopU32(vagi_chunk + 0x20 + 0, 0x060);
    WriteIopU16(vagi_chunk + 0x20 + 4, 44100);

    // SQ layout: Vers@0x00, Sequ@0x10, Midi@0x30, Block0@0x50, Events@0x58
    WriteIopBytes(sq_addr + 0x00, "IECSsreV", 8);
    WriteIopU32(sq_addr + 0x08, 0x10);
    WriteIopBytes(sq_addr + 0x10, "IECSuqeS", 8);
    WriteIopU32(sq_addr + 0x10 + 0x14, 0x30);
    WriteIopBytes(sq_addr + 0x30, "IECSidiM", 8);
    WriteIopU32(sq_addr + 0x30 + 0x0C, 0);
    WriteIopU32(sq_addr + 0x30 + 0x10, 0x20);   // block 0 at sq+0x50
    WriteIopU32(sq_addr + 0x50 + 0, 0x08);      // dataStart at block+8
    WriteIopU16(sq_addr + 0x50 + 4, 48);        // division = 48 ticks/QN
    // Simple MIDI track: Prog 0, CC7 110, chord C4-E4-G4, bend, note-off, Prog 1 hit, End.
    const u8 track[] = {
        0x00, 0xC0, 0x00,               // tick 0: program 0 on ch 0
        0x00, 0xB0, 0x07, 110,          // tick 0: volume 110
        0x00, 0x90, 60, 100,            // tick 0: C4 on
        0x0C, 0x90, 64, 95,             // tick 12: E4 on
        0x0C, 0x90, 67, 90,             // tick 24: G4 on
        0x0C, 0xE0, 0x00, 0x50,         // tick 36: pitch bend up
        0x18, 0x80, 60,                 // tick 60: C4 off (2-byte Sony note-off!)
        0x00, 0x80, 64,
        0x00, 0x80, 67,
        0x0C, 0xC1, 0x01,               // tick 72: prog 1 on ch 1
        0x00, 0x91, 60, 120,            // tick 72: percussion hit
        0x18, 0x81, 60,                 // tick 96: off
        0x0C, 0xFF, 0x2F, 0x00,         // tick 108: end of track
    };
    WriteIopBytes(sq_addr + 0x58, track, u32(sizeof track));

    auto run_fs = [&](layered::sound::mixer::Backend b) -> std::vector<s16> {
        CaptureSession s(b);
        using namespace layered::sound::fs;
        const u32 se_buf = ReplyWord(Rpc(0x10, MakeRpcWords({0})));
        Check(se_buf != 0 && se_buf != 0xFFFFFFFFu, "fs::Init returns SE buffer");
        // Upload BD to SPU/bank address 0x8000 via RPC 0x1000.
        Check(ReplyWord(Rpc(0x1000, MakeRpcWords({0, 0, bd_iop, 0x8000, 0x200}))) == 0, "fs: upload BD");
        // Load bank on port 0 (BGM) and port 4 (SE).
        Check(ReplyWord(Rpc(0x2070, MakeRpcWords({0, 0, 0x8000, hd_addr, 0, 1}))) == 0, "fs: load BGM bank");
        Check(ReplyWord(Rpc(0x1010, MakeRpcWords({0, 4, 0x8000, hd_addr, 0}))) == 0, "fs: load SE bank");
        // Load SQ and play twice (loop count 2).
        Check(ReplyWord(Rpc(0x2000, MakeRpcWords({0, 0, sq_addr}))) == 0, "fs: load SQ");
        Check(ReplyWord(Rpc(0x2030, MakeRpcWords({0, 0, 2}))) == 0, "fs: play BGM");
        // Sound On.
        Rpc(0x40, MakeRpcWords({0}));

        // Run for ~1.0 s of virtual time, injecting Sony FD SE messages halfway.
        for (int frame = 0; frame < 60; ++frame) {
            if (frame == 15) {
                // Inject a Sony SE record into se_buf: Prog 1 on port 4 ch 0, then FD note-on.
                const u8 rec[] = {
                    0xFF, 4, 2, 0xC0, 0x01,
                    0xFF, 4, 7, 0xFD, 0x10, 0x00, 62, 0x01, 115, 0x00,
                };
                WriteIopU32(se_buf, u32(sizeof rec));
                WriteIopBytes(se_buf + 4, rec, u32(sizeof rec));
                Rpc(0x1080, MakeRpcWords({0}));
            }
            if (frame == 30) {
                // Master volume change.
                Rpc(0x30, MakeRpcWords({0, 0x2800}));
            }
            ps2host::AdvanceClock(16'683'333ull);
            ps2host::iop::Run();
        }
        Rpc(0x20, MakeRpcWords({0}));  // quit ticker
        return s.pcm;
    };

    const std::vector<s16> spu_pcm = run_fs(layered::sound::mixer::Backend::Spu2);
    const std::vector<s16> nat_pcm = run_fs(layered::sound::mixer::Backend::Native);
    ps2host::iop::Free(hd_addr);
    ps2host::iop::Free(bd_iop);
    ps2host::iop::Free(sq_addr);

    if (!dump_dir.empty()) {
        WriteWav(dump_dir + "/fs_spu2.wav", spu_pcm);
        WriteWav(dump_dir + "/fs_native.wav", nat_pcm);
    }

    const DiffStats ds = ComparePcm(spu_pcm, nat_pcm);
    std::printf("    samples=%zu rms_spu=%.1f rms_nat=%.1f max_diff=%d corr=%.6f\n",
                ds.samples, ds.rms_a, ds.rms_b, ds.max_abs_diff, ds.corr);
    Check(spu_pcm.size() == nat_pcm.size() && ds.rms_b > 100.0, "fs/syn/seq: identical length and audible output");
    Check(ds.max_abs_diff == 0, "fs/syn/seq: 100% bit-exact stereo PCM vs Spu2");
}

/* ------------------------------------------------------------------------- */
/* 4. ADS disc PCM streaming parity (core 1, half-buffer refills, volume)    */
/* ------------------------------------------------------------------------- */
void TestAdsStreamParity(const std::string& dump_dir) {
    std::printf("[test] ADS PCM streaming parity (core 1)\n");
    HeldClock held;

    // Synthetic ADS disc image: 1 header sector + 0x18000 bytes (3 halves of a 0x10000 ring)
    // filled with a clean stereo sine wave in planar 0x200 L / 0x200 R blocks.
    constexpr u32 kDataBytes = 0x18000;  // 24,576 stereo frames (~512 ms)
    constexpr u32 kSectors = 1 + kDataBytes / ps2host::kSectorSize;
    std::vector<u8> disc(kSectors * ps2host::kSectorSize, 0);
    std::memcpy(disc.data(), "SShd", 4);
    std::memcpy(disc.data() + 0x24, &kDataBytes, 4);

    const u32 blocks = kDataBytes / 0x400;
    for (u32 b = 0; b < blocks; ++b) {
        u8* dst = disc.data() + ps2host::kSectorSize + b * 0x400;
        for (u32 i = 0; i < 256; ++i) {
            const double t = double(b * 256 + i) / 48000.0;
            const s16 l = s16(std::lrint(12000.0 * std::sin(2.0 * 3.14159265358979 * 440.0 * t)));
            const s16 r = s16(std::lrint(12000.0 * std::sin(2.0 * 3.14159265358979 * 660.0 * t)));
            std::memcpy(dst + i * 2, &l, 2);
            std::memcpy(dst + 0x200 + i * 2, &r, 2);
        }
    }
    ps2host::GuestDisc().Use(disc);

    auto run_ads = [&](layered::sound::mixer::Backend b) -> std::vector<s16> {
        CaptureSession s(b);
        using namespace layered::sound::fs;
        Rpc(0x10, MakeRpcWords({0}));  // FsInit
        Rpc(0x40, MakeRpcWords({0}));  // SoundOn
        Check(ReplyWord(Rpc(0x30C0, MakeRpcWords({0, 1, 0, 0x10000}))) == 0, "ads: SetWithLsn");
        while (ReplyWord(Rpc(0x30B0, MakeRpcWords({0}))) == 0) {}
        Check(ReplyWord(Rpc(0x3020, MakeRpcWords({0, 1, 0}))) == 0, "ads: Start");

        for (int f = 0; f < 45; ++f) {
            if (f == 10) Rpc(0x3070, MakeRpcWords({0, 1, 0x5000, 0x3000}));  // volume change at next half
            ps2host::AdvanceClock(16'683'333ull);
            ps2host::iop::Run();
        }
        Rpc(0x3030, MakeRpcWords({0, 1}));  // Close
        Rpc(0x20, MakeRpcWords({0}));
        return s.pcm;
    };

    const std::vector<s16> spu_pcm = run_ads(layered::sound::mixer::Backend::Spu2);
    const std::vector<s16> nat_pcm = run_ads(layered::sound::mixer::Backend::Native);
    ps2host::GuestDisc().Use({});

    if (!dump_dir.empty()) {
        WriteWav(dump_dir + "/ads_spu2.wav", spu_pcm);
        WriteWav(dump_dir + "/ads_native.wav", nat_pcm);
    }

    const DiffStats ds = ComparePcm(spu_pcm, nat_pcm);
    std::printf("    samples=%zu rms_spu=%.1f rms_nat=%.1f max_diff=%d corr=%.6f\n",
                ds.samples, ds.rms_a, ds.rms_b, ds.max_abs_diff, ds.corr);
    Check(spu_pcm.size() == nat_pcm.size() && ds.rms_b > 1000.0, "ads stream: identical length and audible output");
    Check(ds.max_abs_diff == 0, "ads stream: 100% bit-exact stereo PCM vs Spu2");
}

/* ------------------------------------------------------------------------- */
/* 5. SDRDRV movie PCM streaming parity (core 0 -> core 1 + status polling)  */
/* ------------------------------------------------------------------------- */
void TestSdrMovieStreamParity() {
    std::printf("[test] SDRDRV movie PCM streaming & BlockTransStatus parity (core 0)\n");
    HeldClock held;
    constexpr u32 kRingSize = 0x4000;  // two 0x2000 halves (2048 stereo frames = 42.67 ms each)
    const u32 ring_iop = ps2host::iop::Allocate(kRingSize);

    auto fill_half = [&](u32 half, int chunk_id) {
        const u32 base = ring_iop + half * (kRingSize / 2);
        const u32 blocks = (kRingSize / 2) / 0x400;
        for (u32 b = 0; b < blocks; ++b) {
            u8* dst = layered::sound::Iop(base + b * 0x400, 0x400);
            for (u32 i = 0; i < 256; ++i) {
                const double t = double((chunk_id * 2048) + b * 256 + i) / 48000.0;
                const s16 l = s16(std::lrint(10000.0 * std::sin(2.0 * 3.14159265358979 * 330.0 * t)));
                const s16 r = s16(std::lrint(10000.0 * std::cos(2.0 * 3.14159265358979 * 550.0 * t)));
                std::memcpy(dst + i * 2, &l, 2);
                std::memcpy(dst + 0x200 + i * 2, &r, 2);
            }
        }
    };

    struct SdrOut {
        std::vector<s16> pcm;
        std::vector<u32> statuses;
    };

    auto run_sdr = [&](layered::sound::mixer::Backend b) -> SdrOut {
        SdrOut out;
        CaptureSession s(b);
        using namespace layered::sound;
        fs::Rpc(0x10, MakeRpcWords({0}));  // FsInit
        fs::Rpc(0x40, MakeRpcWords({0}));  // SoundOn
        // SDR sets core 0 BVOLL/BVOLR via 0x8010.
        sdr::Rpc(0x8010, MakeRpcWords({0, 0x0F80, 0x6000}));
        sdr::Rpc(0x8010, MakeRpcWords({0, 0x1080, 0x6000}));
        fill_half(0, 0);
        fill_half(1, 1);
        int next_chunk = 2;
        u32 last_half = 0;
        sdr::Rpc(0x80E0, MakeRpcWords({0, 0, 0x10, ring_iop, kRingSize}));

        for (int f = 0; f < 20; ++f) {
            ps2host::AdvanceClock(16'683'333ull);
            const u32 st = ReplyWord(sdr::Rpc(0x8100, MakeRpcWords({0, 0})));
            out.statuses.push_back(st);
            const u32 half = (st >> 24) & 1u;
            if (half != last_half) {
                fill_half(last_half, next_chunk++);
                last_half = half;
            }
        }
        sdr::Rpc(0x80E0, MakeRpcWords({0, 0, 2, 0, 0}));  // stop
        fs::Rpc(0x20, MakeRpcWords({0}));
        out.pcm = std::move(s.pcm);
        return out;
    };

    const SdrOut spu = run_sdr(layered::sound::mixer::Backend::Spu2);
    const SdrOut nat = run_sdr(layered::sound::mixer::Backend::Native);
    ps2host::iop::Free(ring_iop);

    Check(spu.statuses == nat.statuses, "sdr movie: BlockTransStatus polls identical");
    const DiffStats ds = ComparePcm(spu.pcm, nat.pcm);
    std::printf("    samples=%zu rms_spu=%.1f rms_nat=%.1f max_diff=%d corr=%.6f\n",
                ds.samples, ds.rms_a, ds.rms_b, ds.max_abs_diff, ds.corr);
    Check(ds.rms_b > 1000.0 && ds.max_abs_diff == 0, "sdr movie: 100% bit-exact core 0 -> core 1 PCM vs Spu2");
}

/* ------------------------------------------------------------------------- */
/* 6. Reverb presets, 24 kHz FIR image rejection, and parity vs Spu2         */
/* ------------------------------------------------------------------------- */
void TestReverbPresetsAndCleanliness(const std::string& dump_dir) {
    std::printf("[test] Reverb presets (Room/Hall/Echo) & 24 kHz FIR image rejection\n");
    HeldClock held;
    const u32 ring_iop = ps2host::iop::Allocate(0x1000);  // 1024 stereo frames of 1.5 kHz sine
    for (u32 b = 0; b < 4; ++b) {
        u8* dst = layered::sound::Iop(ring_iop + b * 0x400, 0x400);
        for (u32 i = 0; i < 256; ++i) {
            const double t = double(b * 256 + i) / 48000.0;
            const s16 s = s16(std::lrint(8000.0 * std::sin(2.0 * 3.14159265358979 * 1500.0 * t)));
            std::memcpy(dst + i * 2, &s, 2);
            std::memcpy(dst + 0x200 + i * 2, &s, 2);
        }
    }

    auto run_reverb = [&](layered::sound::mixer::Backend b, u32 mode, u32 delay, u32 fb) -> std::vector<s16> {
        CaptureSession s(b);
        using namespace layered::sound::mixer;
        Init();
        SetCoreMainVolume(1, 0x3FFF, 0x3FFF);
        SetCoreMix(1, 0x0030);  // core 1 stream wet-only
        SetCoreStreamVolume(1, 0x7FFF, 0x7FFF);
        SetEffectEndAddr(1, 0x1FFFFF);
        Check(SetEffect(1, mode | 0x100u, 0x3FFF, 0x3FFF, delay, fb) == 0, "reverb: SetEffect succeeds");
        SetCoreEffectEnabled(1, true);
        SetCoreEffectVolume(1, 0x3FFF, 0x3FFF);
        StartStream(1, 0x10, ring_iop, 0x1000);
        ps2host::iop::SoundCatchUp();
        ps2host::AdvanceClock(300'000'000ull);  // 300 ms
        ps2host::iop::SoundCatchUp();
        StopStream(1);
        return s.pcm;
    };

    const std::vector<s16> spu_room = run_reverb(layered::sound::mixer::Backend::Spu2, 1, 0, 0);
    const std::vector<s16> nat_room = run_reverb(layered::sound::mixer::Backend::Native, 1, 0, 0);
    const std::vector<s16> spu_hall = run_reverb(layered::sound::mixer::Backend::Spu2, 5, 0, 0);
    const std::vector<s16> nat_hall = run_reverb(layered::sound::mixer::Backend::Native, 5, 0, 0);
    const std::vector<s16> spu_echo = run_reverb(layered::sound::mixer::Backend::Spu2, 7, 40, 80);
    const std::vector<s16> nat_echo = run_reverb(layered::sound::mixer::Backend::Native, 7, 40, 80);
    ps2host::iop::Free(ring_iop);

    if (!dump_dir.empty()) {
        WriteWav(dump_dir + "/reverb_room_spu2.wav", spu_room);
        WriteWav(dump_dir + "/reverb_room_native.wav", nat_room);
    }

    auto dft_bin = [](const std::vector<s16>& pcm, double hz) {
        double re = 0, im = 0;
        const std::size_t frames = pcm.size() / 2;
        const std::size_t win = std::min<std::size_t>(9600, frames);
        const std::size_t from = frames - win;
        for (std::size_t k = 0; k < win; ++k) {
            const double w = 2.0 * 3.14159265358979 * hz * double(k) / 48000.0;
            re += pcm[2 * (from + k)] * std::cos(w);
            im += pcm[2 * (from + k)] * std::sin(w);
        }
        return std::sqrt(re * re + im * im);
    };

    const double tone = dft_bin(nat_room, 1500.0);
    const double image = dft_bin(nat_room, 22500.0);
    std::printf("    room 1.5kHz=%.0f 22.5kHz_image=%.0f (ratio=%.5f)\n", tone, image, tone > 0 ? image / tone : 0.0);
    Check(tone > 1e5, "reverb (Native Room): passes 1.5 kHz tone");
    Check(image < tone * 0.01, "reverb (Native Room): 24 kHz image below -40 dB");

    const DiffStats d_room = ComparePcm(spu_room, nat_room);
    const DiffStats d_hall = ComparePcm(spu_hall, nat_hall);
    const DiffStats d_echo = ComparePcm(spu_echo, nat_echo);
    std::printf("    Room: rms_spu=%.1f rms_nat=%.1f corr=%.5f\n", d_room.rms_a, d_room.rms_b, d_room.corr);
    std::printf("    Hall: rms_spu=%.1f rms_nat=%.1f corr=%.5f\n", d_hall.rms_a, d_hall.rms_b, d_hall.corr);
    std::printf("    Echo: rms_spu=%.1f rms_nat=%.1f corr=%.5f\n", d_echo.rms_a, d_echo.rms_b, d_echo.corr);
    Check(d_room.rms_b > 500.0 && std::abs(d_room.rms_a - d_room.rms_b) / d_room.rms_a < 0.05,
          "reverb Room: RMS matches Spu2 within 5%");
    Check(d_hall.rms_b > 500.0 && std::abs(d_hall.rms_a - d_hall.rms_b) / d_hall.rms_a < 0.05,
          "reverb Hall: RMS matches Spu2 within 5%");
    Check(d_echo.rms_b > 500.0 && std::abs(d_echo.rms_a - d_echo.rms_b) / d_echo.rms_a < 0.05,
          "reverb Echo: RMS matches Spu2 within 5%");
}

/* ------------------------------------------------------------------------- */
/* 7. Sample bank overwrite invalidates decoded VAG cache cleanly            */
/* ------------------------------------------------------------------------- */
void TestBankOverwriteInvalidatesCache() {
    std::printf("[test] Sample bank overwrite invalidates decoded VAG cache\n");
    HeldClock held;
    CaptureSession s(layered::sound::mixer::Backend::Native);
    using namespace layered::sound::mixer;
    Init();
    SetCoreMainVolume(0, 0x3FFF, 0x3FFF);
    SetCoreMainVolume(1, 0x3FFF, 0x3FFF);

    const u32 iop_buf = ps2host::iop::Allocate(64);
    u8 wave_a[16] = {0x00, 0x07};
    for (int i = 2; i < 16; ++i) wave_a[i] = 0x11;  // positive +4096
    u8 wave_b[16] = {0x00, 0x07};
    for (int i = 2; i < 16; ++i) wave_b[i] = 0xEE;  // negative -8192

    WriteIopBytes(iop_buf, wave_a, 16);
    UploadSampleData(0, 0, iop_buf, 0x7000, 16);
    ps2host::iop::SoundCatchUp();

    SetVoiceVolume(0, 0, 0x3FFF, 0x3FFF);
    SetVoicePitch(0, 0, 0x1000);
    SetVoiceSample(0, 0, 0x7000);
    SetVoiceAdsr(0, 0, 0x000F, 0x1FC0);
    SetVoiceRouting(0, 0, true, true, false, false);
    KeyOn(0, 0);
    ps2host::AdvanceClock(2'000'000ull);
    ps2host::iop::SoundCatchUp();
    const s16 sample_a = s.pcm.empty() ? 0 : s.pcm[s.pcm.size() - 2];

    // Overwrite 0x7000 while voice 0 is still playing, then key on voice 1 at 0x7000.
    WriteIopBytes(iop_buf, wave_b, 16);
    UploadSampleData(0, 0, iop_buf, 0x7000, 16);
    KeyOff(0, 1u << 0);
    SetVoiceVolume(0, 0, 0, 0);
    SetVoiceVolume(0, 1, 0x3FFF, 0x3FFF);
    SetVoicePitch(0, 1, 0x1000);
    SetVoiceSample(0, 1, 0x7000);
    SetVoiceAdsr(0, 1, 0x000F, 0x1FC0);
    SetVoiceRouting(0, 1, true, true, false, false);
    KeyOn(0, 1);
    ps2host::AdvanceClock(2'000'000ull);
    ps2host::iop::SoundCatchUp();
    const s16 sample_b = s.pcm.empty() ? 0 : s.pcm[s.pcm.size() - 2];
    ps2host::iop::Free(iop_buf);

    Check(sample_a > 3000 && sample_b < -5000, "bank overwrite invalidates cached VAG cleanly");
}

/* ------------------------------------------------------------------------- */
/* 8. Voice stealing (>48 notes), EffectChange (0x40070), InputVolume ramp   */
/* ------------------------------------------------------------------------- */
void TestVoiceStealingAndInputVolumeRamp() {
    std::printf("[test] Voice stealing (pending queue) + EffectChange + SetPcmInputVolume ramp parity\n");
    HeldClock held;
    layered::sound::fs::Init();

    const u32 hd_addr = ps2host::iop::Allocate(0x400);
    const u32 bd_iop = ps2host::iop::Allocate(0x200);
    const u32 ring_iop = ps2host::iop::Allocate(0x1000);
    std::memset(layered::sound::Iop(hd_addr, 0x400), 0, 0x400);

    const std::vector<u8> vag = MakeAdpcmWave(4, true, 1, 1);
    WriteIopBytes(bd_iop, vag.data(), u32(vag.size()));
    for (u32 b = 0; b < 4; ++b) {
        u8* dst = layered::sound::Iop(ring_iop + b * 0x400, 0x400);
        for (u32 i = 0; i < 256; ++i) {
            const s16 s = s16(6000);
            std::memcpy(dst + i * 2, &s, 2);
            std::memcpy(dst + 0x200 + i * 2, &s, 2);
        }
    }

    // Minimal 1-program HD bank with wet+dry routing so EffectChange is audible.
    WriteIopBytes(hd_addr + 0x00, "IECSsreV", 8);
    WriteIopBytes(hd_addr + 0x10, "IECSdaeH", 8);
    WriteIopU32(hd_addr + 0x24, 0x40);
    WriteIopU32(hd_addr + 0x28, 0x90);
    WriteIopU32(hd_addr + 0x2C, 0xC0);
    WriteIopU32(hd_addr + 0x30, 0x120);
    WriteIopBytes(hd_addr + 0x40, "IECSgorP", 8);
    WriteIopU32(hd_addr + 0x4C, 0);
    WriteIopU32(hd_addr + 0x50, 0x14);
    const u32 pr = hd_addr + 0x54;
    WriteIopU32(pr + 0x00, 0x24);
    WriteIopU8(pr + 0x04, 1);
    WriteIopU8(pr + 0x06, 0x7F);
    WriteIopU8(pr + 0x07, 0x40);
    WriteIopU16(pr + 0x24 + 0x00, 0);
    WriteIopU8(pr + 0x24 + 0x04, 127);
    WriteIopU8(pr + 0x24 + 0x10, 0x7F);
    WriteIopU8(pr + 0x24 + 0x11, 0x40);
    WriteIopBytes(hd_addr + 0x90, "IECStesS", 8);
    WriteIopU32(hd_addr + 0x9C, 0);
    WriteIopU32(hd_addr + 0xA0, 0x14);
    WriteIopU8(hd_addr + 0xA4 + 0x02, 127);
    WriteIopU8(hd_addr + 0xA4 + 0x03, 1);
    WriteIopU16(hd_addr + 0xA4 + 0x04, 0);
    WriteIopBytes(hd_addr + 0xC0, "IECSlpmS", 8);
    WriteIopU32(hd_addr + 0xCC, 0);
    WriteIopU32(hd_addr + 0xD0, 0x14);
    const u32 sm = hd_addr + 0xD4;
    WriteIopU8(sm + 0x04, 127);
    WriteIopU8(sm + 0x0B, 60);
    WriteIopU8(sm + 0x0D, 0x40);
    WriteIopU8(sm + 0x0F, 10);
    WriteIopU8(sm + 0x10, 0x7F);
    WriteIopU16(sm + 0x12, 0x000F);
    WriteIopU16(sm + 0x14, 0x1FC4);  // fast release so stolen voices cross < 1000 ENVX cleanly
    WriteIopU8(sm + 0x29, 0x0F);    // dry L/R + wet L/R
    WriteIopBytes(hd_addr + 0x120, "IECSigaV", 8);
    WriteIopU32(hd_addr + 0x12C, 0);
    WriteIopU32(hd_addr + 0x130, 0x14);
    WriteIopU32(hd_addr + 0x134, 0);
    WriteIopU16(hd_addr + 0x138, 22050);

    auto run_steal = [&](layered::sound::mixer::Backend b) -> std::vector<s16> {
        CaptureSession s(b);
        using namespace layered::sound::fs;
        ps2host::iop::SetPcmInputVolume(1, 100);
        const u32 se_buf = ReplyWord(Rpc(0x10, MakeRpcWords({0})));
        Rpc(0x1000, MakeRpcWords({0, 0, bd_iop, 0x9000, 0x100}));
        Rpc(0x1010, MakeRpcWords({0, 4, 0x9000, hd_addr, 0}));
        // Enable Room reverb via RPC 0x40070 (EffectChange).
        std::vector<u8> eff(0x18, 0);
        const u32 core = 1, mode = 0x101;
        const s16 depth = 0x2000, vol = 0x2000;
        std::memcpy(eff.data() + 0x00, &core, 4);
        std::memcpy(eff.data() + 0x04, &mode, 4);
        std::memcpy(eff.data() + 0x08, &depth, 2);
        std::memcpy(eff.data() + 0x0A, &depth, 2);
        std::memcpy(eff.data() + 0x14, &vol, 2);
        std::memcpy(eff.data() + 0x16, &vol, 2);
        Rpc(0x40070, eff);
        Rpc(0x40, MakeRpcWords({0}));  // SoundOn

        // Start a core 1 stream and trigger a 5 ms SetPcmInputVolume ramp halfway.
        Rpc(0xE0, MakeRpcWords({0, 1, 0x10, ring_iop, 0x1000}));
        Rpc(0xD0, MakeRpcWords({0, 0x0F81, 0x4000}));
        Rpc(0xD0, MakeRpcWords({0, 0x1081, 0x4000}));

        // Trigger 56 simultaneous notes across 4 flushes (>48 hardware voices -> voice stealing!).
        for (int batch = 0; batch < 4; ++batch) {
            std::vector<u8> recs;
            if (batch == 0) {
                const u8 pc[] = {0xFF, 4, 2, 0xC0, 0x00};
                recs.insert(recs.end(), std::begin(pc), std::end(pc));
            }
            for (int n = 0; n < 14; ++n) {
                const u8 key = u8(40 + batch * 14 + n);
                const u8 on[] = {0xFF, 4, 3, 0x90, key, 100};
                recs.insert(recs.end(), std::begin(on), std::end(on));
            }
            WriteIopU32(se_buf, u32(recs.size()));
            WriteIopBytes(se_buf + 4, recs.data(), u32(recs.size()));
            Rpc(0x1080, MakeRpcWords({0}));
            if (batch == 2) ps2host::iop::SetPcmInputVolume(1, 50);
            for (int f = 0; f < 4; ++f) {
                ps2host::AdvanceClock(16'683'333ull);
                ps2host::iop::Run();
            }
        }
        Rpc(0xE0, MakeRpcWords({0, 1, 2, 0, 0}));
        Rpc(0x20, MakeRpcWords({0}));
        ps2host::iop::SetPcmInputVolume(1, 100);
        return s.pcm;
    };

    const std::vector<s16> spu = run_steal(layered::sound::mixer::Backend::Spu2);
    const std::vector<s16> nat = run_steal(layered::sound::mixer::Backend::Native);
    ps2host::iop::Free(hd_addr);
    ps2host::iop::Free(bd_iop);
    ps2host::iop::Free(ring_iop);

    const DiffStats ds = ComparePcm(spu, nat);
    std::printf("    samples=%zu rms_spu=%.1f rms_nat=%.1f max_diff=%d corr=%.6f\n",
                ds.samples, ds.rms_a, ds.rms_b, ds.max_abs_diff, ds.corr);
    Check(spu.size() == nat.size() && ds.rms_b > 1000.0, "voice stealing + EffectChange + ramp: valid audio");
    Check(ds.max_abs_diff == 0, "voice stealing + EffectChange + ramp: 100% bit-exact vs Spu2");
}

/* ------------------------------------------------------------------------- */
/* 9. Performance microbenchmarks: Native mixer vs Emulated Spu2             */
/* ------------------------------------------------------------------------- */
void BenchmarkNativeVsSpu2() {
    std::printf("[bench] 10 seconds of 48 kHz mixing (Native vs Spu2)\n");
    HeldClock held;
    const u32 iop_buf = ps2host::iop::Allocate(0x2000);
    const std::vector<u8> wave = MakeAdpcmWave(8, true, 1, 2);
    WriteIopBytes(iop_buf, wave.data(), u32(wave.size()));
    const u32 ring_iop = ps2host::iop::Allocate(0x1000);
    std::memset(layered::sound::Iop(ring_iop, 0x1000), 0x12, 0x1000);

    auto bench = [&](layered::sound::mixer::Backend b, u32 voices, bool reverb) -> double {
        CaptureSession s(b);
        u64 total_frames = 0;
        auto noop = [&](const s16*, u32 count) { total_frames += count; };
        if (b == layered::sound::mixer::Backend::Native) layered::sound::mixer::NativeInstance()->SetOutput(noop);
        else ps2host::iop::TheSpu2().SetOutput(noop);

        using namespace layered::sound::mixer;
        Init();
        SetCoreMainVolume(0, 0x3FFF, 0x3FFF);
        SetCoreMainVolume(1, 0x3FFF, 0x3FFF);
        UploadSampleData(0, 0, iop_buf, 0x5000, u32(wave.size()));
        if (reverb) {
            SetEffect(1, 5 | 0x100u, 0x2000, 0x2000, 0, 0);
            SetCoreEffectEnabled(1, true);
            SetCoreEffectVolume(1, 0x2000, 0x2000);
        }
        StartStream(1, 0x10, ring_iop, 0x1000);
        for (u32 i = 0; i < voices; ++i) {
            const u32 core = i & 1u, vn = i >> 1;
            SetVoiceVolume(core, vn, 0x1800, 0x1800);
            SetVoicePitch(core, vn, u16(0x0C00 + i * 0x110));
            SetVoiceSample(core, vn, 0x5000);
            SetVoiceAdsr(core, vn, 0x000F, 0x1FC0);
            SetVoiceRouting(core, vn, true, true, reverb && core == 1, reverb && core == 1);
            KeyOn(core, vn);
        }
        ps2host::iop::SoundCatchUp();

        const auto t0 = std::chrono::steady_clock::now();
        for (int frame = 0; frame < 600; ++frame) {
            ps2host::AdvanceClock(16'666'667ull);
            ps2host::iop::SoundCatchUp();
        }
        const auto t1 = std::chrono::steady_clock::now();
        StopStream(1);
        (void)total_frames;
        return std::chrono::duration<double, std::milli>(t1 - t0).count();
    };

    const double spu_stream = bench(layered::sound::mixer::Backend::Spu2, 0, false);
    const double nat_stream = bench(layered::sound::mixer::Backend::Native, 0, false);
    std::printf("    ADS stream only (0 voices, no reverb):  Spu2 %.2f ms | Native %.2f ms | %.2fx\n",
                spu_stream, nat_stream, spu_stream / std::max(0.01, nat_stream));

    const double spu_heavy = bench(layered::sound::mixer::Backend::Spu2, 12, true);
    const double nat_heavy = bench(layered::sound::mixer::Backend::Native, 12, true);
    std::printf("    12 voices + ADS + Hall reverb:          Spu2 %.2f ms | Native %.2f ms | %.2fx\n",
                spu_heavy, nat_heavy, spu_heavy / std::max(0.01, nat_heavy));

    ps2host::iop::Free(iop_buf);
    ps2host::iop::Free(ring_iop);
    Check(nat_stream < spu_stream && nat_heavy < spu_heavy,
          "native mixer is faster than software-emulated Spu2 across workloads");
}

/* ------------------------------------------------------------------------- */
/* 10. 3D Spatial Audio & Surround Sound (Steam Audio HRTF, 5.1, 7.1)        */
/* ------------------------------------------------------------------------- */
void TestSpatialCoordinates() {
    std::printf("[test] World -> Steam Audio coordinate mapping\n");
    using namespace layered::sound::spatial;

    // Camera at origin, yaw=0 (facing +Z), pitch=0 (level, -Y is up).
    UpdateListenerFromCamera({0.0f, 0.0f, 0.0f}, 0.0f, 0.0f, true);
    const ListenerPose L0 = CurrentListener();
    Check(L0.valid, "listener pose valid");

    float dist = 0.0f;
    const Vec3 d_front = ComputeRelativeDirection(L0, {0.0f, 0.0f, 10.0f}, dist);
    Check(std::fabs(dist - 10.0f) < 1e-4f && std::fabs(d_front.z + 1.0f) < 1e-4f &&
              std::fabs(d_front.x) < 1e-4f && std::fabs(d_front.y) < 1e-4f,
          "world +Z maps to Steam Audio -Z (ahead)");

    const Vec3 d_back = ComputeRelativeDirection(L0, {0.0f, 0.0f, -10.0f}, dist);
    Check(std::fabs(d_back.z - 1.0f) < 1e-4f, "world -Z maps to Steam Audio +Z (behind)");

    const Vec3 d_right = ComputeRelativeDirection(L0, {10.0f, 0.0f, 0.0f}, dist);
    Check(std::fabs(d_right.x - 1.0f) < 1e-4f, "world +X maps to Steam Audio +X (right)");

    const Vec3 d_above = ComputeRelativeDirection(L0, {0.0f, -10.0f, 0.0f}, dist);
    Check(std::fabs(d_above.y - 1.0f) < 1e-4f, "world -Y (up) maps to Steam Audio +Y (above)");

    // Camera turned +90 deg right (yaw = +pi/2, facing +X):
    // world (0, 0, -10) is now directly to the listener's RIGHT!
    constexpr float kHalfPi = 1.57079632679f;
    UpdateListenerFromCamera({0.0f, 0.0f, 0.0f}, kHalfPi, 0.0f, true);
    const Vec3 d_rot_right = ComputeRelativeDirection(CurrentListener(), {0.0f, 0.0f, -10.0f}, dist);
    Check(std::fabs(d_rot_right.x - 1.0f) < 1e-3f && std::fabs(d_rot_right.z) < 1e-3f,
          "yaw=+90 deg places world -Z directly to listener right");
}

void TestSpatialHrtfAndSurround() {
    std::printf("[test] Steam Audio HRTF, 5.1 Surround, and 7.1 Surround mixing\n");
    using namespace layered::sound;

    const bool sa_loaded = spatial::SteamAudioLoaded();
    std::printf("    Steam Audio runtime loaded: %s\n", sa_loaded ? "yes" : "no (fallback panner)");

    HeldClock held;
    const u32 iop_buf = ps2host::iop::Allocate(0x2000);
    // Low-ish frequency looping wave so both directional speakers and 95 Hz LFE get energy.
    const std::vector<u8> wave = MakeAdpcmWave(8, true, 1, 2);
    WriteIopBytes(iop_buf, wave.data(), u32(wave.size()));

    // `game`: the source and listener come from the EE's SE manager in guest RAM (ObserveSeManager), the
    // listener at the origin turned by `yaw`, the source in slot 5 (keyed on as syn's KeyOn does).
    auto render_pos = [&](spatial::AudioMode mode, spatial::Vec3 src_pos, bool is_3d, u16 pitch, u32& out_ch_seen,
                          bool game = false, float yaw = 0.0f) -> std::array<double, spatial::kMaxChannels> {
        std::array<double, spatial::kMaxChannels> energy{};
        out_ch_seen = 0;

        spatial::ResetSceneState();
        spatial::SetAudioMode(mode);
        spatial::UpdateListenerFromCamera({0.0f, 0.0f, 0.0f}, 0.0f, 0.0f, true);
        u32 slot = 0;
        if (game) {
            ps2host::Memory& ee = ps2host::GuestMemory();
            const auto f = [&](u32 at, float v) {
                u32 bits;
                std::memcpy(&bits, &v, 4);
                ee.Write(at, bits, 4);
            };
            constexpr spatial::SeManager kSe{0x00200000u, 0x00210000u, 0x00210004u};
            constexpr u32 kConfig = 0x00211000u, kPos = 0x00212000u;
            slot = 5;
            ps2host::SetSetting("audio_mode", spatial::AudioModeName(mode));  // (the feed syncs the mode from it)
            ee.Write(kSe.config, kConfig, 4);
            ee.Write(kSe.players, 1, 4);
            for (u32 k = 0; k < 3; ++k) f(kConfig + 0xA0 + 4 * k, 0.0f);
            f(kConfig + 0xB0, yaw);
            for (u32 k = 0; k < spatial::kSeSlotCount; ++k) ee.Write(kSe.slots + k * 0x80, 0, 2);
            const u32 at = kSe.slots + slot * 0x80;
            ee.Write(at, 0x0201, 2);  // active, positional
            ee.Write(at + 4, kPos, 4);
            f(at + 8, 300.0f);
            f(kPos, src_pos.x), f(kPos + 4, src_pos.y), f(kPos + 8, src_pos.z);
            spatial::ObserveSeManager(kSe);
            Check(spatial::GetSlot(slot).is_3d == is_3d, "SE manager feed: slot 5 positional");
        }

        mixer::InitBackend(mixer::Backend::Native);
        mixer::ResetForTest();
        auto* nat = mixer::NativeInstance();
        nat->SetOutput(nullptr);
        nat->SetOutputFloat([&](const float* frames, u32 count, u32 ch) {
            out_ch_seen = ch;
            for (u32 i = 0; i < count; ++i) {
                for (u32 c = 0; c < ch && c < spatial::kMaxChannels; ++c) {
                    const double v = double(frames[std::size_t(i) * ch + c]);
                    energy[c] += v * v;
                }
            }
        });

        mixer::Init();
        mixer::SetCoreMainVolume(0, 0x3FFF, 0x3FFF);
        mixer::SetCoreMainVolume(1, 0x3FFF, 0x3FFF);
        mixer::UploadSampleData(0, 0, iop_buf, 0x5000, u32(wave.size()));

        if (is_3d) {
            if (!game) spatial::OnSlotTriggered(0, true, false, 0, src_pos, 100.0f);
            const spatial::SeSlotInfo info = spatial::GetSlot(slot);
            mixer::SetVoiceSpatial(1, 0, info.is_3d, u8(slot), info.generation, info.pos.x, info.pos.y, info.pos.z);
        } else {
            mixer::SetVoiceSpatial(1, 0, false, 0xFF, 0, 0.0f, 0.0f, 0.0f);
        }
        mixer::SetVoiceVolume(1, 0, 0x3000, 0x3000);
        mixer::SetVoicePitch(1, 0, pitch);
        mixer::SetVoiceSample(1, 0, 0x5000);
        mixer::SetVoiceAdsr(1, 0, 0x000F, 0x1FC0);
        mixer::SetVoiceRouting(1, 0, true, true, false, false);
        mixer::KeyOn(1, 0);

        // Advance ~80 ms (enough for multiple 256-sample Steam Audio blocks).
        for (int step = 0; step < 8; ++step) {
            ps2host::AdvanceClock(10'000'000ull);
            nat->Advance(ps2host::iop::NowUs());
        }
        nat->SetOutputFloat(nullptr);
        return energy;
    };

    // 1. Headphones (3D HRTF): 2 channels, right source louder in R ear, left louder in L ear.
    // Use mid-band pitch (0x2000) where head-shadowing ILD is pronounced on KEMAR HRTF.
    u32 ch = 0;
    const auto hrtf_right = render_pos(spatial::AudioMode::Hrtf, {20.0f, 0.0f, 0.0f}, true, 0x2000, ch);
    std::printf("    HRTF right: L=%.4f R=%.4f\n", hrtf_right[0], hrtf_right[1]);
    Check(ch == 2, "HRTF mode emits 2 channels");
    Check(hrtf_right[1] > hrtf_right[0] * 1.5 && hrtf_right[1] > 1e-4,
          "HRTF right-side emitter is louder in right ear");

    const auto hrtf_left = render_pos(spatial::AudioMode::Hrtf, {-20.0f, 0.0f, 0.0f}, true, 0x2000, ch);
    std::printf("    HRTF left:  L=%.4f R=%.4f\n", hrtf_left[0], hrtf_left[1]);
    Check(hrtf_left[0] > hrtf_left[1] * 1.5 && hrtf_left[0] > 1e-4,
          "HRTF left-side emitter is louder in left ear");

    // The game feed (AC3's and Silent Line's SE manager in EE RAM): a source on the listener's left,
    // the same with the listener turned around (now on its right), one behind, and none in split screen.
    const auto game_left = render_pos(spatial::AudioMode::Hrtf, {-20.0f, 0.0f, 0.0f}, true, 0x2000, ch, true);
    std::printf("    game feed left: L=%.4f R=%.4f\n", game_left[0], game_left[1]);
    Check(game_left[0] > game_left[1] * 1.5 && game_left[0] > 1e-4, "SE manager feed: a source at -X is in the left ear");
    const auto game_turned = render_pos(spatial::AudioMode::Hrtf, {-20.0f, 0.0f, 0.0f}, true, 0x2000, ch, true, 3.14159265f);
    std::printf("    game feed turned: L=%.4f R=%.4f\n", game_turned[0], game_turned[1]);
    Check(game_turned[1] > game_turned[0] * 1.5, "SE manager feed: the listener turned around hears it on the right");
    render_pos(spatial::AudioMode::Hrtf, {0.0f, 0.0f, -20.0f}, true, 0x2000, ch, true);
    float behind_dist = 0.0f;
    const spatial::Vec3 behind = spatial::ComputeRelativeDirection(spatial::CurrentListener(), spatial::GetSlot(5).pos, behind_dist);
    Check(behind.z > 0.99f && std::fabs(behind_dist - 20.0f) < 1e-3f, "SE manager feed: a source at -Z is behind");
    spatial::ObserveSeManager({0x00200000u, 0x00210000u, 0x00210004u});
    ps2host::GuestMemory().Write(0x00210004u, 2, 4);
    spatial::ObserveSeManager({0x00200000u, 0x00210000u, 0x00210004u});
    Check(!spatial::GetSlot(5).is_3d && !spatial::CurrentListener().valid, "SE manager feed: split screen has no 3D");

    // The setting: audio_mode, read live.
    Check(spatial::ParseAudioMode("hrtf") == spatial::AudioMode::Hrtf &&
              spatial::ParseAudioMode("stereo") == spatial::AudioMode::Stereo &&
              spatial::ParseAudioMode("") == spatial::AudioMode::Stereo,
          "audio_mode parses");
    ps2host::SetSetting("audio_mode", "hrtf");
    spatial::SyncModeFromSettings();
    Check(spatial::ActiveMode() == spatial::AudioMode::Hrtf, "audio_mode=hrtf switches live");
    ps2host::SetSetting("audio_mode", "stereo");
    spatial::SyncModeFromSettings();
    Check(spatial::ActiveMode() == spatial::AudioMode::Stereo, "audio_mode=stereo switches back");
    // Switching back mid-block keeps every sample (the part-mixed HRTF block is flushed, not dropped).
    auto frames_out = [&](bool hrtf_first) {
        mixer::InitBackend(mixer::Backend::Native);
        mixer::ResetForTest();
        auto* nat = mixer::NativeInstance();
        u64 n = 0;
        nat->SetOutput([&](const s16*, u32 count) { n += count; });
        nat->SetOutputFloat([&](const float*, u32 count, u32) { n += count; });
        mixer::Init();
        for (int step = 0; step < 6; ++step) {
            spatial::SetAudioMode(hrtf_first && step < 4 ? spatial::AudioMode::Hrtf : spatial::AudioMode::Stereo);
            ps2host::AdvanceClock(10'000'000ull);
            nat->Advance(ps2host::iop::NowUs());
        }
        nat->SetOutput(nullptr);
        nat->SetOutputFloat(nullptr);
        return n;
    };
    const u64 switched = frames_out(true), plain = frames_out(false);
    Check(switched == plain && plain > 0, "HRTF -> stereo mid-block drops no samples");

    // 2. 5.1 Surround (6 channels: FL, FR, FC, LFE, BL, BR).
    const auto s51_front = render_pos(spatial::AudioMode::Surround51, {0.0f, 0.0f, 20.0f}, true, 0x1000, ch);
    Check(ch == 6, "5.1 mode emits 6 channels");
    Check(s51_front[2] > s51_front[4] * 10.0 && s51_front[2] > s51_front[5] * 10.0 && s51_front[2] > 1e-4,
          "5.1 front emitter focuses on Front Center (FC)");

    const auto s51_bass = render_pos(spatial::AudioMode::Surround51, {0.0f, 0.0f, 20.0f}, true, 0x0400, ch);
    Check(s51_bass[3] > 1e-6, "5.1 LFE channel receives low-frequency bass energy");

    const auto s51_back_left = render_pos(spatial::AudioMode::Surround51, {-15.0f, 0.0f, -15.0f}, true, 0x1000, ch);
    Check(s51_back_left[4] > s51_back_left[0] * 10.0 && s51_back_left[4] > s51_back_left[5] * 10.0,
          "5.1 rear-left emitter focuses on Back Left (BL)");

    const auto s51_back_right = render_pos(spatial::AudioMode::Surround51, {15.0f, 0.0f, -15.0f}, true, 0x1000, ch);
    Check(s51_back_right[5] > s51_back_right[1] * 10.0 && s51_back_right[5] > s51_back_right[4] * 10.0,
          "5.1 rear-right emitter focuses on Back Right (BR)");

    // Non-spatial 2D sound in 5.1 stays on FL/FR (silent in rear/center).
    const auto s51_2d = render_pos(spatial::AudioMode::Surround51, {0.0f, 0.0f, -20.0f}, false, 0x1000, ch);
    Check(s51_2d[0] > 1e-4 && s51_2d[1] > 1e-4 && s51_2d[2] == 0.0 && s51_2d[4] == 0.0 && s51_2d[5] == 0.0,
          "5.1 non-spatial 2D sound routes cleanly to FL/FR only");

    // 3. 7.1 Surround (8 channels: FL, FR, FC, LFE, BL, BR, SL, SR).
    const auto s71_side_right = render_pos(spatial::AudioMode::Surround71, {20.0f, 0.0f, 0.0f}, true, 0x1000, ch);
    Check(ch == 8, "7.1 mode emits 8 channels");
    Check(s71_side_right[7] > s71_side_right[6] * 10.0 && s71_side_right[7] > s71_side_right[0] * 10.0 &&
              s71_side_right[7] > 1e-4,
          "7.1 right-side emitter focuses on Side Right (SR)");

    const auto s71_side_left = render_pos(spatial::AudioMode::Surround71, {-20.0f, 0.0f, 0.0f}, true, 0x1000, ch);
    Check(s71_side_left[6] > s71_side_left[7] * 10.0 && s71_side_left[6] > s71_side_left[1] * 10.0 &&
              s71_side_left[6] > 1e-4,
          "7.1 left-side emitter focuses on Side Left (SL)");

    // Restore default Stereo mode so subsequent tests are unaffected.
    spatial::SetAudioMode(spatial::AudioMode::Stereo);
    spatial::ResetSceneState();
    ps2host::iop::Free(iop_buf);
}

/* 12. AC2:AA extensions: 64-byte DMA voice transfer alignment, FSIOPSND new
   RPCs (GetHdAdsr/SetHdAdsr, GetChStat, VoiceCountById, SetRelativeTempo),
   and FSIOPAPM (0x1234) VAGp briefing voice playback. */
void TestAc2aaSoundExtensions() {
    std::printf("Test 12: AC2:AA sound extensions (DMA alignment, new FSIOPSND RPCs, FSIOPAPM)\n");
    HeldClock held;
    using namespace layered::sound;

    auto call_fs = [](u32 proc, std::initializer_list<u32> words) {
        std::vector<u8> req(64, 0);
        u32 idx = 1;
        for (u32 w : words) {
            if ((idx + 1) * 4 <= req.size()) std::memcpy(req.data() + idx * 4, &w, 4);
            ++idx;
        }
        return fs::Rpc(proc, req);
    };
    auto reply_u32 = [](const std::vector<u8>& r) {
        u32 v = 0;
        if (r.size() >= 4) std::memcpy(&v, r.data(), 4);
        return v;
    };

    // 1. 64-byte DMA alignment on both Native and Spu2 backends (LIBSD.IRX parity).
    const u32 iop_buf = ps2host::iop::Allocate(0x100);
    std::vector<u8> dummy(0x100, 0);
    WriteIopBytes(iop_buf, dummy.data(), u32(dummy.size()));
    for (mixer::Backend b : {mixer::Backend::Native, mixer::Backend::Spu2}) {
        mixer::InitBackend(b);
        mixer::Init();
        Check(mixer::UploadSampleData(0, 0, iop_buf, 0x5010, 0x20) == 0x40,
              b == mixer::Backend::Native ? "native UploadSampleData rounds 0x20 up to 0x40"
                                          : "SPU2 SdVoiceTrans rounds 0x20 up to 0x40");
        Check(mixer::UploadSampleData(0, 0, iop_buf, 0x5010, 0x40) == 0x40,
              b == mixer::Backend::Native ? "native UploadSampleData keeps aligned 0x40"
                                          : "SPU2 SdVoiceTrans keeps aligned 0x40");
        Check(mixer::UploadSampleData(0, 8, iop_buf, 0x5010, 0x20) == 0,
              b == mixer::Backend::Native ? "native UploadSampleData IO mode returns 0"
                                          : "SPU2 SdVoiceTrans IO mode returns 0");
    }
    ps2host::iop::Free(iop_buf);

    // 2. FSIOPSND new RPCs: GetHdAdsr (0x110), SetHdAdsr (0x120), GetChStat (0x1090),
    //    VoiceCountById (0x1100), SetRelativeTempo (0x2080).
    mixer::InitBackend(mixer::Backend::Native);
    fs::Init();
    (void)call_fs(0x10, {});
    const u32 hd_size = 0x160;
    const u32 hd_iop = ps2host::iop::Allocate(hd_size);
    std::vector<u8> zeros(hd_size, 0);
    WriteIopBytes(hd_iop, zeros.data(), hd_size);
    WriteIopBytes(hd_iop + 0x00, "IECSsreV", 8);
    WriteIopBytes(hd_iop + 0x10, "IECSdaeH", 8);
    WriteIopU32(hd_iop + 0x24, 0x40);
    WriteIopU32(hd_iop + 0x28, 0x90);
    WriteIopU32(hd_iop + 0x2C, 0xC0);
    WriteIopU32(hd_iop + 0x30, 0x120);
    WriteIopBytes(hd_iop + 0x40, "IECSgorP", 8);
    WriteIopU32(hd_iop + 0x4C, 0);
    WriteIopU32(hd_iop + 0x50, 0x14);
    WriteIopU32(hd_iop + 0x54 + 0x00, 0x24);
    WriteIopU8(hd_iop + 0x54 + 0x04, 1);
    WriteIopU16(hd_iop + 0x54 + 0x24 + 0x00, 0);
    WriteIopBytes(hd_iop + 0x90, "IECStesS", 8);
    WriteIopU32(hd_iop + 0x9C, 0);
    WriteIopU32(hd_iop + 0xA0, 0x14);
    WriteIopU8(hd_iop + 0xA4 + 0x03, 1);
    WriteIopU16(hd_iop + 0xA4 + 0x04, 0);
    WriteIopBytes(hd_iop + 0xC0, "IECSlpmS", 8);
    WriteIopU32(hd_iop + 0xCC, 0);
    WriteIopU32(hd_iop + 0xD0, 0x14);
    WriteIopU16(hd_iop + 0xD4 + 0x12, 0x000F);
    WriteIopU16(hd_iop + 0xD4 + 0x14, 0x1FC4);
    WriteIopBytes(hd_iop + 0x120, "IECSigaV", 8);
    WriteIopU32(hd_iop + 0x12C, 0);
    WriteIopU32(hd_iop + 0x130, 0x14);

    const u32 orig_adsr = reply_u32(call_fs(0x110, {hd_iop, hd_size, 0}));
    Check(orig_adsr == 0x000F1FC4u, "FSIOPSND 0x110 GetHdAdsr reads initial packed ADSR");
    const u32 new_adsr = 0x12345678u;
    (void)call_fs(0x120, {hd_iop, hd_size, 0, new_adsr});
    const u32 updated_adsr = reply_u32(call_fs(0x110, {hd_iop, hd_size, 0}));
    Check(updated_adsr == new_adsr, "FSIOPSND 0x120 SetHdAdsr updates packed ADSR");

    const std::vector<u8> ch_stat = call_fs(0x1090, {0});
    Check(ch_stat.size() == 16 && ch_stat[0] == 0, "FSIOPSND 0x1090 GetChStat returns 16-byte channel status");
    Check(reply_u32(call_fs(0x1100, {0, 0})) == 0, "FSIOPSND 0x1100 VoiceCountById returns 0 when idle");
    Check(reply_u32(call_fs(0x2080, {0, 0x140})) == 0, "FSIOPSND 0x2080 SetRelativeTempo succeeds");
    ps2host::iop::Free(hd_iop);

    // 3. FSIOPAPM (0x00001234): VAGp ADPCM briefing voice state machine + mix output.
    const std::vector<u8> vag_blocks = MakeAdpcmWave(64, false, 0, 1);
    std::vector<u8> disc_img(2 * ps2host::kSectorSize, 0);
    std::memcpy(disc_img.data(), "VAGp", 4);
    const u32 vag_sz = u32(vag_blocks.size());
    const u32 vag_rate = 44100u;
    auto write_be32 = [&](std::size_t off, u32 v) {
        disc_img[off + 0] = u8(v >> 24);
        disc_img[off + 1] = u8(v >> 16);
        disc_img[off + 2] = u8(v >> 8);
        disc_img[off + 3] = u8(v);
    };
    write_be32(0x0C, vag_sz);
    write_be32(0x10, vag_rate);
    std::memcpy(disc_img.data() + 0x40, vag_blocks.data(), vag_blocks.size());
    ps2host::GuestDisc().Use(disc_img);

    auto call_apm = [](u32 proc, u32 arg0 = 0) {
        std::vector<u8> req(16, 0);
        std::memcpy(req.data(), &arg0, 4);
        return apm::Rpc(proc, req);
    };

    apm::Reset();
    mixer::SetAuxMixCallback(apm::Mix);
    Check(reply_u32(call_apm(0x8400)) == 0x1000, "FSIOPAPM starts idle (0x1000)");
    (void)call_apm(0x8500, 0);
    Check(reply_u32(call_apm(0x8400)) == 0x3000, "FSIOPAPM CdStInit transitions to preloaded (0x3000)");
    (void)call_apm(0x8800, 0x3FFF);
    (void)call_apm(0x8100, 0);
    Check(reply_u32(call_apm(0x8400)) == 0x4002, "FSIOPAPM Start transitions to playing (0x4002)");

    std::vector<s16> apm_out;
    mixer::NativeInstance()->SetOutput([&](const s16* frames, u32 count) {
        apm_out.insert(apm_out.end(), frames, frames + std::size_t(count) * 2);
    });
    mixer::SetCoreMainVolume(1, 0x3FFF, 0x3FFF);
    ps2host::AdvanceClock(200'000'000ull);
    ps2host::iop::SoundCatchUp();

    s32 apm_peak = 0;
    for (s16 s : apm_out) apm_peak = std::max(apm_peak, std::abs(s32(s)));
    Check(apm_peak > 500, "FSIOPAPM briefing voice mixes non-silent audio through native mixer");
    Check(reply_u32(call_apm(0x8400)) == 0x8000, "FSIOPAPM transitions to ended (0x8000) after clip finishes");
    (void)call_apm(0x8900, 0);
    Check(reply_u32(call_apm(0x8400)) == 0x1000, "FSIOPAPM Close transitions back to idle (0x1000)");
    mixer::SetAuxMixCallback(nullptr);
}

/* 13. AC3's FSIOPSND additions: a voice's VOLL/VOLR by libsd entry (0x1120..0x1150),
   both backends, and the SE tables (0x81110, 0x81180) answered whole. */
void TestAc3SoundExtensions() {
    std::printf("Test 13: AC3 FSIOPSND additions (voice volume by entry, SE tables)\n");
    HeldClock held;
    using namespace layered::sound;
    auto call_fs = [](u32 proc, std::initializer_list<u32> words) {
        std::vector<u8> req(64, 0);
        u32 idx = 1;
        for (u32 w : words) std::memcpy(req.data() + 4 * idx++, &w, 4);
        return fs::Rpc(proc, req);
    };
    auto reply_u32 = [](const std::vector<u8>& r) {
        u32 v = 0;
        std::memcpy(&v, r.data(), 4);
        return v;
    };
    for (mixer::Backend b : {mixer::Backend::Native, mixer::Backend::Spu2}) {
        mixer::InitBackend(b);
        mixer::Init();
        (void)call_fs(0x1120, {1, 5, 0x1234});  // core 1, voice 5: entry 0x0B
        (void)call_fs(0x1130, {1, 5, 0x0321});
        const bool native = b == mixer::Backend::Native;
        Check(reply_u32(call_fs(0x1140, {1, 5})) == 0x1234, native ? "native 0x1140 reads back VOLL" : "SPU2 0x1140 reads back VOLL");
        Check(reply_u32(call_fs(0x1150, {1, 5})) == 0x0321, native ? "native 0x1150 reads back VOLR" : "SPU2 0x1150 reads back VOLR");
        Check(reply_u32(call_fs(0x1140, {0, 5})) == 0, native ? "native 0x1140 keeps cores apart" : "SPU2 0x1140 keeps cores apart");
    }
    mixer::InitBackend(mixer::Backend::Native);
    Check(call_fs(0x81180, {}).size() == 0x100 && call_fs(0x81110, {}).size() == 0x100, "0x81110/0x81180 answer a whole table");
    Check(reply_u32(call_fs(0x1170, {0, 1})) == 0xFFFFFFFFu, "0x1170 answers -1 for a MIDI port");
}

/* 15. An SE-mode port (0x1160, the surround setting's ports 4 and 6): FE
   records key the program of the bank slot their channel names, with their
   velocity through the sample set's curve, their pan and raw pitch; MIDI
   on that port is ignored; an FE note-off releases by slot, program, key and
   id; 0x1170 finds the voices by id; the EE's surround volumes (0x411C0)
   land on them at the end of the tick. */
void TestSeModePort() {
    std::printf("Test 15: SE-mode port (0x1160 FE records, 0x1170, 0x411C0)\n");
    HeldClock held;
    using namespace layered::sound;
    CaptureSession session(mixer::Backend::Native);
    fs::Init();
    const auto frame = [] {  // a 60 Hz frame: four ticks, the voices mixed
        ps2host::AdvanceClock(16'683'333ull);
        ps2host::iop::Run();
    };
    const u32 hd = ps2host::iop::Allocate(0x400);
    std::memset(Iop(hd, 0x400), 0, 0x400);
    WriteIopBytes(hd + 0x00, "IECSsreV", 8);
    WriteIopBytes(hd + 0x10, "IECSdaeH", 8);
    WriteIopU32(hd + 0x24, 0x40);
    WriteIopU32(hd + 0x28, 0x90);
    WriteIopU32(hd + 0x2C, 0xC0);
    WriteIopU32(hd + 0x30, 0x120);
    WriteIopBytes(hd + 0x40, "IECSgorP", 8);
    WriteIopU32(hd + 0x50, 0x14);  // program 0
    WriteIopU32(hd + 0x54, 0x24);
    WriteIopU8(hd + 0x58, 1);
    WriteIopU8(hd + 0x5A, 0x7F);
    WriteIopU8(hd + 0x5B, 0x40);
    WriteIopU8(hd + 0x78 + 0x04, 127);  // its split: keys 0..127, set 0
    WriteIopU8(hd + 0x78 + 0x10, 0x7F);
    WriteIopU8(hd + 0x78 + 0x11, 0x40);
    WriteIopBytes(hd + 0x90, "IECStesS", 8);
    WriteIopU32(hd + 0xA0, 0x14);
    WriteIopU8(hd + 0xA4 + 0x00, 1);  // velocity curve 1: 0x80 - velocity
    WriteIopU8(hd + 0xA4 + 0x02, 127);
    WriteIopU8(hd + 0xA4 + 0x03, 1);
    WriteIopBytes(hd + 0xC0, "IECSlpmS", 8);
    WriteIopU32(hd + 0xD0, 0x14);
    const u32 sm = hd + 0xD4;
    WriteIopU8(sm + 0x04, 127);
    WriteIopU8(sm + 0x0B, 60);
    WriteIopU8(sm + 0x0D, 0x40);
    WriteIopU8(sm + 0x10, 0x7F);
    WriteIopU16(sm + 0x12, 0x00FF);
    WriteIopU16(sm + 0x14, 0x1FC4);
    WriteIopU8(sm + 0x29, 0x03);
    WriteIopBytes(hd + 0x120, "IECSigaV", 8);
    WriteIopU32(hd + 0x130, 0x14);
    WriteIopU16(hd + 0x138, 48000);

    const u32 bd = ps2host::iop::Allocate(0x100);
    const std::vector<u8> vag = MakeAdpcmWave(4, true, 1, 1);  // looping: held until released
    WriteIopBytes(bd, vag.data(), u32(vag.size()));
    const u32 se_buf = ReplyWord(fs::Rpc(0x10, MakeRpcWords({0})));
    fs::Rpc(0x1000, MakeRpcWords({0, 0, bd, 0x9000, 0x100}));
    fs::Rpc(0x1010, MakeRpcWords({0, 4, 0x9000, hd, 0}));
    Check(ReplyWord(fs::Rpc(0x1160, MakeRpcWords({0, 4, 0}))) == 0, "0x1160 puts port 4 in SE mode");
    const auto flush = [&](std::vector<u8> bytes) {
        const std::vector<u8> rec = [&] {
            std::vector<u8> r = {0xFF, 4, u8(bytes.size())};
            r.insert(r.end(), bytes.begin(), bytes.end());
            return r;
        }();
        WriteIopU32(se_buf, u32(rec.size()));
        WriteIopBytes(se_buf + 4, rec.data(), u32(rec.size()));
        fs::Rpc(0x1080, MakeRpcWords({0}));
        frame();
    };
    // FE, flag 1, id, status A0 (slot 0), program, key, velocity, pan, raw pitch (2 x 7 bits).
    const auto se = [](u32 id, u8 status, u8 key, u8 vel, u8 pan, u16 pitch) {
        return std::vector<u8>{0xFE, 1, u8(id), u8(id >> 8), u8(id >> 16), u8(id >> 24), status, 0, key, vel, pan,
                               u8(pitch & 0x7F), u8(pitch >> 7)};
    };
    const auto chstat = [&](u32 ch) { return fs::Rpc(0x1090, MakeRpcWords({0, 4}))[ch]; };  // 1 held, 4 released
    const auto voices = [&](u32 id) {
        const u32 n = ReplyWord(fs::Rpc(0x1170, MakeRpcWords({0, 4, id})));
        const std::vector<u8> table = fs::Rpc(0x81180, MakeRpcWords({0}));
        return n <= 48 ? std::vector<u32>(table.begin(), table.begin() + n) : std::vector<u32>{};
    };
    const auto param = [](u32 voice, u32 reg) { return mixer::GetRawParam(voice / 24 | (voice % 24) << 1 | reg << 8); };

    std::vector<u8> first = {0xC1, 0x00, 0x91, 60, 100};  // MIDI on channel 1: ignored by an SE-mode port
    const std::vector<u8> a = se(0x10000006, 0xA0, 72, 1, 0x40, 0);
    first.insert(first.end(), a.begin(), a.end());
    flush(first);
    const std::vector<u32> by_id = voices(6);
    const std::vector<u8> status = fs::Rpc(0x81020, MakeRpcWords({0}));
    Check(chstat(0) == 1 && chstat(1) == 0, "an FE note-on keys channel 0, the MIDI note nothing");
    Check(by_id.size() == 1 && status[8 + by_id[0]] == 0xA4, "0x1170 + 0x81180 give its voice, keyed on port 4");
    if (by_id.size() == 1) {
        const u32 v = by_id[0];
        Check(param(v, 2) == 0x2000, "its pitch is key 72 against base 60 at 48 kHz");
        Check(param(v, 0) == param(v, 1) && param(v, 0) > 0x1000, "pan 0x40 centred, velocity 1 loud through curve 1");
    }
    flush(se(0x10000007, 0x90, 60, 0x7F, 0x7F, 0x1234));
    const std::vector<u32> right = voices(7);
    Check(right.size() == 1, "a 90 record keys a second voice");
    if (right.size() == 1) {
        Check(param(right[0], 2) == 0x1234, "a raw pitch is written as it is");
        Check(param(right[0], 0) == 0 && param(right[0], 1) > 0, "pan 0x7F is hard right");
    }
    std::vector<u8> pack(0x40, 0);  // base 0, count 7: entry 6 is id 0x10000006
    const u16 l = 0x1111, r = 0x2222, count = 7;
    std::memcpy(pack.data() + 2 * 6, &l, 2);
    std::memcpy(pack.data() + 0x1E + 2 * 6, &r, 2);
    std::memcpy(pack.data() + 0x3E, &count, 2);
    fs::Rpc(0x411C0, pack);
    frame();
    if (by_id.size() == 1)
        Check(param(by_id[0], 0) == 0x1111 && param(by_id[0], 1) == 0x2222, "0x411C0's volumes land on id 6's voice");
    flush(se(0x10000006, 0xA0, 72, 0, 0x40, 0));  // a fast release: gone within the frame
    Check(voices(6).empty() && voices(7).size() == 1 && chstat(0) == 1, "an FE velocity 0 releases id 6's voice, not id 7's");
    Check(ReplyWord(fs::Rpc(0x1170, MakeRpcWords({0, 5, 6}))) == 0xFFFFFFFFu, "0x1170 on a MIDI port answers -1");
    fs::Rpc(0x20, MakeRpcWords({0}));
    ps2host::iop::Free(hd);
    ps2host::iop::Free(bd);
}

/* 14. The mission radio voices (vag.cpp): a clip read from the EE address in
   the EE's record, the status the EE polls, and the clip played at its pitch,
   volume and length. */
void TestEeVagStream() {
    std::printf("Test 14: EE-fed VAG stream (acvag / FSSDEVAG)\n");
    HeldClock held;
    using namespace layered::sound;
    CaptureSession capture(mixer::Backend::Native);
    std::vector<s16>& out = capture.pcm;
    mixer::Init();
    mixer::SetCoreMainVolume(1, 0x3FFF, 0x3FFF);
    mixer::SetAuxMixCallback(vag::Mix);
    ps2host::iop::SoundCatchUp();  // the mixer's clock starts here

    // Filter 0, shift 4, every nibble 3: each sample is 0x3000 >> 4 = 768, no history.
    constexpr u32 kBlocks = 40, kRecord = 0x00100000, kClip = 0x00100100;
    std::vector<u8> clip(kBlocks * 16, 0x33);
    for (u32 b = 0; b < kBlocks; ++b) clip[b * 16] = 0x04, clip[b * 16 + 1] = b + 1 == kBlocks ? 0x07 : 0x02;
    s16 decoded[28];
    s32 older = 0, old = 0;
    mixer::DecodeAdpcmBlock(clip.data(), decoded, older, old);
    Check(decoded[0] == 768 && decoded[27] == 768, "VAG block decodes (filter 0, shift 4)");
    ps2host::GuestMemory().WriteBytes(kClip, clip.data(), clip.size());
    const u32 uncached = 0x20000000u | kClip;  // the EE hands over its uncached mirror
    ps2host::GuestMemory().Write(kRecord + 8, uncached, 4);

    vag::Init(kRecord);
    Check(vag::Status() == 0 && !vag::Start() && !vag::Close(), "idle after Init: no Start, no Close");
    Check(!vag::Setup(0xFFFFFFF0u, 24000) && vag::Status() == 0, "Setup rejects a size past RDRAM");
    Check(vag::Setup(u32(clip.size()), 24000) && vag::Status() == 3, "Setup: ready (3), the EE's cue to Start");
    Check(!vag::Setup(u32(clip.size()), 24000), "Setup while set up fails");
    vag::Volume(0x3FFF, 0x2000);
    Check(vag::Start() && vag::Status() == 0xA, "Start: playing (0xA)");

    out.clear();
    ps2host::AdvanceClock(100'000'000ull);  // 100 ms: the clip is 76 ms
    ps2host::iop::SoundCatchUp();
    Check(vag::Status() == 8, "played out: ended (8), the EE's cue to Close");

    // 24 kHz is pitch 0x800: two output frames a sample, to the second to last block.
    u32 voiced = 0, first = 0;
    s32 left = 0, right = 0;
    for (std::size_t k = 0; k + 1 < out.size(); k += 2) {
        if (!out[k]) continue;
        if (!voiced++) first = u32(k / 2), left = out[k], right = out[k + 1];
    }
    Check(voiced == (kBlocks - 2) * 28 * 2, "length: (blocks - 2) * 28 samples at 24 kHz on 48 kHz");
    Check(std::abs(left - 767) <= 2 && std::abs(right - 384) <= 2, "level: the samples at the voice's VOLL / VOLR");
    for (u32 k = first; k < first + voiced; ++k)
        if (out[2 * k] != left) {
            Check(false, "the clip plays without gaps");
            break;
        }
    Check(vag::Close() && vag::Status() == 0 && !vag::Close(), "Close: idle (0), a second Close fails");

    // Pause holds the clip, Start resumes it.
    Check(vag::Setup(u32(clip.size()), 24000) && vag::Start(), "a second clip starts");
    ps2host::AdvanceClock(10'000'000ull);
    ps2host::iop::SoundCatchUp();
    Check(vag::Pause() && vag::Status() == 6 && !vag::Pause(), "Pause: paused (6)");
    out.clear();
    ps2host::AdvanceClock(10'000'000ull);
    ps2host::iop::SoundCatchUp();
    Check(std::all_of(out.begin(), out.end(), [](s16 s) { return s == 0; }), "silent while paused");
    Check(vag::Start() && vag::Status() == 0xA && vag::Close(), "Start resumes, Close stops");
    mixer::SetAuxMixCallback(nullptr);
}

}  // namespace

int main(int argc, char** argv) {
    std::string dump_dir;
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::strcmp(argv[i], "--dump-wav") == 0) dump_dir = argv[i + 1];
    }

    TestAdsSelfCheckBothBackends();
    TestVoiceAdpcmParity();
    TestEndToEndFsSynSeqParity(dump_dir);
    TestAdsStreamParity(dump_dir);
    TestSdrMovieStreamParity();
    TestReverbPresetsAndCleanliness(dump_dir);
    TestBankOverwriteInvalidatesCache();
    TestVoiceStealingAndInputVolumeRamp();
    BenchmarkNativeVsSpu2();
    TestSpatialCoordinates();
    TestSpatialHrtfAndSurround();
    TestAc2aaSoundExtensions();
    TestAc3SoundExtensions();
    TestSeModePort();
    TestEeVagStream();

    std::printf(g_failures ? "sound mixer tests: %d failed\n" : "sound mixer tests: all passed\n", g_failures);
    return g_failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
