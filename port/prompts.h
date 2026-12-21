/*
 * Layered: Dynamic platform button prompts (PlayStation, Xbox, Nintendo Switch,
 * and live-rebindable Keyboard keycaps) for Armored Core 3 (SLUS-20435) and
 * Silent Line: Armored Core (SLUS-20644).
 *
 * Both titles share the exact same two PSMT8 button prompt textures:
 *  1. Key Assign / large button icon atlas (128x128):
 *       df406aed23f1e190-a7f0b9a233259ebc-00001dd3
 *     Replaced procedurally via ps2host::texture_pack::SetOverride with 4x
 *     (512x512) art drawn through ps2host::prompt_art.
 *  2. Menu chrome & header bar button strip (256x256):
 *       cc95c7ca3d7eec81-*-00002213 (default CLUT 227f7e6beba1984e)
 *     Captured live from GS VRAM on first draw (for any menu color theme CLUT)
 *     so all original game chrome stays intact while only the 10-icon button
 *     strip (x=64..224, y=75..92) is replaced with crisp 4x procedural icons.
 */

#ifndef LAYERED_PROMPTS_H
#define LAYERED_PROMPTS_H

#include <cstdint>
#include <string>
#include <vector>

#include "ps2host/bindings.h"
#include "ps2host/run.h"

namespace layered {

/* Resolved visual button prompt style currently shown on the UI. */
enum class PromptStyle : u8 {
    kPlayStation = 0,
    kXbox = 1,
    kSwitch = 2,
    kKeyboard = 3,
};

/* User-configured "button_prompts" setting value. */
enum class PromptMode : u8 {
    kAuto = 0,
    kPlayStation = 1,
    kXbox = 2,
    kSwitch = 3,
    kKeyboard = 4,
};

/* PCSX2 texture pack hash of the shared 128x128 Key Assign / large button atlas. */
constexpr const char* kLargeButtonAtlasName = "df406aed23f1e190-a7f0b9a233259ebc-00001dd3";

/* Texture memory hash of the shared 256x256 menu chrome + header button strip. */
constexpr std::uint64_t kMenuChromeTextureHash = 0xcc95c7ca3d7eec81ULL;

/* Texture memory hashes of the shared 256x256 PSMT4 UI/font atlases cleaned up
   when built-in HD texture upscaling is active (no user texture pack). */
constexpr std::uint64_t kMenuFontTextureHash = 0x344246b9d5b735c2ULL;
constexpr std::uint64_t kAc3GlowTextureHash = 0xa0d0943a0ba42210ULL;

/* Parses the "button_prompts" setting string ("auto", "playstation", "xbox",
   "switch", "keyboard"). Unrecognized values fall back to kAuto. */
PromptMode ParsePromptMode(const std::string& value);
const char* PromptModeSettingValue(PromptMode mode);

/* Maps an SDL controller family and product name to PlayStation, Xbox, or
   Nintendo Switch prompt art. Generic unknown PC pads default to Xbox. */
PromptStyle DetectControllerStyle(ps2host::ControllerFamily family, const std::string& name);

/* Resolves which prompt style should be displayed given the setting mode,
   last active input device, connected/active controller style, and whether an
   interactive game window is open. Headless/scripted runs with no window and
   no user input stay on PlayStation so regression captures remain unchanged. */
PromptStyle ResolvePromptStyle(PromptMode mode, ps2host::InputDevice last_device, bool has_controller,
                               PromptStyle controller_style, bool window_open);

/* Renders the 128x128 Key Assign / large button atlas at `scale`x resolution
   (default 4x = 512x512 RGBA8, GS alpha 0x80 = opaque) for the given platform
   style and current keyboard bindings. */
std::vector<std::uint32_t> RenderLargeButtonAtlasPixels(PromptStyle style, const ps2host::bindings::Table& keys,
                                                        int scale = 4);

/* Renders the 160x18 menu header button strip (10 icons at x=64..224, y=75..93
   in the 256x256 menu chrome texture) at `scale`x resolution (RGBA8, GS alpha). */
std::vector<std::uint32_t> RenderMenuButtonStripPixels(PromptStyle style, const ps2host::bindings::Table& keys,
                                                       int scale = 4);

/* Composites the procedural menu button strip onto a 256x256 base chrome image
   upscaled to `256*scale` x `256*scale` RGBA8 (GS alpha 0x80 = opaque). */
std::vector<std::uint32_t> CompositeMenuChromeAtlas(const std::vector<std::uint32_t>& base_256x256, PromptStyle style,
                                                    const ps2host::bindings::Table& keys, int scale = 4);

/* Clean cell-clamped upscalers for the shared 256x256 PSMT4 menu font and AC3
   selection glow atlases (GS alpha 0x80 = opaque). */
std::vector<std::uint32_t> UpscaleMenuFontAtlas(const std::vector<std::uint32_t>& base_256x256, int scale = 4);
std::vector<std::uint32_t> UpscaleAc3GlowAtlas(const std::vector<std::uint32_t>& base_256x256, int scale = 4);

/* Called from settings_panel.cpp, launcher.cpp, and the pad/controller hooks
   when the user interacts via keyboard/mouse or a controller, rebinds keys,
   or changes the button_prompts setting. */
void NotifyKeyboardMouseActivity();
void NotifyControllerActivity(const ps2host::HostPadState& pad);
void NotifyMenuKeysChanged(const ps2host::bindings::Table& keys);
void NotifyPromptSettingChanged();

/* Resolves the active visual button prompt style from the "button_prompts"
   setting, recent input device activity, and connected controllers. Safe to
   call from the native launcher, in-game F9 settings panel, and in-game hooks. */
PromptStyle CurrentPromptStyle();

/* Updates the active button atlas overrides if the effective prompt style or
   keyboard bindings changed. Safe to call once per frame. */
void UpdateButtonPrompts(const ps2host::bindings::Table& keys);

/* The per-frame pad hook RegisterPromptOverrides installs (SetPadHook; it presses
   nothing): a later SetPadHook calls it on (purge.cpp's). */
u16 PromptPadHook();

/* Registers the BUTTON PROMPTS setting option and per-frame prompt hooks. */
void RegisterPromptOverrides();

}  // namespace layered

#endif  /* LAYERED_PROMPTS_H */
