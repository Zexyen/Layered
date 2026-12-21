#include "ac3sl/ac3sl_fmv.h"

#include "fmv.h"
#include "ps2host/native_video.h"
#include "ps2host/settings.h"

namespace layered_ac3sl {
void F_00298C10(lifted::Context& c);
void F_001477A0(lifted::Context& c);
void F_00147978(lifted::Context& c);
void F_00147C50(lifted::Context& c);
void F_00147C98(lifted::Context& c);
}  // namespace layered_ac3sl

namespace layered {
namespace {

// SLUS_206.44 mpegstr vblank handler 0x00298C40 kicks each field's GIF chain
// through 0x00298C10; the odd-field kick (packet $s0 + 0x40) returns to 0x00298D3C.
void Ac3SlFmvFieldKick(lifted::Context& c) { FmvFieldKick(c, layered_ac3sl::F_00298C10, 0x00298D3Cu); }

}  // namespace

void RegisterAc3SlFmv() {
    ps2host::Override(0x00298C10u, Ac3SlFmvFieldKick, "Silent Line FMV field kick (native video skip / no shake)");

    // Embedded in-memory .m2v texture player (ac_mpeg) used for Mail video attachments.
    RegisterEmbeddedMpeg({
        0x005C3910u, 0x0059C9A8u,
        0x001477A0u, 0x00147978u, 0x00147C50u, 0x00147C98u,
        layered_ac3sl::F_001477A0, layered_ac3sl::F_00147978,
        layered_ac3sl::F_00147C50, layered_ac3sl::F_00147C98,
    });

    // PsIIlibmpeg 2700 entry points, matched against AC2:AA's libmpeg (SLUS_202.49)
    // by masked instruction signature and by the libmpeg call pattern of the
    // movie players at 0x0029AD98 / 0x001477A0. sceMpegDemuxPss(Ring) and
    // sceMpegAddStrCallback are not called: the game demuxes PSS itself.
    ps2host::RegisterSceMpegFunction("sceMpegInit", 0x00320450u);
    ps2host::RegisterSceMpegFunction("sceMpegCreate", 0x00320500u);
    ps2host::RegisterSceMpegFunction("sceMpegDelete", 0x00320710u);
    ps2host::RegisterSceMpegFunction("sceMpegGetPicture", 0x00320758u);
    ps2host::RegisterSceMpegFunction("sceMpegGetPictureRAW8", 0x003207A0u);
    ps2host::RegisterSceMpegFunction("sceMpegSetDecodeMode", 0x00320848u);
    ps2host::RegisterSceMpegFunction("sceMpegIsEnd", 0x00320880u);
    ps2host::RegisterSceMpegFunction("sceMpegIsRefIErr", 0x00320890u);
    ps2host::RegisterSceMpegFunction("sceMpegReset", 0x003208A0u);
    ps2host::RegisterSceMpegFunction("sceMpegAddCallback", 0x00320950u);
}

}  // namespace layered
