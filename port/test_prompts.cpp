/*
 * Unit tests for Layered's dynamic controller prompts (port/prompts.cpp).
 */

#include "prompts.h"

#include <cstdio>
#include <cstdlib>
#include <vector>

#include "ps2host/bindings.h"
#include "ps2host/platform.h"

namespace {

int g_failures = 0;

void Check(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "FAIL [line %d]: %s\n", line, expr);
        ++g_failures;
    }
}

#define CHECK(expr) Check((expr), #expr, __LINE__)

ps2host::bindings::Table DefaultGameKeys() {
    using namespace ps2host::bindings;
    Table t{};
    t.physical[kSelect] = VK_BACK;
    t.physical[kStart] = VK_RETURN;
    t.physical[kUp] = VK_UP;
    t.physical[kRight] = VK_RIGHT;
    t.physical[kDown] = VK_DOWN;
    t.physical[kLeft] = VK_LEFT;
    t.physical[kL2] = '1';
    t.physical[kR2] = '3';
    t.physical[kL1] = 'Q';
    t.physical[kR1] = 'E';
    t.physical[kTriangle] = 'V';
    t.physical[kCircle] = 'C';
    t.physical[kCross] = 'X';
    t.physical[kSquare] = 'Z';
    t.physical[kL3] = 0;
    t.physical[kR3] = 0;
    return t;
}

bool RegionHasOpaquePixels(const std::vector<std::uint32_t>& px, int w, int x0, int y0, int x1, int y1) {
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            if (((px[std::size_t(y) * w + x] >> 24) & 0xFFu) >= 0x40u) return true;
        }
    }
    return false;
}

void TestModeParsing() {
    using namespace layered;
    CHECK(ParsePromptMode("auto") == PromptMode::kAuto);
    CHECK(ParsePromptMode("AUTO") == PromptMode::kAuto);
    CHECK(ParsePromptMode("playstation") == PromptMode::kPlayStation);
    CHECK(ParsePromptMode("ps2") == PromptMode::kPlayStation);
    CHECK(ParsePromptMode("dualshock") == PromptMode::kPlayStation);
    CHECK(ParsePromptMode("xbox") == PromptMode::kXbox);
    CHECK(ParsePromptMode("switch") == PromptMode::kSwitch);
    CHECK(ParsePromptMode("nintendo") == PromptMode::kSwitch);
    CHECK(ParsePromptMode("keyboard") == PromptMode::kKeyboard);
    CHECK(ParsePromptMode("kbm") == PromptMode::kKeyboard);
    CHECK(ParsePromptMode("unknown_value") == PromptMode::kAuto);
}

void TestControllerDetection() {
    using namespace layered;
    CHECK(DetectControllerStyle(ps2host::ControllerFamily::kPlayStation, "") == PromptStyle::kPlayStation);
    CHECK(DetectControllerStyle(ps2host::ControllerFamily::kXbox, "") == PromptStyle::kXbox);
    CHECK(DetectControllerStyle(ps2host::ControllerFamily::kOther, "Nintendo Switch Pro Controller") ==
          PromptStyle::kSwitch);
    CHECK(DetectControllerStyle(ps2host::ControllerFamily::kOther, "DualSense Wireless Controller") ==
          PromptStyle::kPlayStation);
    CHECK(DetectControllerStyle(ps2host::ControllerFamily::kOther, "Xbox Wireless Controller") == PromptStyle::kXbox);
    CHECK(DetectControllerStyle(ps2host::ControllerFamily::kOther, "Generic USB Gamepad") == PromptStyle::kXbox);
}

