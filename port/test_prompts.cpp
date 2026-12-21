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

void TestHdUiAtlasCleanup() {
    using namespace layered;
    const auto keys = DefaultGameKeys();
    constexpr int kS = 4;
    constexpr int kW = 256 * kS;

    // 1. Menu font atlas: opaque green margin stripped and cell seams isolated.
    std::vector<std::uint32_t> font(256u * 256u, 0x00000000u);
    const std::uint32_t kGreen = 0x80385A0Bu;  // RGBA(11, 90, 56, 128)
    const std::uint32_t kWhite = 0x80FFFFFFu;
    const std::uint32_t kGray = 0x80808080u;
    // Row 127 painted green right above row 128 white glyph.
    for (int x = 0; x < 256; ++x) font[127u * 256u + x] = kGreen;
    font[128u * 256u + 12u] = kWhite;
    // Adjacent 12x12 glyph cell neighbor across x=11|12 and x=23|24 at y=128.
    font[128u * 256u + 11u] = kGray;
    // Adjacent 16x12 glyph cell across x=15|16 at y=80.
    font[80u * 256u + 15u] = kWhite;
    font[80u * 256u + 16u] = kGray;
    const auto up_font = UpscaleMenuFontAtlas(font, kS);
    CHECK(up_font.size() == std::size_t(kW) * kW);
    // Green stripped at y=127.
    for (int y = 127 * kS; y < 128 * kS; ++y) {
        const std::uint32_t px = up_font[std::size_t(y) * kW + 12 * kS];
        CHECK(((px >> 24) & 0xFFu) == 0u);
    }
    // Zero green/gray bleed into y=128, x=12.
    const std::uint32_t f128 = up_font[std::size_t(128 * kS) * kW + 12 * kS];
    CHECK((f128 & 0xFFu) == 0xFFu && ((f128 >> 8) & 0xFFu) == 0xFFu && ((f128 >> 16) & 0xFFu) == 0xFFu);
    // Zero cross-cell bleed across x=15|16 in 16x12 row (y=80..127).
    CHECK(up_font[std::size_t(80 * kS) * kW + 15 * kS + 3] == kWhite);
    CHECK(up_font[std::size_t(80 * kS) * kW + 16 * kS] == kGray);

    // 2. Menu chrome atlas: zero bleed across y=51|52, x=47|48 (y=64), y=107|108 (x=60), and x=63|64 (y>=160).
    std::vector<std::uint32_t> chrome(256u * 256u, 0x80000000u);
    for (int x = 0; x < 256; ++x) {
        chrome[51u * 256u + x] = 0x800080FFu;  // orange
        chrome[52u * 256u + x] = 0x80FF0000u;  // blue
    }
    for (int y = 52; y < 76; ++y) {
        chrome[std::size_t(y) * 256u + 47u] = 0x800757ADu;  // orange bevel
        chrome[std::size_t(y) * 256u + 48u] = 0x80000000u;  // blue arrow glow background
    }
    for (int x = 48; x < 80; ++x) {
        chrome[107u * 256u + x] = 0x80626262u;  // OK/CANCEL row
        chrome[108u * 256u + x] = 0x80DDDDDDu;  // gray bar
    }
    for (int y = 160; y < 256; ++y) {
        chrome[std::size_t(y) * 256u + 63u] = 0x8000FF00u;
        chrome[std::size_t(y) * 256u + 64u] = 0x80FFFFFFu;
    }
    const auto up_chrome = CompositeMenuChromeAtlas(chrome, PromptStyle::kXbox, keys, kS);
    CHECK(up_chrome[std::size_t(51 * kS + 3) * kW + 10 * kS] == 0x800080FFu);
    CHECK(up_chrome[std::size_t(52 * kS) * kW + 10 * kS] == 0x80FF0000u);
    CHECK(up_chrome[std::size_t(64 * kS) * kW + 47 * kS + 3] == 0x800757ADu);
    CHECK(up_chrome[std::size_t(64 * kS) * kW + 48 * kS] == 0x80000000u);
    CHECK(up_chrome[std::size_t(107 * kS + 3) * kW + 60 * kS] == 0x80626262u);
    CHECK(up_chrome[std::size_t(108 * kS) * kW + 60 * kS] == 0x80DDDDDDu);
    CHECK(up_chrome[std::size_t(200 * kS) * kW + 63 * kS + 3] == 0x8000FF00u);
    CHECK(up_chrome[std::size_t(200 * kS) * kW + 64 * kS] == 0x80FFFFFFu);

    // 3. AC3 glow atlas: zero wrap from x=0 to x=255 and zero bleed across x=95|96.
    std::vector<std::uint32_t> glow(256u * 256u, 0x80102030u);
    for (int y = 0; y < 256; ++y) {
        glow[std::size_t(y) * 256u + 0u] = 0x80FFFFFFu;
        glow[std::size_t(y) * 256u + 95u] = 0x800000FFu;
        glow[std::size_t(y) * 256u + 96u] = 0x80FF0000u;
        glow[std::size_t(y) * 256u + 255u] = 0x80000000u;
    }
    const auto up_glow = UpscaleAc3GlowAtlas(glow, kS);
    CHECK(up_glow[std::size_t(100 * kS) * kW + 255 * kS + 3] == 0x80000000u);
    CHECK(up_glow[std::size_t(100 * kS) * kW + 0] == 0x80FFFFFFu);
    CHECK(up_glow[std::size_t(100 * kS) * kW + 95 * kS + 3] == 0x800000FFu);
    CHECK(up_glow[std::size_t(100 * kS) * kW + 96 * kS] == 0x80FF0000u);
}

}  // namespace

int main() {
    TestModeParsing();
    TestControllerDetection();
    TestStyleResolution();
    TestAtlasRendering();
    TestHdUiAtlasCleanup();
    if (g_failures == 0) {
        std::printf("layered_prompts_tests: ALL PASSED\n");
        return 0;
    }
    std::fprintf(stderr, "layered_prompts_tests: %d FAILED\n", g_failures);
    return 1;
}
