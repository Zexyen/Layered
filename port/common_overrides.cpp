#include "common_overrides.h"

#include "prompts.h"
#include "ps2host/run.h"
#include "ps2host/settings.h"
#include "ps2host/texture_pack.h"

namespace layered {

void RegisterCommonOverrides() {
    // Vulkan is the primary graphics backend (PS2HOST_RENDERER still overrides for tests).
    ps2host::SessionSetting("renderer", "vulkan");

    // Fast disc loading (--virtual-time regression runs still keep console timing).
    ps2host::SetFastLoadingDefault(true);
    ps2host::SessionSetting("fast_loading", "on");

    // Compiled VU1 fast mode (--vu-exact keeps exact flags).
    ps2host::SetVuFastDefault(true);
    ps2host::SessionSetting("vu_fast", "on");

    // Built-in HD texture upscaler (4x/2x with mipmaps and AF).
    ps2host::texture_pack::SetUpscaleAvailable(true);

    // Dynamic controller button prompts (PlayStation / Xbox / Switch / KBM).
    RegisterPromptOverrides();
}

}  // namespace layered
