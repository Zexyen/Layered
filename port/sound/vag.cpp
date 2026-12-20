/*
 * The mission radio voices, native: ACIOPSS's acvag (AC3) and FSSDEVAG
 * (Silent Line), one module in two builds. A clip is a VAG body the EE holds
 * in its own RAM; the module plays it on one SPU2 voice (core 1 voice 23)
 * from a ring of two halves in SPU RAM, pitch rate * 4096 / 48000.
 *
 * The original pulls the clip from the EE: Setup (and every refill after)
 * calls the EE's RPC server (AC3 0x3010 procedure 0x2040, Silent Line 0x102A
 * plugin 3's 0x2040000) with a read position and size; the EE copies that
 * much from its record's clip address (word +8 of the record) into the IOP
 * buffer by SIF DMA, and answers with TransFinish (0x2050) when the DMA is
 * done. The voice's IRQ at each half boundary refills the half just played.
 * The EE polls the status (0x2070) once a frame: 3 when the first two halves
 * are in SPU RAM, then it sends Start; 8 when the voice reaches the clip's
 * second to last block (the IRQ the module arms last, two halves after its
 * last read), then it sends Close.
 *
 * Here the host has no IOP-to-EE RPC, so Setup decodes the whole clip straight
 * from the record's EE address (the EE holds all of it before Setup) and it's
 * mixed into core 1's dry mix beside FSIOPAPM's briefing voices, at the
 * module's pitch and voice volume. The status follows the samples played: 3 at
 * once, 0xA (waiting for the next half) while playing, 8 at the second to last
 * block.
 */

#include <cstdio>
#include <cstdlib>
#include <vector>

#include "mixer.h"
#include "sound.h"

#include "ps2host/iop_sound.h"

namespace layered::sound::vag {

namespace {

constexpr u32 kIdle = 0, kReady = 3, kPaused = 6, kEnded = 8, kPlaying = 0xA;

struct Clip {
    u32 ee_record = 0;
    u32 status = kIdle;
    std::vector<s16> pcm;
    u32 end = 0;    // samples played when the status turns 8
    u64 pos = 0;    // in samples, 12 fraction bits as the SPU2's pitch counter
    u32 pitch = 0;
    s32 volume_l = 0, volume_r = 0;
};
Clip clip;
const bool log_calls = std::getenv("LAYERED_SOUND_LOG") != nullptr;

s32 VoiceVolume(u16 reg) { return (reg & 0x8000) ? 0x7FFF : s32(s16(u16(reg << 1))); }

}  // namespace

void Init(u32 ee_record) {
    clip = Clip{};
    clip.ee_record = ee_record;
}

bool Setup(u32 size, u32 rate) {
    // The size is the EE's word: bound it to RDRAM so Translate's u32 range check can't wrap.
    if (clip.status != kIdle || size < 0x20 || size > 0x02000000) return false;
    const u32 source = ps2host::GuestMemory().Read(clip.ee_record + 8, 4);
    const u8* data = ps2host::GuestMemory().Translate(source & 0x01FFFFFF, size);
    if (!data) return false;
    clip.pcm.resize(size / 16 * 28);
    s32 older = 0, old = 0;
    for (u32 b = 0; b < size / 16; ++b) mixer::DecodeAdpcmBlock(data + b * 16, &clip.pcm[b * 28], older, old);
    clip.end = (size / 16 - 2) * 28;
    clip.pitch = u32((u64(rate) << 12) / 48000);
    clip.pos = 0;
    clip.status = kReady;
    if (log_calls)
        std::fprintf(stderr, "[sound] vag: clip %08X, %u bytes at %u Hz, %u samples (%.3f s) at %llu us\n",
                     unsigned(source), unsigned(size), unsigned(rate), unsigned(clip.end), double(clip.end) / rate,
                     static_cast<unsigned long long>(ps2host::iop::NowUs()));
    return true;
}

bool Start() {
    if (clip.status != kReady && clip.status != kPaused) return false;
    // shortcut: a paused clip resumes where it stopped; the original keys the voice on again from the ring's start.
    clip.status = kPlaying;
    return true;
}

bool Pause() {
    if (clip.status != kPlaying) return false;
    clip.status = kPaused;
    return true;
}

bool Close() {
    if (clip.status == kIdle) return false;
    if (log_calls)
        std::fprintf(stderr, "[sound] vag: close (status %u, %llu of %u samples) at %llu us\n", unsigned(clip.status),
                     static_cast<unsigned long long>(clip.pos >> 12), unsigned(clip.end),
                     static_cast<unsigned long long>(ps2host::iop::NowUs()));
    clip.status = kIdle;
    clip.pcm.clear();
    return true;
}

void Volume(u16 left, u16 right) {
    clip.volume_l = VoiceVolume(left);
    clip.volume_r = VoiceVolume(right);
}

u32 Status() { return clip.status; }

void Mix(s32* dry_l, s32* dry_r, u32 frames) {
    if (clip.status != kPlaying) return;
    for (u32 k = 0; k < frames; ++k) {
        const u64 i = clip.pos >> 12;
        if (i >= clip.end) {
            clip.status = kEnded;
            if (log_calls)
                std::fprintf(stderr, "[sound] vag: ended at %llu us\n",
                             static_cast<unsigned long long>(ps2host::iop::NowUs()));
            return;
        }
        const s32 s0 = clip.pcm[i], s1 = clip.pcm[i + 1], frac = s32(clip.pos & 0xFFF);
        const s32 s = s0 + (((s1 - s0) * frac) >> 12);
        dry_l[k] += (s * clip.volume_l) >> 15;
        dry_r[k] += (s * clip.volume_r) >> 15;
        clip.pos += clip.pitch;
    }
}

}  // namespace layered::sound::vag
