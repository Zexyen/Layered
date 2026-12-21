#include "purge.h"

#include "mouse_camera.h"
#include "prompts.h"
#include "ps2host/bindings.h"
#include "ps2host/memory.h"
#include "ps2host/run.h"
#include "ps2host/settings.h"

namespace layered {
namespace {

namespace b = ps2host::bindings;

struct Purge {
    const char* setting;
    int action;         // the Key Assign table's entry
    int fallback;       // its default button (a table not filled yet: outside a mission)
};
const Purge kPurges[] = {
    {"bind.keyboard.game.purge_weapon", 4, b::kTriangle},
    {"bind.keyboard.game.purge_left_arm", 7, b::kCircle},
    {"bind.keyboard.game.purge_extension", 13, b::kL3},
};
constexpr u16 kShoulders = b::Bit(b::kL2) | b::Bit(b::kR2) | b::Bit(b::kL1) | b::Bit(b::kR1);
// The game reads the pad once a step and purges on the button's press: a tap
// shorter than a step still lasts a few pad reads (one a picture, even at 144).
constexpr int kHoldReads = 6;

u32 g_key_table = 0;
int g_hold[3] = {};

u16 PadHook() {
    PromptPadHook();
    MouseCameraFrameTick();
    if (ps2host::PcMenuOpen()) {
        g_hold[0] = g_hold[1] = g_hold[2] = 0;
        return 0;
    }
    const bool focused = ps2host::WindowFocused() || ps2host::KeysScripted();
    u16 buttons = 0;
    for (int i = 0; i < 3; ++i) {
        const int vk = b::KeyByName(ps2host::Setting(kPurges[i].setting, "NONE"));
        g_hold[i] = vk && focused && ps2host::HostKeyDown(vk) ? kHoldReads : g_hold[i] > 0 ? g_hold[i] - 1 : 0;
        if (!g_hold[i]) continue;
        const u16 assigned = u16(ps2host::GuestMemory().Read(g_key_table + 2 * u32(kPurges[i].action), 2));
        const bool one = assigned && !(assigned & (assigned - 1));
        buttons |= kShoulders | (one ? assigned : b::Bit(kPurges[i].fallback));
    }
    return buttons;
}

}  // namespace

void RegisterPurgeKeys(u32 key_table) {
    g_key_table = key_table;
    g_hold[0] = g_hold[1] = g_hold[2] = 0;
    ps2host::SetPadHook(&PadHook);      // (in place of the prompts' own, which it calls)
}

}  // namespace layered
