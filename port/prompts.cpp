/*
 * Layered: Dynamic platform button prompts (PlayStation, Xbox, Nintendo Switch,
 * and live-rebindable Keyboard keycaps) for Armored Core 3 (SLUS-20435) and
 * Silent Line: Armored Core (SLUS-20644).
 *
 * Texture 1: df406aed23f1e190-a7f0b9a233259ebc-00001dd3 (128x128 PSMT8)
 *   Shared byte-for-byte between AC3 and Silent Line (Key Assign & large prompts).
 *   Layout (4x4 grid of 32x24 cells, plus chrome at bottom):
 *     Row 0 (y= 0..24): [0] Circle, [1] Cross, [2] Square, [3] Triangle
 *     Row 1 (y=24..48): [0] Up,     [1] Down,  [2] Left,   [3] Right
 *     Row 2 (y=48..72): [0] L1,     [1] L2,    [2] R1,     [3] R2
 *     Row 3 (y=72..96): [0] L3,     [1] R3
 *     Bottom-left  (0,116)-(64,126): horizontal divider pill
 *     Bottom-right (67,75)-(125,125): rounded highlight cursor frame
 *
 * Texture 2: cc95c7ca3d7eec81-*-00002213 (256x256 PSMT8, default CLUT 227f7e6beba1984e)
 *   Shared byte-for-byte between AC3 and Silent Line (menu header bar icons + UI chrome).
 *   Button strip at y=75..93, x=64..224 (10 cells of 16x16 at y=76..92):
 *     [0]  64.. 80: Circle    [5] 144..160: L2
 *     [1]  80.. 96: Cross     [6] 160..176: R1
 *     [2]  96..112: Triangle  [7] 176..192: R2
 *     [3] 112..128: Square    [8] 192..208: Select
 *     [4] 128..144: L1        [9] 208..224: Start
 */

#include "prompts.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "ps2host/bindings.h"
#include "ps2host/gs.h"
#include "ps2host/platform.h"
#include "ps2host/prompt_art.h"
#include "ps2host/run.h"
#include "ps2host/settings.h"
#include "ps2host/texture_pack.h"