void TestStyleResolution() {
    using namespace layered;
    using ps2host::InputDevice;

    // Explicit overrides ignore device activity.
    CHECK(ResolvePromptStyle(PromptMode::kXbox, InputDevice::kKeyboard, false, PromptStyle::kPlayStation, true) ==
          PromptStyle::kXbox);
    CHECK(ResolvePromptStyle(PromptMode::kKeyboard, InputDevice::kController, true, PromptStyle::kXbox, false) ==
          PromptStyle::kKeyboard);

    // Auto switches live on input activity.
    CHECK(ResolvePromptStyle(PromptMode::kAuto, InputDevice::kKeyboard, true, PromptStyle::kXbox, true) ==
          PromptStyle::kKeyboard);
    CHECK(ResolvePromptStyle(PromptMode::kAuto, InputDevice::kController, true, PromptStyle::kXbox, true) ==
          PromptStyle::kXbox);
    CHECK(ResolvePromptStyle(PromptMode::kAuto, InputDevice::kController, true, PromptStyle::kSwitch, true) ==
          PromptStyle::kSwitch);

    // Before first input: connected controller wins, else windowed->Keyboard, headless->PlayStation.
    CHECK(ResolvePromptStyle(PromptMode::kAuto, InputDevice::kNone, true, PromptStyle::kXbox, true) ==
          PromptStyle::kXbox);
    CHECK(ResolvePromptStyle(PromptMode::kAuto, InputDevice::kNone, false, PromptStyle::kXbox, true) ==
          PromptStyle::kKeyboard);
    CHECK(ResolvePromptStyle(PromptMode::kAuto, InputDevice::kNone, false, PromptStyle::kXbox, false) ==
          PromptStyle::kPlayStation);
}

void TestAtlasRendering() {
    using namespace layered;
    const auto keys = DefaultGameKeys();

    // Large 128x128 Key Assign atlas at 2x (256x256).
    const auto xbox_large = RenderLargeButtonAtlasPixels(PromptStyle::kXbox, keys, 2);
    const auto kbm_large = RenderLargeButtonAtlasPixels(PromptStyle::kKeyboard, keys, 2);
    CHECK(xbox_large.size() == 256u * 256u);
    CHECK(kbm_large.size() == 256u * 256u);
    CHECK(xbox_large != kbm_large);
    // Verify button cells and preserved chrome regions are non-empty.
    CHECK(RegionHasOpaquePixels(xbox_large, 256, 8, 2, 56, 44));       // Circle/B
    CHECK(RegionHasOpaquePixels(xbox_large, 256, 0, 232, 128, 252));   // Bottom-left pill bar
    CHECK(RegionHasOpaquePixels(xbox_large, 256, 134, 150, 250, 250)); // Bottom-right cursor frame

    // Rebinding a key changes the Keyboard atlas pixels.
    auto rebound = keys;
    rebound.physical[ps2host::bindings::kCross] = 'F';
    const auto kbm_large_rebound = RenderLargeButtonAtlasPixels(PromptStyle::kKeyboard, rebound, 2);
    CHECK(kbm_large_rebound != kbm_large);

    // Menu chrome composite preserves pixels outside the button strip and replaces pixels inside it.
    std::vector<std::uint32_t> base(256u * 256u, 0x80112233u);
    const auto comp_xbox = CompositeMenuChromeAtlas(base, PromptStyle::kXbox, keys, 2);
    const auto comp_kbm = CompositeMenuChromeAtlas(base, PromptStyle::kKeyboard, keys, 2);
    CHECK(comp_xbox.size() == 512u * 512u);
    CHECK(comp_xbox != comp_kbm);
    // Corner pixel (0,0) is outside the button strip (x=64..224, y=75..93) and must stay 0x80112233.
    CHECK(comp_xbox[0] == 0x80112233u);
    CHECK(comp_kbm[0] == 0x80112233u);
    // Inside the button strip (Circle at x=64..80, y=76..92 -> scaled x=128..160, y=152..184) must have art.
    CHECK(RegionHasOpaquePixels(comp_xbox, 512, 128, 152, 160, 184));
    CHECK(RegionHasOpaquePixels(comp_kbm, 512, 128, 152, 160, 184));
}

}  // namespace

int main() {
    TestModeParsing();
    TestControllerDetection();
    TestStyleResolution();
    TestAtlasRendering();
    if (g_failures == 0) {
        std::printf("layered_prompts_tests: ALL PASSED\n");
        return 0;
    }
    std::fprintf(stderr, "layered_prompts_tests: %d FAILED\n", g_failures);
    return 1;
}
