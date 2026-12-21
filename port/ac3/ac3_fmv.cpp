#include "ac3/ac3_fmv.h"

#include "fmv.h"
#include "ps2host/native_video.h"
#include "ps2host/settings.h"

namespace layered_ac3 {
void F_00162E28(lifted::Context& c);
void F_001D42F8(lifted::Context& c);
void F_001D44C0(lifted::Context& c);
void F_001D47A0(lifted::Context& c);
void F_001D47E8(lifted::Context& c);
}  // namespace layered_ac3

namespace layered {
namespace {

// SLUS_204.35 mpegstr vblank handler 0x00162E58 kicks each field's GIF chain
// through 0x00162E28; the odd-field kick (packet $s0 + 0x40) returns to 0x00162F58.
void Ac3FmvFieldKick(lifted::Context& c) { FmvFieldKick(c, layered_ac3::F_00162E28, 0x00162F58u); }

}  // namespace

void RegisterAc3Fmv() {
    ps2host::Override(0x00162E28u, Ac3FmvFieldKick, "AC3 FMV field kick (native video skip / no shake)");

    // Embedded in-memory .m2v texture player (ac_mpeg) used for Mail video attachments
    // and embedded logo loops.
    RegisterEmbeddedMpeg({
        0x0070A520u, 0x005F0B40u,
        0x001D42F8u, 0x001D44C0u, 0x001D47A0u, 0x001D47E8u,
        layered_ac3::F_001D42F8, layered_ac3::F_001D44C0,
        layered_ac3::F_001D47A0, layered_ac3::F_001D47E8,
    });

    // PsIIlibmpeg 2420 entry points, matched against AC2:AA's libmpeg (SLUS_202.49)
    // by masked instruction signature and by the libmpeg call pattern of the
    // movie players at 0x00164818 / 0x001D42F8. sceMpegDemuxPss(Ring) and
    // sceMpegAddStrCallback are not called: the game demuxes PSS itself.
    ps2host::RegisterSceMpegFunction("sceMpegInit", 0x002E92B0u);
    ps2host::RegisterSceMpegFunction("sceMpegCreate", 0x002E9350u);
    ps2host::RegisterSceMpegFunction("sceMpegDelete", 0x002E9558u);
    ps2host::RegisterSceMpegFunction("sceMpegGetPicture", 0x002E9588u);
    ps2host::RegisterSceMpegFunction("sceMpegGetPictureRAW8", 0x002E95D0u);
    ps2host::RegisterSceMpegFunction("sceMpegSetDecodeMode", 0x002E9668u);
    ps2host::RegisterSceMpegFunction("sceMpegIsEnd", 0x002E96A0u);
    ps2host::RegisterSceMpegFunction("sceMpegIsRefIErr", 0x002E96B0u);
    ps2host::RegisterSceMpegFunction("sceMpegReset", 0x002E96C0u);
    ps2host::RegisterSceMpegFunction("sceMpegAddCallback", 0x002E9768u);
}

}  // namespace layered