namespace layered {
namespace {

namespace art = ps2host::prompt_art;

constexpr int kLargeAtlasSize = 128;
constexpr int kLargeAtlasScale = 4;  // 512x512 RGBA8 with mipmaps

constexpr int kChromeSize = 256;
constexpr int kChromeScale = 4;      // 1024x1024 RGBA8 with mipmaps
constexpr int kStripX0 = 64;
constexpr int kStripY0 = 75;
constexpr int kStripW = 160;         // 10 cells * 16 texels (x=64..224)
constexpr int kStripH = 18;          // y=75..93 (icons live in y=76..92)

// Palette matching AC3 / Silent Line's dark metallic sci-fi UI chrome.
constexpr art::Colour kDiscRimXbox{134, 140, 148};
constexpr art::Colour kDiscFaceDark{36, 40, 46};
constexpr art::Colour kDiscRimSwitch{196, 202, 212};
constexpr art::Colour kDiscFaceSwitch{40, 44, 52};

constexpr art::Colour kXboxGreen{92, 224, 96};
constexpr art::Colour kXboxRed{248, 92, 92};
constexpr art::Colour kXboxYellow{248, 214, 72};
constexpr art::Colour kXboxBlue{88, 170, 255};

constexpr art::Colour kSwitchText{250, 252, 255};

constexpr art::Colour kBadgeRim{172, 180, 190};
constexpr art::Colour kBadgeFace{44, 48, 56};
constexpr art::Colour kTriggerRim{188, 196, 208};
constexpr art::Colour kTriggerFace{36, 40, 48};
constexpr art::Colour kBadgeText{246, 248, 252};

constexpr art::Colour kKeyOuter{174, 182, 194};
constexpr art::Colour kKeyLip{92, 98, 110};
constexpr art::Colour kKeyFaceDark{38, 42, 50};
constexpr art::Colour kKeyLegend{250, 252, 255};

constexpr art::Colour kArrowOuter{168, 174, 184};
constexpr art::Colour kArrowInner{76, 80, 88};
constexpr art::Colour kArrowHighlight{212, 218, 226};

constexpr art::Colour kChromeOuter{156, 162, 170};
constexpr art::Colour kChromeInner{88, 92, 98};

// Runtime state tracking active input device & cached prompt images.
bool g_initialized = false;
PromptStyle g_applied_style = PromptStyle::kPlayStation;
ps2host::bindings::Table g_applied_keys{};
bool g_applied_has_keys = false;

bool g_has_active_controller_style = false;
PromptStyle g_active_controller_style = PromptStyle::kXbox;
ps2host::InputDevice g_override_device = ps2host::InputDevice::kNone;
u64 g_override_device_frame = 0;

std::shared_ptr<const ps2host::texture_pack::Image> g_large_xbox_image;
std::shared_ptr<const ps2host::texture_pack::Image> g_large_switch_image;
std::shared_ptr<const ps2host::texture_pack::Image> g_large_keyboard_image;
ps2host::bindings::Table g_large_keyboard_keys{};
bool g_large_keyboard_valid = false;

struct CapturedChrome {
    std::vector<std::uint32_t> base_256x256;
    std::shared_ptr<const ps2host::texture_pack::Image> xbox_image;
    std::shared_ptr<const ps2host::texture_pack::Image> switch_image;
    std::shared_ptr<const ps2host::texture_pack::Image> keyboard_image;
    ps2host::bindings::Table keyboard_keys{};
    bool keyboard_valid = false;
};
std::unordered_map<std::string, CapturedChrome> g_captured_chrome;

// Fast skip cache for GS draw hook so NameOf is only called when a 256x256 PSMT8
// texture's upload/CLUT generation changes.
struct TexCheckKey {
    u64 tex0_masked = 0;
    u64 uploads = 0;
    u64 clut_loads = 0;
    bool operator==(const TexCheckKey& o) const {
        return tex0_masked == o.tex0_masked && uploads == o.uploads && clut_loads == o.clut_loads;
    }
};
TexCheckKey g_last_checked{};
bool g_gs_hook_installed = false;

bool g_force_refresh = false;

std::string ToLowerAscii(const std::string& s) {
    std::string out = s;
    for (char& ch : out) ch = char(std::tolower(static_cast<unsigned char>(ch)));
    return out;
}

bool ContainsAny(const std::string& haystack, std::initializer_list<const char*> needles) {
    for (const char* n : needles) {
        if (haystack.find(n) != std::string::npos) return true;
    }
    return false;
}

void DrawCircleDisc(art::Canvas& c, const art::Box& cell, art::Colour rim, art::Colour face, float rim_thick = 0.85f) {
    const float cx = cell.Cx();
    const float cy = cell.Cy();
    const float r = std::min(cell.W(), cell.H()) * 0.5f;
    c.Shape(cell.x0, cell.y0, cell.x1, cell.y1, rim,
            [&](float x, float y) { return std::hypot(x - cx, y - cy) - r; });
    const float inner = std::max(1.0f, r - rim_thick);
    c.Shape(cell.x0, cell.y0, cell.x1, cell.y1, face,
            [&](float x, float y) { return std::hypot(x - cx, y - cy) - inner; });
}

void DrawShoulderBadge(art::Canvas& c, const art::Box& cell, const char* label, bool trigger) {
    const float h = cell.H();
    const float pad_x = h * (trigger ? 0.02f : 0.01f);
    const float pad_y = h * (trigger ? 0.03f : 0.09f);
    const float x0 = cell.x0 + pad_x;
    const float x1 = cell.x1 - pad_x;
    const float y0 = cell.y0 + pad_y;
    const float y1 = cell.y1 - pad_y;
    const float rad = std::min(x1 - x0, y1 - y0) * (trigger ? 0.16f : 0.19f);
    const float rim_w = std::max(0.75f, h * 0.055f);
    const art::Colour rim = trigger ? kTriggerRim : kBadgeRim;
    const art::Colour face = trigger ? kTriggerFace : kBadgeFace;
    c.RoundedBox(x0, y0, x1, y1, rad, rim);
    c.RoundedBox(x0 + rim_w, y0 + rim_w, x1 - rim_w, y1 - rim_w, std::max(0.6f, rad - rim_w * 0.9f), face);
    const float inset = rim_w * 1.45f;
    const float stroke = std::max(0.85f, h * 0.062f);
    art::Text(c, label, x0 + inset, y0 + inset, x1 - inset, y1 - inset, kBadgeText, 0.74f, stroke);
}

void DrawDirectionArrow(art::Canvas& c, const art::Box& cell, int way) {
    const art::Box outer = cell.Square(0.92f);
    const art::Box inner = cell.Square(0.68f);
    art::ArrowMark(c, outer, way, kArrowOuter);
    art::ArrowMark(c, inner, way, kArrowInner);
    const art::Box core = cell.Square(0.44f);
    art::ArrowMark(c, core, way, kArrowHighlight);
}

void DrawKeycapBox(art::Canvas& c, const art::Box& cell, int vk) {
    const float h = cell.H();
    const float margin = std::max(0.1f, h * 0.012f);
    const float x0 = cell.x0 + margin;
    const float y0 = cell.y0 + margin;
    const float x1 = cell.x1 - margin;
    const float y1 = cell.y1 - margin;
    const float rad = std::min(x1 - x0, y1 - y0) * 0.16f;
    const float lip = std::max(0.75f, h * 0.065f);
    const float rim = std::max(0.70f, h * 0.055f);

    // 3D beveled keycap: bright top/side rim, darker bottom lip, dark face.
    c.RoundedBox(x0, y0, x1, y1, rad, kKeyLip);
    c.RoundedBox(x0, y0, x1, y1 - lip, std::max(0.8f, rad * 0.92f), kKeyOuter);
    c.RoundedBox(x0 + rim, y0 + rim * 0.92f, x1 - rim, y1 - lip - rim, std::max(0.6f, rad - rim), kKeyFaceDark);

    const art::Box legend{x0 + rim * 1.6f, y0 + rim * 1.45f, x1 - rim * 1.6f, y1 - lip - rim * 1.55f};
    const float stroke = std::max(0.95f, h * 0.068f);

    if (vk == 0) {
        art::Text(c, "-", legend.x0, legend.y0, legend.x1, legend.y1, kKeyLegend, 0.70f, stroke);
        return;
    }
    if (vk == VK_BACK) {
        const float pad = legend.W() * 0.10f;
        const art::Box inset{legend.x0 + pad, legend.y0 + pad * 0.8f, legend.x1 - pad, legend.y1 - pad * 0.8f};
        art::BackspaceMark(c, inset, kKeyLegend, stroke);
        return;
    }
    if (vk == VK_ESCAPE) {
        art::Text(c, "ESC", legend.x0, legend.y0, legend.x1, legend.y1, kKeyLegend, 0.68f, stroke * 0.92f);
        return;
    }
    if (vk == VK_TAB) {
        art::Text(c, "TAB", legend.x0, legend.y0, legend.x1, legend.y1, kKeyLegend, 0.68f, stroke * 0.92f);
        return;
    }

    art::KeyCap(c, legend, vk, art::Tint::kKey, stroke);
}

// ------------------------------------------------------------------ Atlas 1: 128x128 Key Assign / large icons

void DrawLargeAtlasChrome(art::Canvas& c) {
    // Bottom-left horizontal pill bar: (0, 116)..(64, 126).
    c.RoundedBox(0.5f, 116.5f, 63.5f, 125.5f, 4.5f, kChromeOuter);
    c.RoundedBox(2.0f, 118.0f, 62.0f, 124.0f, 3.0f, kChromeInner);

    // Bottom-right rounded highlight cursor frame: (67, 75)..(125, 125).
    c.RoundedOutline(68.0f, 76.0f, 124.0f, 124.0f, 11.0f, 3.6f, kChromeInner);
    c.RoundedOutline(69.2f, 77.2f, 122.8f, 122.8f, 9.8f, 1.8f, kChromeOuter);
}

art::Box LargeFaceBox(int col) {
    const float x0 = float(col * 32) + 4.5f;
    return {x0, 0.5f, x0 + 23.0f, 22.5f};
}

art::Box LargeDirBox(int col) {
    const float x0 = float(col * 32) + 5.0f;
    return {x0, 25.0f, x0 + 22.0f, 47.0f};
}

art::Box LargeShoulderBox(int col) {
    const float x0 = float(col * 32) + 1.5f;
    return {x0, 50.0f, x0 + 29.0f, 70.0f};
}

art::Box LargeStickBox(int col) {
    const float x0 = float(col * 32) + 4.5f;
    return {x0, 72.5f, x0 + 23.0f, 95.5f};
}

void DrawLargePlayStationAtlas(art::Canvas& c) {
    // Row 0: Circle, Cross, Square, Triangle.
    const int faces[4] = {art::kCircle, art::kCross, art::kSquare, art::kTriangle};
    for (int col = 0; col < 4; ++col) {
        const art::Box cell = LargeFaceBox(col);
        DrawCircleDisc(c, cell, kDiscRimXbox, kDiscFaceDark, 1.2f);
        const art::Box inner{cell.x0 + 3.5f, cell.y0 + 3.5f, cell.x1 - 3.5f, cell.y1 - 3.5f};
        art::Button(c, inner, faces[col], ps2host::bindings::Style::kPlayStation, art::Tint::kOwn, 1.6f);
    }
    // Row 1: Up, Down, Left, Right.
    const int ways[4] = {0, 2, 3, 1};
    for (int col = 0; col < 4; ++col) DrawDirectionArrow(c, LargeDirBox(col), ways[col]);
    // Row 2: L1, L2, R1, R2.
    DrawShoulderBadge(c, LargeShoulderBox(0), "L1", false);
    DrawShoulderBadge(c, LargeShoulderBox(1), "L2", true);
    DrawShoulderBadge(c, LargeShoulderBox(2), "R1", false);
    DrawShoulderBadge(c, LargeShoulderBox(3), "R2", true);
    // Row 3: L3, R3.
    for (int col = 0; col < 2; ++col) {
        const art::Box cell = LargeStickBox(col);
        DrawCircleDisc(c, cell, kBadgeRim, kDiscFaceDark, 1.2f);
        art::Text(c, col == 0 ? "L3" : "R3", cell.x0 + 3.0f, cell.y0 + 3.0f, cell.x1 - 3.0f, cell.y1 - 3.0f,
                  kBadgeText, 0.72f, 1.35f);
    }
    DrawLargeAtlasChrome(c);
}

void DrawLargeXboxAtlas(art::Canvas& c) {
    // Row 0: Circle->B, Cross->A, Square->X, Triangle->Y.
    struct Face {
        const char* label;
        art::Colour colour;
    };
    const Face faces[4] = {
        {"B", kXboxRed},
        {"A", kXboxGreen},
        {"X", kXboxBlue},
        {"Y", kXboxYellow},
    };
    for (int col = 0; col < 4; ++col) {
        const art::Box cell = LargeFaceBox(col);
        DrawCircleDisc(c, cell, kDiscRimXbox, kDiscFaceDark, 1.2f);
        const art::Box inner{cell.x0 + 3.0f, cell.y0 + 3.0f, cell.x1 - 3.0f, cell.y1 - 3.0f};
        art::Text(c, faces[col].label, inner.x0, inner.y0, inner.x1, inner.y1, faces[col].colour, 0.80f, 1.55f);
    }
    // Row 1: Up, Down, Left, Right.
    const int ways[4] = {0, 2, 3, 1};
    for (int col = 0; col < 4; ++col) DrawDirectionArrow(c, LargeDirBox(col), ways[col]);
    // Row 2: L1->LB, L2->LT, R1->RB, R2->RT.
    DrawShoulderBadge(c, LargeShoulderBox(0), "LB", false);
    DrawShoulderBadge(c, LargeShoulderBox(1), "LT", true);
    DrawShoulderBadge(c, LargeShoulderBox(2), "RB", false);
    DrawShoulderBadge(c, LargeShoulderBox(3), "RT", true);
    // Row 3: L3->LS, R3->RS.
    for (int col = 0; col < 2; ++col) {
        const art::Box cell = LargeStickBox(col);
        DrawCircleDisc(c, cell, kBadgeRim, kDiscFaceDark, 1.2f);
        art::Text(c, col == 0 ? "LS" : "RS", cell.x0 + 3.0f, cell.y0 + 3.0f, cell.x1 - 3.0f, cell.y1 - 3.0f,
                  kBadgeText, 0.72f, 1.35f);
    }
    DrawLargeAtlasChrome(c);
}

void DrawLargeSwitchAtlas(art::Canvas& c) {
    // Row 0: SDL positional mapping -> Circle(East)=A, Cross(South)=B,
    // Square(West)=Y, Triangle(North)=X.
    const char* const faces[4] = {"A", "B", "Y", "X"};
    for (int col = 0; col < 4; ++col) {
        const art::Box cell = LargeFaceBox(col);
        DrawCircleDisc(c, cell, kDiscRimSwitch, kDiscFaceSwitch, 1.2f);
        const art::Box inner{cell.x0 + 3.0f, cell.y0 + 3.0f, cell.x1 - 3.0f, cell.y1 - 3.0f};
        art::Text(c, faces[col], inner.x0, inner.y0, inner.x1, inner.y1, kSwitchText, 0.80f, 1.55f);
    }
    // Row 1: Up, Down, Left, Right.
    const int ways[4] = {0, 2, 3, 1};
    for (int col = 0; col < 4; ++col) DrawDirectionArrow(c, LargeDirBox(col), ways[col]);
    // Row 2: L1->L, L2->ZL, R1->R, R2->ZR.
    DrawShoulderBadge(c, LargeShoulderBox(0), "L", false);
    DrawShoulderBadge(c, LargeShoulderBox(1), "ZL", true);
    DrawShoulderBadge(c, LargeShoulderBox(2), "R", false);
    DrawShoulderBadge(c, LargeShoulderBox(3), "ZR", true);
    // Row 3: L3->LS, R3->RS.
    for (int col = 0; col < 2; ++col) {
        const art::Box cell = LargeStickBox(col);
        DrawCircleDisc(c, cell, kDiscRimSwitch, kDiscFaceSwitch, 1.2f);
        art::Text(c, col == 0 ? "LS" : "RS", cell.x0 + 3.0f, cell.y0 + 3.0f, cell.x1 - 3.0f, cell.y1 - 3.0f,
                  kSwitchText, 0.72f, 1.35f);
    }
    DrawLargeAtlasChrome(c);
}

void DrawLargeKeyboardAtlas(art::Canvas& c, const ps2host::bindings::Table& keys) {
    using namespace ps2host::bindings;
    // Row 0: Circle, Cross, Square, Triangle.
    const int row0[4] = {kCircle, kCross, kSquare, kTriangle};
    for (int col = 0; col < 4; ++col) {
        const float x0 = float(col * 32) + 2.5f;
        DrawKeycapBox(c, {x0, 1.0f, x0 + 27.0f, 22.0f}, keys.physical[row0[col]]);
    }
    // Row 1: Up, Down, Left, Right.
    const int row1[4] = {kUp, kDown, kLeft, kRight};
    for (int col = 0; col < 4; ++col) {
        const float x0 = float(col * 32) + 2.5f;
        DrawKeycapBox(c, {x0, 25.5f, x0 + 27.0f, 46.5f}, keys.physical[row1[col]]);
    }
    // Row 2: L1, L2, R1, R2.
    const int row2[4] = {kL1, kL2, kR1, kR2};
    for (int col = 0; col < 4; ++col) {
        const float x0 = float(col * 32) + 2.5f;
        DrawKeycapBox(c, {x0, 50.0f, x0 + 27.0f, 70.0f}, keys.physical[row2[col]]);
    }
    // Row 3: L3, R3.
    const int row3[2] = {kL3, kR3};
    for (int col = 0; col < 2; ++col) {
        const float x0 = float(col * 32) + 2.5f;
        DrawKeycapBox(c, {x0, 73.5f, x0 + 27.0f, 94.5f}, keys.physical[row3[col]]);
    }
    DrawLargeAtlasChrome(c);
}

// ------------------------------------------------------------------ Atlas 2: 160x18 Menu header button strip

art::Box StripCellBox(int index, float pad = 0.75f) {
    // Strip canvas covers (x=64..224, y=75..93), so icon box y=76..92 is y=1..17.
    const float x0 = float(index * 16) + pad;
    const float y0 = 1.0f + pad;
    return {x0, y0, x0 + 16.0f - 2.0f * pad, y0 + 16.0f - 2.0f * pad};
}

void DrawStripPlayStation(art::Canvas& c) {
    // Order: Circle, Cross, Triangle, Square, L1, L2, R1, R2, Select, Start.
    const int faces[4] = {art::kCircle, art::kCross, art::kTriangle, art::kSquare};
    for (int i = 0; i < 4; ++i) {
        const art::Box cell = StripCellBox(i);
        DrawCircleDisc(c, cell, kDiscRimXbox, kDiscFaceDark);
        const art::Box inner{cell.x0 + 2.4f, cell.y0 + 2.4f, cell.x1 - 2.4f, cell.y1 - 2.4f};
        art::Button(c, inner, faces[i], ps2host::bindings::Style::kPlayStation, art::Tint::kOwn, 1.25f);
    }
    DrawShoulderBadge(c, StripCellBox(4), "L1", false);
    DrawShoulderBadge(c, StripCellBox(5), "L2", true);
    DrawShoulderBadge(c, StripCellBox(6), "R1", false);
    DrawShoulderBadge(c, StripCellBox(7), "R2", true);
    art::SelectMark(c, StripCellBox(8, 1.2f), kBadgeRim, 1.1f, true);
    art::StartMark(c, StripCellBox(9, 1.2f), kBadgeRim, 1.1f, true);
}

void DrawStripXbox(art::Canvas& c) {
    // Order: Circle->B, Cross->A, Triangle->Y, Square->X, LB, LT, RB, RT, View, Menu.
    struct Face {
        const char* label;
        art::Colour colour;
    };
    const Face faces[4] = {
        {"B", kXboxRed},
        {"A", kXboxGreen},
        {"Y", kXboxYellow},
        {"X", kXboxBlue},
    };
    for (int i = 0; i < 4; ++i) {
        const art::Box cell = StripCellBox(i);
        DrawCircleDisc(c, cell, kDiscRimXbox, kDiscFaceDark);
        const art::Box inner{cell.x0 + 2.0f, cell.y0 + 2.1f, cell.x1 - 2.0f, cell.y1 - 1.9f};
        art::Text(c, faces[i].label, inner.x0, inner.y0, inner.x1, inner.y1, faces[i].colour, 0.82f, 1.12f);
    }
    DrawShoulderBadge(c, StripCellBox(4), "LB", false);
    DrawShoulderBadge(c, StripCellBox(5), "LT", true);
    DrawShoulderBadge(c, StripCellBox(6), "RB", false);
    DrawShoulderBadge(c, StripCellBox(7), "RT", true);

    const art::Box view_cell = StripCellBox(8);
    DrawCircleDisc(c, view_cell, kBadgeRim, kDiscFaceDark);
    art::ViewMark(c, {view_cell.x0 + 2.3f, view_cell.y0 + 2.3f, view_cell.x1 - 2.3f, view_cell.y1 - 2.3f}, kBadgeText,
                  0.95f);

    const art::Box menu_cell = StripCellBox(9);
    DrawCircleDisc(c, menu_cell, kBadgeRim, kDiscFaceDark);
    art::MenuMark(c, {menu_cell.x0 + 2.5f, menu_cell.y0 + 2.5f, menu_cell.x1 - 2.5f, menu_cell.y1 - 2.5f}, kBadgeText,
                  0.95f);
}

void DrawStripSwitch(art::Canvas& c) {
    // Order: Circle->A, Cross->B, Triangle->X, Square->Y, L, ZL, R, ZR, -, +.
    const char* const faces[4] = {"A", "B", "X", "Y"};
    for (int i = 0; i < 4; ++i) {
        const art::Box cell = StripCellBox(i);
        DrawCircleDisc(c, cell, kDiscRimSwitch, kDiscFaceSwitch);
        const art::Box inner{cell.x0 + 2.0f, cell.y0 + 2.1f, cell.x1 - 2.0f, cell.y1 - 1.9f};
        art::Text(c, faces[i], inner.x0, inner.y0, inner.x1, inner.y1, kSwitchText, 0.82f, 1.12f);
    }
    DrawShoulderBadge(c, StripCellBox(4), "L", false);
    DrawShoulderBadge(c, StripCellBox(5), "ZL", true);
    DrawShoulderBadge(c, StripCellBox(6), "R", false);
    DrawShoulderBadge(c, StripCellBox(7), "ZR", true);

    const art::Box minus_cell = StripCellBox(8);
    DrawCircleDisc(c, minus_cell, kDiscRimSwitch, kDiscFaceSwitch);
    art::Text(c, "-", minus_cell.x0 + 2.5f, minus_cell.y0 + 2.5f, minus_cell.x1 - 2.5f, minus_cell.y1 - 2.5f,
              kSwitchText, 0.78f, 1.2f);

    const art::Box plus_cell = StripCellBox(9);
    DrawCircleDisc(c, plus_cell, kDiscRimSwitch, kDiscFaceSwitch);
    art::Text(c, "+", plus_cell.x0 + 2.5f, plus_cell.y0 + 2.5f, plus_cell.x1 - 2.5f, plus_cell.y1 - 2.5f,
              kSwitchText, 0.78f, 1.2f);
}

void DrawStripKeyboard(art::Canvas& c, const ps2host::bindings::Table& keys) {
    using namespace ps2host::bindings;
    const int slots[10] = {kCircle, kCross, kTriangle, kSquare, kL1, kL2, kR1, kR2, kSelect, kStart};
    for (int i = 0; i < 10; ++i) {
        DrawKeycapBox(c, StripCellBox(i, 0.65f), keys.physical[slots[i]]);
    }
}

// ------------------------------------------------------------------ Controller & state helpers

PromptMode CurrentPromptMode() {
    return ParsePromptMode(ps2host::Setting("button_prompts", "auto"));
}

/* Scans currently connected controllers to detect a specific device's platform,
   preferring any controller that has active input right now (so switching
   between an Xbox pad and a PlayStation/Switch pad works immediately). */
bool QueryConnectedControllerStyle(PromptStyle* out_style) {
    const std::vector<ps2host::HostDevice> controllers = ps2host::WindowControllers();
    if (controllers.empty()) return false;

    for (const ps2host::HostDevice& dev : controllers) {
        ps2host::HostPadState st{};
        if (!ps2host::WindowControllerPad(dev.id, &st)) continue;
        bool active = st.buttons != 0 || st.l2 > 64 || st.r2 > 64;
        for (int i = 0; i < 4 && !active; ++i) {
            if (std::abs(int(st.sticks[i]) - 0x80) > 0x30) active = true;
        }
        if (active) {
            *out_style = DetectControllerStyle(dev.family, dev.name);
            return true;
        }
    }

    *out_style = DetectControllerStyle(controllers.front().family, controllers.front().name);
    return true;
}

void ApplyChromeOverrideFor(const std::string& pack_name, CapturedChrome& entry, PromptStyle style,
                            const ps2host::bindings::Table& keys) {
    using namespace ps2host::texture_pack;
    if (style == PromptStyle::kPlayStation) {
        SetOverride(pack_name, std::shared_ptr<const Image>{});
        return;
    }
    const int out_size = kChromeSize * kChromeScale;
    if (style == PromptStyle::kXbox) {
        if (!entry.xbox_image) {
            entry.xbox_image =
                MakeImage(CompositeMenuChromeAtlas(entry.base_256x256, PromptStyle::kXbox, keys, kChromeScale),
                          out_size, out_size);
        }
        SetOverride(pack_name, entry.xbox_image);
    } else if (style == PromptStyle::kSwitch) {
        if (!entry.switch_image) {
            entry.switch_image =
                MakeImage(CompositeMenuChromeAtlas(entry.base_256x256, PromptStyle::kSwitch, keys, kChromeScale),
                          out_size, out_size);
        }
        SetOverride(pack_name, entry.switch_image);
    } else {
        if (!entry.keyboard_valid || !ps2host::bindings::Same(entry.keyboard_keys, keys)) {
            entry.keyboard_image =
                MakeImage(CompositeMenuChromeAtlas(entry.base_256x256, PromptStyle::kKeyboard, keys, kChromeScale),
                          out_size, out_size);
            entry.keyboard_keys = keys;
            entry.keyboard_valid = true;
        }
        SetOverride(pack_name, entry.keyboard_image);
    }
}

void ApplyPromptStyle(PromptStyle style, const ps2host::bindings::Table& keys) {
    using namespace ps2host::texture_pack;

    if (style == PromptStyle::kPlayStation) {
        // Restore authentic original PS2 button art (and allow user texture packs).
        SetOverride(kLargeButtonAtlasName, std::shared_ptr<const Image>{});
    } else if (style == PromptStyle::kXbox) {
        if (!g_large_xbox_image) {
            g_large_xbox_image =
                MakeImage(RenderLargeButtonAtlasPixels(PromptStyle::kXbox, keys, kLargeAtlasScale),
                          kLargeAtlasSize * kLargeAtlasScale, kLargeAtlasSize * kLargeAtlasScale);
        }
        SetOverride(kLargeButtonAtlasName, g_large_xbox_image);
    } else if (style == PromptStyle::kSwitch) {
        if (!g_large_switch_image) {
            g_large_switch_image =
                MakeImage(RenderLargeButtonAtlasPixels(PromptStyle::kSwitch, keys, kLargeAtlasScale),
                          kLargeAtlasSize * kLargeAtlasScale, kLargeAtlasSize * kLargeAtlasScale);
        }
        SetOverride(kLargeButtonAtlasName, g_large_switch_image);
    } else {
        if (!g_large_keyboard_valid || !ps2host::bindings::Same(g_large_keyboard_keys, keys)) {
            g_large_keyboard_image =
                MakeImage(RenderLargeButtonAtlasPixels(PromptStyle::kKeyboard, keys, kLargeAtlasScale),
                          kLargeAtlasSize * kLargeAtlasScale, kLargeAtlasSize * kLargeAtlasScale);
            g_large_keyboard_keys = keys;
            g_large_keyboard_valid = true;
        }
        SetOverride(kLargeButtonAtlasName, g_large_keyboard_image);
    }

    for (auto& [pack_name, entry] : g_captured_chrome) {
        ApplyChromeOverrideFor(pack_name, entry, style, keys);
    }

    g_applied_style = style;
    g_applied_keys = keys;
    g_applied_has_keys = true;
    g_initialized = true;
}

void MaybeCaptureMenuChrome(u64 tex0, u64 clamp, u64 texa) {
    const u32 psm = u32((tex0 >> 20) & 0x3Fu);
    const u32 tw = u32((tex0 >> 26) & 0xFu);
    const u32 th = u32((tex0 >> 30) & 0xFu);
    if (psm != ps2host::gs::PSMT8 || tw != 8u || th != 8u) return;

    ps2host::gs::Gs& gs = ps2host::gs::TheGs();
    // Ignore CLD bits (bits 61..63) when comparing tex0 identity.
    const TexCheckKey key{tex0 & 0x1FFFFFFFFFFFFFFFULL, gs.uploads(), gs.clut_loads()};
    if (key == g_last_checked) return;
    g_last_checked = key;

    const ps2host::texture_pack::Name name =
        ps2host::texture_pack::NameOf(gs.memory, tex0, clamp, texa, gs.Clut().data());
    if (name.texture != kMenuChromeTextureHash) return;

    const std::string text = name.Text();
    if (g_captured_chrome.find(text) != g_captured_chrome.end()) return;

    std::vector<u32> pixels;
    u32 w = 0, h = 0;
    gs.DecodeTexture(&pixels, &w, &h);
    if (w != kChromeSize || h != kChromeSize || pixels.size() != std::size_t(kChromeSize) * kChromeSize) return;

    CapturedChrome entry;
    entry.base_256x256 = std::move(pixels);
    auto [it, inserted] = g_captured_chrome.emplace(text, std::move(entry));
    if (inserted && g_initialized && g_applied_style != PromptStyle::kPlayStation) {
        ApplyChromeOverrideFor(it->first, it->second, g_applied_style, g_applied_keys);
    }
}

void EnsureGsChromeCaptureHook() {
    if (g_gs_hook_installed) return;
    ps2host::gs::Gs& gs = ps2host::gs::TheGs();
    // Only wrap when the GPU bridge has installed its callbacks (--gpu mode).
    if (!gs.on_draw && !gs.on_draw_run) return;
    g_gs_hook_installed = true;

    if (gs.on_draw) {
        auto orig = std::move(gs.on_draw);
        gs.on_draw = [orig = std::move(orig)](const ps2host::gs::Gs::DrawCall& c) {
            if (c.context && ((c.prim >> 4) & 1u)) {
                MaybeCaptureMenuChrome(c.context->tex0, c.context->clamp, c.texa);
            }
            orig(c);
        };
    }
    if (gs.on_draw_run) {
        auto orig = std::move(gs.on_draw_run);
        gs.on_draw_run = [orig = std::move(orig)](const ps2host::gs::Gs::DrawRunCall& c) {
            if (c.context && ((c.prim >> 4) & 1u)) {
                MaybeCaptureMenuChrome(c.context->tex0, c.context->clamp, c.texa);
            }
            orig(c);
        };
    }
}

u16 PromptPadHook() {
    EnsureGsChromeCaptureHook();
    UpdateButtonPrompts(ps2host::bindings::GameKeys());
    return 0;
}

void PromptControllerFilter(ps2host::HostPadState* pad) {
    if (pad) NotifyControllerActivity(*pad);
}

}  // namespace

PromptMode ParsePromptMode(const std::string& value) {
    const std::string lower = ToLowerAscii(value);
    if (lower == "playstation" || lower == "ps" || lower == "ps2" || lower == "dualshock") {
        return PromptMode::kPlayStation;
    }
    if (lower == "xbox") return PromptMode::kXbox;
    if (lower == "switch" || lower == "nintendo") return PromptMode::kSwitch;
    if (lower == "keyboard" || lower == "kb" || lower == "kbm") return PromptMode::kKeyboard;
    return PromptMode::kAuto;
}

const char* PromptModeSettingValue(PromptMode mode) {
    switch (mode) {
        case PromptMode::kPlayStation: return "playstation";
        case PromptMode::kXbox: return "xbox";
        case PromptMode::kSwitch: return "switch";
        case PromptMode::kKeyboard: return "keyboard";
        default: return "auto";
    }
}

PromptStyle DetectControllerStyle(ps2host::ControllerFamily family, const std::string& name) {
    if (family == ps2host::ControllerFamily::kPlayStation) return PromptStyle::kPlayStation;
    if (family == ps2host::ControllerFamily::kXbox) return PromptStyle::kXbox;

    const std::string lower = ToLowerAscii(name);
    if (ContainsAny(lower, {"nintendo", "switch", "joy-con", "joycon", "pro controller", "ns pro", "pokken",
                            "gamecube", "wii"})) {
        return PromptStyle::kSwitch;
    }
    if (ContainsAny(lower, {"playstation", "dualshock", "dualsense", "sony", "ps1", "ps2", "ps3", "ps4", "ps5"})) {
        return PromptStyle::kPlayStation;
    }
    if (ContainsAny(lower, {"xbox", "x-box", "xinput", "microsoft"})) {
        return PromptStyle::kXbox;
    }
    return PromptStyle::kXbox;
}

PromptStyle ResolvePromptStyle(PromptMode mode, ps2host::InputDevice last_device, bool has_controller,
                               PromptStyle controller_style, bool window_open) {
    switch (mode) {
        case PromptMode::kPlayStation: return PromptStyle::kPlayStation;
        case PromptMode::kXbox: return PromptStyle::kXbox;
        case PromptMode::kSwitch: return PromptStyle::kSwitch;
        case PromptMode::kKeyboard: return PromptStyle::kKeyboard;
        case PromptMode::kAuto: break;
    }

    if (last_device == ps2host::InputDevice::kKeyboard) return PromptStyle::kKeyboard;
    if (last_device == ps2host::InputDevice::kController) {
        return has_controller ? controller_style : PromptStyle::kXbox;
    }

    // Before the first human input (InputDevice::kNone):
    if (has_controller) return controller_style;
    if (window_open) return PromptStyle::kKeyboard;
    return PromptStyle::kPlayStation;
}

std::vector<std::uint32_t> RenderLargeButtonAtlasPixels(PromptStyle style, const ps2host::bindings::Table& keys,
                                                        int scale) {
    art::Canvas canvas(kLargeAtlasSize, kLargeAtlasSize, std::max(1, scale));
    switch (style) {
        case PromptStyle::kPlayStation: DrawLargePlayStationAtlas(canvas); break;
        case PromptStyle::kXbox: DrawLargeXboxAtlas(canvas); break;
        case PromptStyle::kSwitch: DrawLargeSwitchAtlas(canvas); break;
        case PromptStyle::kKeyboard: DrawLargeKeyboardAtlas(canvas, keys); break;
    }
    return canvas.Pixels();
}

std::vector<std::uint32_t> RenderMenuButtonStripPixels(PromptStyle style, const ps2host::bindings::Table& keys,
                                                       int scale) {
    art::Canvas canvas(kStripW, kStripH, std::max(1, scale));
    switch (style) {
        case PromptStyle::kPlayStation: DrawStripPlayStation(canvas); break;
        case PromptStyle::kXbox: DrawStripXbox(canvas); break;
        case PromptStyle::kSwitch: DrawStripSwitch(canvas); break;
        case PromptStyle::kKeyboard: DrawStripKeyboard(canvas, keys); break;
    }
    return canvas.Pixels();
}

std::vector<std::uint32_t> CompositeMenuChromeAtlas(const std::vector<std::uint32_t>& base_256x256, PromptStyle style,
                                                    const ps2host::bindings::Table& keys, int scale) {
    const int s = std::max(1, scale);
    const int out_w = kChromeSize * s;
    const int out_h = kChromeSize * s;
    std::vector<std::uint32_t> out(std::size_t(out_w) * out_h, 0u);

    if (base_256x256.size() == std::size_t(kChromeSize) * kChromeSize) {
        // Bilinear upscale of the original 256x256 menu chrome outside the button strip.
        auto sample = [&](int sx, int sy) -> std::uint32_t {
            sx = std::clamp(sx, 0, kChromeSize - 1);
            sy = std::clamp(sy, 0, kChromeSize - 1);
            return base_256x256[std::size_t(sy) * kChromeSize + sx];
        };
        for (int y = 0; y < out_h; ++y) {
            const float fy = (float(y) + 0.5f) / float(s) - 0.5f;
            const int y0 = int(std::floor(fy));
            const float ty = fy - float(y0);
            for (int x = 0; x < out_w; ++x) {
                const float fx = (float(x) + 0.5f) / float(s) - 0.5f;
                const int x0 = int(std::floor(fx));
                const float tx = fx - float(x0);
                const std::uint32_t c00 = sample(x0, y0);
                const std::uint32_t c10 = sample(x0 + 1, y0);
                const std::uint32_t c01 = sample(x0, y0 + 1);
                const std::uint32_t c11 = sample(x0 + 1, y0 + 1);
                std::uint32_t px = 0;
                for (int ch = 0; ch < 4; ++ch) {
                    const float v00 = float((c00 >> (ch * 8)) & 0xFFu);
                    const float v10 = float((c10 >> (ch * 8)) & 0xFFu);
                    const float v01 = float((c01 >> (ch * 8)) & 0xFFu);
                    const float v11 = float((c11 >> (ch * 8)) & 0xFFu);
                    const float top = v00 + (v10 - v00) * tx;
                    const float bot = v01 + (v11 - v01) * tx;
                    const int v = std::clamp(int(std::lround(top + (bot - top) * ty)), 0, 255);
                    px |= std::uint32_t(v) << (ch * 8);
                }
                out[std::size_t(y) * out_w + x] = px;
            }
        }
    }

    // Replace only the 10-icon button strip (x=64..224, y=75..93) with crisp procedural art.
    const std::vector<std::uint32_t> strip = RenderMenuButtonStripPixels(style, keys, s);
    const int sw = kStripW * s;
    const int sh = kStripH * s;
    const int ox = kStripX0 * s;
    const int oy = kStripY0 * s;
    for (int y = 0; y < sh; ++y) {
        std::memcpy(&out[std::size_t(oy + y) * out_w + ox], &strip[std::size_t(y) * sw],
                    std::size_t(sw) * sizeof(std::uint32_t));
    }
    return out;
}

void NotifyKeyboardMouseActivity() {
    g_override_device = ps2host::InputDevice::kKeyboard;
    g_override_device_frame = ps2host::FrameNumber();
}

void NotifyControllerActivity(const ps2host::HostPadState& pad) {
    bool active = pad.buttons != 0 || pad.l2 > 64 || pad.r2 > 64;
    for (int i = 0; i < 4 && !active; ++i) {
        if (std::abs(int(pad.sticks[i]) - 0x80) > 0x30) active = true;
    }
    if (!active) return;

    PromptStyle detected = PromptStyle::kXbox;
    if (QueryConnectedControllerStyle(&detected)) {
        g_active_controller_style = detected;
        g_has_active_controller_style = true;
    } else {
        g_active_controller_style = DetectControllerStyle(pad.family, "");
        g_has_active_controller_style = true;
    }
    g_override_device = ps2host::InputDevice::kController;
    g_override_device_frame = ps2host::FrameNumber();
}

void NotifyMenuKeysChanged(const ps2host::bindings::Table& keys) {
    g_force_refresh = true;
    if (g_initialized && g_applied_style == PromptStyle::kKeyboard) {
        ApplyPromptStyle(PromptStyle::kKeyboard, keys);
        g_force_refresh = false;
    }
}

void NotifyPromptSettingChanged() {
    g_force_refresh = true;
    if (g_initialized) {
        UpdateButtonPrompts(ps2host::bindings::GameKeys());
    }
}

PromptStyle CurrentPromptStyle() {
    const PromptMode mode = CurrentPromptMode();

    u64 dbc_frame = 0;
    ps2host::InputDevice last_device = ps2host::LastInputDevice(&dbc_frame);
    if (g_override_device != ps2host::InputDevice::kNone && g_override_device_frame >= dbc_frame) {
        last_device = g_override_device;
    }

    PromptStyle connected_style = g_active_controller_style;
    bool has_controller = g_has_active_controller_style;
    if (mode == PromptMode::kAuto) {
        PromptStyle live_style = PromptStyle::kXbox;
        if (QueryConnectedControllerStyle(&live_style)) {
            connected_style = live_style;
            has_controller = true;
            g_active_controller_style = live_style;
            g_has_active_controller_style = true;
        } else if (last_device != ps2host::InputDevice::kController) {
            has_controller = false;
            if (last_device == ps2host::InputDevice::kNone) {
                if (const char* rl_pad = std::getenv("RECOMPLAUNCHER_PAD"); rl_pad && *rl_pad) {
                    const std::string lower = ToLowerAscii(rl_pad);
                    if (lower == "playstation") {
                        connected_style = PromptStyle::kPlayStation;
                        has_controller = true;
                    } else if (lower == "xbox") {
                        connected_style = PromptStyle::kXbox;
                        has_controller = true;
                    } else if (lower == "switch") {
                        connected_style = PromptStyle::kSwitch;
                        has_controller = true;
                    }
                }
            }
        }
    }

    return ResolvePromptStyle(mode, last_device, has_controller, connected_style, ps2host::WindowOpen());
}

void UpdateButtonPrompts(const ps2host::bindings::Table& keys) {
    const PromptStyle desired = CurrentPromptStyle();

    const bool keys_changed =
        desired == PromptStyle::kKeyboard && (!g_applied_has_keys || !ps2host::bindings::Same(g_applied_keys, keys));

    if (!g_initialized || g_force_refresh || desired != g_applied_style || keys_changed) {
        g_force_refresh = false;
        ApplyPromptStyle(desired, keys);
    }
}

void RegisterPromptOverrides() {
    ps2host::PortOption prompts_opt;
    prompts_opt.page = "CONTROLS";
    prompts_opt.name = "BUTTON PROMPTS";
    prompts_opt.help =
        "Which button icons appear in menus and Key Assign. AUTO switches live between Keyboard, PlayStation, Xbox, "
        "and Nintendo Switch as you use them.";
    prompts_opt.values = {"AUTO", "PLAYSTATION", "XBOX", "SWITCH", "KEYBOARD"};
    prompts_opt.now = [] { return int(CurrentPromptMode()); };
    prompts_opt.set = [](int i) {
        const int clamped = std::clamp(i, 0, 4);
        ps2host::SetSetting("button_prompts", PromptModeSettingValue(static_cast<PromptMode>(clamped)));
        g_force_refresh = true;
    };
    ps2host::AddPortOptions({prompts_opt});

    ps2host::SetPadHook(&PromptPadHook);
    ps2host::SetControllerFilter(&PromptControllerFilter);
}

}  // namespace layered
