/*
 * Layered: the in-game PC SETTINGS panel (settings_panel.h), drawn with the
 * Affogato UI kit (affogato_ui.h) from launcher/settings.json's catalog.
 *
 *   Up / Down             choose a row (the last: RESET TAB)
 *   Left / Right          change it; Enter (Cross) changes, binds a key
 *   Delete / Backspace    the row's default (Triangle)
 *   Q / E, PgUp / PgDn    the tab before / after (L1 / R1)
 *   Esc (Circle), F9      close (a key being bound: left as it was)
 *   the mouse             point and click; drag a slider; the wheel scrolls;
 *                         a right click closes
 */

#include "settings_panel.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include "affogato_ui.h"
#include "controls.h"
#include "mouse_camera.h"
#include "prompts.h"

#include "ps2host/bindings.h"
#include "ps2host/platform.h"
#include "ps2host/run.h"
#include "ps2host/settings.h"
#include "ps2host/texture_pack.h"

namespace layered::ui {
namespace {

#include "settings_catalog.inc"

constexpr Rgba kDarkText = {4, 16, 12, 255};

u8 CurrentPlatformMask() {
#ifdef _WIN32
    return kPlatWindows;
#else
    return kPlatLinux;
#endif
}

std::string OnOff(bool on) { return on ? "on" : "off"; }

/* A KEYBOARD row's input: bind.keyboard.game.<input> (bindings.h's GameKeys), or -1. */
int BindInput(const CatalogRow& r) {
    static const std::string prefix = "bind.keyboard.game.";
    if (r.kind != SettingKind::kKey || std::strncmp(r.key, prefix.c_str(), prefix.size()) != 0) return -1;
    for (int i = 0; i < ps2host::bindings::kInputs; ++i)
        if (std::strcmp(ps2host::bindings::InputKey(i), r.key + prefix.size()) == 0) return i;
    return -1;
}

bool IsOnOffRow(const CatalogRow& r) {
    if (r.kind != SettingKind::kChoice || r.value_count != 2) return false;
    const std::string a = r.values[0], b = r.values[1];
    return (a == "on" && b == "off") || (a == "off" && b == "on");
}

/* The rows that make sense in game now, as pc_menu.cpp's Rows() shows them. */
bool RowVisible(const CatalogRow& r) {
    if ((r.platforms & CurrentPlatformMask()) == 0 || r.kind == SettingKind::kPath) return false;
    const std::string k = r.key;
    // (the launcher's mods screen's rows: here only with their mod there)
    if (k == "hd_textures" || k == "hd_texture_scale") return ps2host::texture_pack::UpscaleAvailable();
    if (k == "texture_pack") return ps2host::texture_pack::Count() > 0;
    if (k == "hdr_peak_nits" || k == "hdr_paper_white") return ps2host::WindowHdr();
    if (k == "mouse_free_camera" || k == "mouse_sensitivity" || k == "invert_mouse_y") return layered::MouseLookEnabled();
    if (k == "invert_look_y") return layered::ActiveControllerLayout() != layered::ControllerLayout::kClassic;
    if (r.kind == SettingKind::kKey) return ps2host::KeyboardPresent();
    return !(r.screen && r.screen[0]);
}

bool IsSettingModified(const CatalogRow& r) { return CurrentSettingValue(r) != r.def_val; }

void KeepSelectionVisible(SettingsScreenState& st, const SettingsLayout& l, int row_count) {
    if (row_count <= 0) {
        st.scroll = 0;
        return;
    }
    const int row_sel = std::min(st.sel, row_count - 1);
    if (row_sel < st.scroll) st.scroll = row_sel;
    if (row_sel >= st.scroll + l.visible) st.scroll = row_sel - l.visible + 1;
    st.scroll = std::clamp(st.scroll, 0, std::max(0, row_count - l.visible));
}

void FlashState(SettingsScreenState& st, const std::string& text, bool bad = false, u64 frames = 240) {
    st.flash = text;
    st.flash_bad = bad;
    st.flash_until = st.tick + frames;
}

void DrawAmberArrow(Canvas& cv, float cx, float cy, float s, bool right, bool bright) {
    const Rgba col = WithAlpha(kAmber, bright ? 255 : 68);
    const float w = 9.0f * s;
    const float h = 6.5f * s;
    const float d = right ? 1.0f : -1.0f;
    const Canvas::Pt tri[3] = {{cx - d * w * 0.45f, cy - h}, {cx + d * w * 0.55f, cy}, {cx - d * w * 0.45f, cy + h}};
    cv.FillPolygon(tri, 3, col);
}

void DrawSideHeaderStrip(Canvas& cv, const std::string& title, float s, float sy) {
    const float pad_x = 14.0f * s;
    const float hdr_y = 12.0f * sy;
    const float hdr_h = 38.0f * sy;
    const int ttl_px = std::max(13, int(std::round(24.0f * s)));
    float asc = 0, desc = 0;
    VerticalMetrics(kOrbitron900, ttl_px, &asc, &desc);
    const float baseline = hdr_y + (hdr_h + asc + desc * 0.5f) * 0.5f;
    DrawTextOutlined(cv, kOrbitron900, ttl_px, 2.8f * s, title, pad_x, baseline, kIce, {4, 16, 12, 225},
                     {122, 255, 198, 72}, s);
    const float ttl_w = MeasureText(kOrbitron900, ttl_px, 2.8f * s, title);

    const std::string badge = "LAYERED";
    const int badge_px = std::max(9, int(std::round(11.5f * s)));
    const float badge_w = MeasureText(kOrbitron700, badge_px, 1.4f * s, badge) + 22.0f * s;
    const float badge_h = 22.0f * sy;
    const float badge_x = float(cv.w) - pad_x - badge_w;
    const float badge_y = hdr_y + (hdr_h - badge_h) * 0.5f;
    cv.DrawSlantBox(badge_x, badge_y, badge_w, badge_h, 7.0f * s, {42, 157, 110, 48}, kLine, std::max(1.0f, 1.1f * s));
    DrawTextCentered(cv, kOrbitron700, badge_px, 1.4f * s, badge, badge_x + 4.0f * s, badge_y, badge_w - 8.0f * s,
                     badge_h, kIce);

    const float bar_x = pad_x + ttl_w + 12.0f * s;
    const float bar_w = badge_x - bar_x - 10.0f * s;
    if (bar_w >= 24.0f * s) {
        const float bar_h = 16.0f * sy;
        cv.DrawRightSlantBox(bar_x, hdr_y + (hdr_h - bar_h) * 0.5f, bar_w, bar_h, 10.0f * s, {42, 157, 110, 130},
                             {42, 157, 110, 36}, kLine, std::max(1.0f, 1.0f * s));
    }
}

const std::vector<PromptHint> kFootHints = {
    {PromptAction::kDefault, "DEFAULT"},
    {PromptAction::kSelect, "SELECT"},
    {PromptAction::kBack, "BACK"},
};

}  // namespace

// ------------------------------------------------------------------ Catalog & settings model

std::vector<ActiveTab> BuildSettingsTabs() {
    std::vector<ActiveTab> out;
    for (int i = 0; i < kCatalogTabCount; ++i) {
        ActiveTab at;
        at.tab = &kCatalogTabs[i];
        for (int r = 0; r < kCatalogTabs[i].row_count; ++r)
            if (RowVisible(kCatalogTabs[i].rows[r])) at.rows.push_back(&kCatalogTabs[i].rows[r]);
        if (!at.rows.empty()) out.push_back(std::move(at));
    }
    return out;
}

std::string CurrentSettingValue(const CatalogRow& r) {
    namespace tp = ps2host::texture_pack;
    const std::string k = r.key;
    // (the host's own state where it has one: F11 and Tab change them too)
    if (k == "fullscreen") return OnOff(ps2host::WindowFullscreen());
    if (k == "vsync") return OnOff(ps2host::WindowVsync());
    if (k == "vrr") return OnOff(ps2host::WindowVrr());
    if (k == "hdr") return OnOff(ps2host::WindowHdr());
    if (k == "gpu_boost") return OnOff(ps2host::WindowGpuBoost());
    if (k == "hdr_peak_nits") return std::to_string(ps2host::WindowHdrPeakNits());
    if (k == "hdr_paper_white") return std::to_string(ps2host::WindowHdrPaperWhite());
    if (k == "frame_pacing") return OnOff(ps2host::SettingOn("frame_pacing", ps2host::FramePacingDefault()));
    if (k == "hd_textures") return OnOff(tp::UpscaleEnabled());
    if (k == "hd_texture_scale") return tp::UpscaleScale() == 2u ? "2x" : "4x";
    if (k == "texture_pack") return OnOff(tp::Enabled());
    if (k == "master_volume") return std::to_string(ps2host::AudioVolume());
    if (k == "mouse_look") return OnOff(layered::MouseLookEnabled());
    if (k == "mouse_sensitivity") return std::to_string(layered::MouseSensitivityPercent());
    if (k == "invert_mouse_y") return OnOff(layered::InvertMouseYEnabled());
    if (const int input = BindInput(r); input >= 0) {
        const int vk = ps2host::bindings::GameKeys().physical[input];
        const char* name = vk ? ps2host::bindings::KeyName(vk) : nullptr;
        return name ? name : "NONE";
    }
    if (IsOnOffRow(r)) return OnOff(ps2host::SettingOn(k, IsOnValue(r.def_val)));
    return ps2host::Setting(k, r.def_val);
}

std::string DisplaySettingLabel(const CatalogRow& r, const std::string& val) {
    if (r.kind == SettingKind::kChoice) {
        for (int i = 0; i < r.value_count; ++i)
            if (val == r.values[i]) return r.labels[i];
        return val;
    }
    if (r.kind == SettingKind::kSlider) return val + (r.unit ? r.unit : "");
    return val.empty() ? "NONE" : val;
}

void ApplySetting(const CatalogRow& r, const std::string& v) {
    namespace tp = ps2host::texture_pack;
    const std::string k = r.key;
    const bool on = IsOnValue(v);
    if (k == "aspect") ps2host::SetWindowAspect(v);
    else if (k == "fullscreen") ps2host::SetWindowFullscreen(on);
    else if (k == "fullscreen_mode") ps2host::SetWindowFullscreenMode(v);
    else if (k == "vsync") ps2host::SetWindowVsync(on);
    else if (k == "vrr") ps2host::SetWindowVrr(on);
    else if (k == "hdr") ps2host::SetWindowHdr(on);
    else if (k == "hdr_peak_nits") ps2host::SetWindowHdrPeakNits(std::atoi(v.c_str()));
    else if (k == "hdr_paper_white") ps2host::SetWindowHdrPaperWhite(std::atoi(v.c_str()));
    else if (k == "gpu_boost") ps2host::SetWindowGpuBoost(on);
    else if (k == "antialiasing") ps2host::SetWindowAntiAliasing(v);
    else if (k == "master_volume") ps2host::SetAudioVolume(std::atoi(v.c_str()));
    else if (k == "msaa") {
        ps2host::SetSetting(k, v);
        ps2host::ApplyGraphicsEnhancements();
    } else if (k == "hd_textures") {
        tp::SetUpscaleEnabled(on);
        ps2host::SetSettingOn(k, on);
    } else if (k == "hd_texture_scale") {
        tp::SetUpscaleScale(v == "2x" ? 2u : 4u);
        ps2host::SetSetting(k, v);
    } else if (k == "texture_pack") {
        tp::SetEnabled(on);
        ps2host::SetSettingOn(k, on);
    } else if (k == "frame_rate") {
        ps2host::SetSetting(k, v);
        ps2host::SetWindowKeepRefresh(v == "144" || v == "display" || v == "unlocked");
    } else if (k == "button_prompts") {
        ps2host::SetSetting(k, v);
        layered::NotifyPromptSettingChanged();
    } else if (k == "mouse_look") {
        ps2host::SetSettingOn(k, on);
        if (!on) layered::ReleaseMouseCapture();
    } else if (k == "invert_mouse_y") {
        ps2host::SetSettingOn(k, on);
    } else {
        ps2host::SetSetting(k, v);      // (resolution, frame pacing, the FPS counter...: the host reads them live)
    }
    std::fprintf(stderr, "[settings] %s = %s\n", r.key, v.c_str());
}

void ResetSetting(const CatalogRow& r) {
    if (const int input = BindInput(r); input >= 0) {
        namespace b = ps2host::bindings;
        if (const int vk = b::KeyByName(r.def_val)) {
            b::SetGameKey(input, vk);
        } else {
            // A NONE default (L3, R3): SetGameKey(input, 0) would swap the key onto every unbound input,
            // so the live table (a static, read only by its getter) is unbound here and saved whole.
            b::Table& live = const_cast<b::Table&>(b::GameKeys());
            live.physical[input] = 0;
            b::Save(b::Device::kKeyboard, "game", live);
        }
        layered::NotifyMenuKeysChanged(b::GameKeys());
        return;
    }
    ApplySetting(r, r.def_val);
    ps2host::RemoveSetting(r.key);
    if (std::strcmp(r.key, "button_prompts") == 0) layered::NotifyPromptSettingChanged();
}

// ------------------------------------------------------------------ Navigation inputs

std::array<bool, kNavInputs> ReadNavInputs() {
    std::array<bool, kNavInputs> held{};
    const bool focused = ps2host::WindowFocused() || ps2host::KeysScripted();
    auto key = [&](int vk) { return focused && ps2host::HostKeyDown(vk); };
    held[kToggle]    = key(VK_F9);
    held[kUp]        = key(VK_UP);
    held[kDown]      = key(VK_DOWN);
    held[kLeft]      = key(VK_LEFT);
    held[kRight]     = key(VK_RIGHT);
    held[kAccept]    = key(VK_RETURN);
    held[kBack]      = key(VK_ESCAPE);
    held[kDefault]   = key(VK_DELETE) || key(VK_BACK);
    held[kTabBefore] = key(VK_PRIOR) || key('Q');
    held[kTabAfter]  = key(VK_NEXT) || key('E');
    bool any_kb = false;
    for (int i = 0; i < kNavInputs; ++i) any_kb = any_kb || held[i];
    if (any_kb) layered::NotifyKeyboardMouseActivity();
    ps2host::HostPadState pad;
    if (focused && ps2host::HostPad(&pad)) {
        layered::NotifyControllerActivity(pad);
        // DualShock 2 order: 1 L3, 2 R3, 4 up, 5 right, 6 down, 7 left, 10 L1, 11 R1, 12 triangle, 13 circle, 14 cross.
        auto btn = [&](int bit) { return ((pad.buttons >> bit) & 1u) != 0; };
        held[kToggle]    = held[kToggle] || (btn(1) && btn(2));
        // (the D-pad, not the sticks, as pc_menu.cpp: a stick resting off center would hold a direction)
        held[kUp]        = held[kUp] || btn(4);
        held[kDown]      = held[kDown] || btn(6);
        held[kLeft]      = held[kLeft] || btn(7);
        held[kRight]     = held[kRight] || btn(5);
        held[kAccept]    = held[kAccept] || btn(14);
        held[kBack]      = held[kBack] || btn(13);
        held[kDefault]   = held[kDefault] || btn(12);
        held[kTabBefore] = held[kTabBefore] || btn(10);
        held[kTabAfter]  = held[kTabAfter] || btn(11);
    }
    return held;
}

// ------------------------------------------------------------------ The settings screen

SettingsLayout ComputeSettingsLayout(int stage_w, int stage_h, const std::vector<ActiveTab>& tabs) {
    SettingsLayout l;
    l.w = stage_w;
    l.h = stage_h;
    const float sy = float(stage_h) / 720.0f;
    l.s = std::min(float(stage_w) / 540.0f, sy);
    const float s = l.s;
    const float pad_x = 14.0f * s;
    const float inner_w = std::max(200.0f, float(stage_w) - 2.0f * pad_x);

    l.main_panel = {pad_x, 58.0f * sy, inner_w, 472.0f * sy};
    l.info_panel = {pad_x, l.main_panel.y + l.main_panel.h + 10.0f * sy, inner_w, 130.0f * sy};
    l.foot = {pad_x, l.info_panel.y + l.info_panel.h + 8.0f * sy, inner_w, 30.0f * sy};

    const float tab_y = l.main_panel.y + 12.0f * sy;
    const float tab_h = 30.0f * sy;
    const float gap = 4.0f * s;
    const float sh_w = 26.0f * s;
    const float sh_h = std::min(tab_h - 4.0f * sy, 22.0f * s);
    const float sh_y = tab_y + (tab_h - sh_h) * 0.5f;
    const float tab_x0 = l.main_panel.x + 12.0f * s;
    const float tab_x1 = l.main_panel.x + l.main_panel.w - 12.0f * s;
    l.l1_btn = {tab_x0, sh_y, sh_w, sh_h};
    l.r1_btn = {tab_x1 - sh_w, sh_y, sh_w, sh_h};

    // The tabs share the strip between the shoulder keys by their titles' widths.
    const float strip_x0 = tab_x0 + sh_w + gap;
    const float strip_w = std::max(40.0f, (l.r1_btn.x - gap) - strip_x0);
    const int tab_px = std::max(8, int(std::round(10.5f * s)));
    std::vector<float> pref;
    float total_pref = 0.0f;
    for (const ActiveTab& at : tabs) {
        pref.push_back(MeasureText(kOrbitron700, tab_px, 0.6f * s, at.tab->title) + 16.0f * s);
        total_pref += pref.back();
    }
    const float gaps_w = tabs.size() > 1 ? gap * float(tabs.size() - 1) : 0.0f;
    const float scale_w = total_pref > 0.0f ? std::max(1.0f, strip_w - gaps_w) / total_pref : 1.0f;
    float tx = strip_x0;
    for (float bw : pref) {
        l.tab_rects.push_back({tx, tab_y, bw * scale_w, tab_h});
        tx += bw * scale_w + gap;
    }

    l.row_h = 41.0f * sy;
    l.rows_area = {l.main_panel.x + 12.0f * s, tab_y + tab_h + 10.0f * sy, l.main_panel.w - 30.0f * s, 369.0f * sy};
    l.visible = std::max(1, int(std::floor(l.rows_area.h / l.row_h + 1e-3f)));

    l.val_w = std::clamp(l.rows_area.w * 0.45f, 150.0f * s, 232.0f * s);
    l.val_x = l.rows_area.x + l.rows_area.w - l.val_w - 4.0f * s;
    l.arrow_w = 24.0f * s;
    l.slider_x0 = l.val_x + l.arrow_w + 6.0f * s;
    l.slider_x1 = l.slider_x0 + std::max(44.0f * s, l.val_w - 2.0f * l.arrow_w - 78.0f * s);

    const float reset_w = 136.0f * s;
    const float reset_h = 32.0f * sy;
    l.reset_btn = {l.rows_area.x + l.rows_area.w - reset_w, l.main_panel.y + l.main_panel.h - reset_h - 10.0f * sy,
                   reset_w, reset_h};
    return l;
}

const std::vector<u32>& GetSidePanelBackdrop(int w, int h) {
    static int cw = 0, ch = 0;
    static std::vector<u32> pixels;
    if (cw == w && ch == h && !pixels.empty()) return pixels;
    cw = w;
    ch = h;
    pixels.assign(std::size_t(w) * std::size_t(h), PackBgra(kVoid.r, kVoid.g, kVoid.b));

    // GetSpaceBackdrop's gradient and scanlines, its glow toward the game on the right.
    const float cx = float(w) * 0.85f;
    const float cy = float(h) * 0.36f;
    const float rx = std::max(1.0f, float(w) * 1.15f);
    const float ry = std::max(1.0f, float(h) * 0.72f);
    const float inv_sy = 720.0f / float(std::max(1, h));
    auto mix = [](Rgba a, Rgba b, float t, int c) {
        const float x = c == 0 ? a.r : c == 1 ? a.g : a.b;
        const float y = c == 0 ? b.r : c == 1 ? b.g : b.b;
        return x + (y - x) * t;
    };
    for (int y = 0; y < h; ++y) {
        const float dy = (float(y) - cy) / ry;
        const int src_y = int(std::floor(float(y) * inv_sy + 1e-4f));
        const float scan = (src_y % 3 == 0) ? 0.88f : 1.0f;
        for (int x = 0; x < w; ++x) {
            const float dx = (float(x) - cx) / rx;
            const float d = std::min(1.0f, std::sqrt(dx * dx + dy * dy));
            const bool inner = d < 0.55f;
            const Rgba a = inner ? kBgCenter : kBgMid, b = inner ? kBgMid : kVoid;
            const float t = inner ? d / 0.55f : (d - 0.55f) / 0.45f;
            const float edge_fade = 1.0f - 0.16f * std::max(0.0f, 1.0f - float(x) / std::max(1.0f, float(w) * 0.25f));
            const float mul = scan * edge_fade;
            pixels[std::size_t(y) * std::size_t(w) + std::size_t(x)] =
                PackBgra(u8(std::clamp(mix(a, b, t, 0) * mul, 0.0f, 255.0f)),
                         u8(std::clamp(mix(a, b, t, 1) * mul, 0.0f, 255.0f)),
                         u8(std::clamp(mix(a, b, t, 2) * mul, 0.0f, 255.0f)));
        }
    }

    Canvas cv{w, h, &pixels};
    const float s = std::min(float(w) / 540.0f, float(h) / 720.0f);
    const float vx = float(w) * 1.12f;
    const float vy = float(h) * 0.34f;
    const Canvas::Pt rays[4] = {
        {-float(w) * 0.4f, float(h) * 1.15f},
        {-float(w) * 0.5f, float(h) * 0.55f},
        {-float(w) * 0.5f, -float(h) * 0.05f},
        {float(w) * 0.25f, -float(h) * 0.35f},
    };
    for (const Canvas::Pt& pt : rays) cv.DrawLineAA(vx, vy, pt.x, pt.y, {29, 140, 96, 40}, std::max(1.0f, s));

    // The right edge: a crisp divider from the live game beside it.
    const int div_w = std::max(2, int(std::round(2.0f * s)));
    const int glow_w = std::max(4, int(std::round(6.0f * s)));
    if (w > glow_w + div_w) cv.FillRectGradH(w - div_w - glow_w, 0, glow_w, h, WithAlpha(kAccent, 0), WithAlpha(kAccent, 64));
    cv.FillRect(std::max(0, w - div_w), 0, div_w, h, kLine);
    cv.FillRect(std::max(0, w - 1), 0, 1, h, WithAlpha(kIce, 220));
    return pixels;
}

void RenderSettingsOnCanvas(Canvas& cv, SettingsScreenState& st, SettingsLayout* out_layout) {
    const std::vector<ActiveTab> tabs = BuildSettingsTabs();
    if (tabs.empty()) return;
    st.tab = std::clamp(st.tab, 0, int(tabs.size()) - 1);
    const ActiveTab& cur_tab = tabs[std::size_t(st.tab)];
    const int row_count = int(cur_tab.rows.size());
    st.sel = std::clamp(st.sel, 0, row_count);

    SettingsLayout l = ComputeSettingsLayout(cv.w, cv.h, tabs);
    KeepSelectionVisible(st, l, row_count);

    const float s = l.s;
    const float sy = float(cv.h) / 720.0f;
    const auto S = [&](float v) { return v * s; };
    const int bdr = std::max(1, int(std::round(s)));

    DrawSideHeaderStrip(cv, "PC SETTINGS", s, sy);
    cv.DrawChamferPanel(l.main_panel.x, l.main_panel.y, l.main_panel.w, l.main_panel.h, S(12.0f), kPanelBg, kLine, true,
                        s);

    const u8 prompt_style = u8(layered::CurrentPromptStyle());
    DrawShoulderGlyph(cv, l.l1_btn, prompt_style, false, s * 0.85f);
    const int tab_px = std::max(8, int(std::round(S(10.5f))));
    for (int i = 0; i < int(tabs.size()); ++i) {
        const RectF& tr = l.tab_rects[std::size_t(i)];
        const bool active = i == st.tab;
        cv.DrawSlantBox(tr.x, tr.y, tr.w, tr.h, S(6.0f), active ? kIce : Rgba{8, 30, 24, 110}, active ? kIce : kLineDim,
                        std::max(1.0f, 1.1f * s));
        DrawTextCentered(cv, kOrbitron700, tab_px, S(0.6f), tabs[std::size_t(i)].tab->title, tr.x + S(3), tr.y,
                         tr.w - S(6), tr.h, active ? kDarkText : kMute);
    }
    DrawShoulderGlyph(cv, l.r1_btn, prompt_style, true, s * 0.85f);

    const int row_px = std::max(10, int(std::round(S(16.0f))));
    const int val_px = std::max(8, int(std::round(S(11.5f))));
    const float row_ls = S(0.8f);
    const float val_ls = S(0.6f);
    const int end_r = std::min(row_count, st.scroll + l.visible);
    for (int r = st.scroll; r < end_r; ++r) {
        const CatalogRow& row = *cur_tab.rows[std::size_t(r)];
        const float ry = l.rows_area.y + float(r - st.scroll) * l.row_h;
        const bool selected = r == st.sel;

        if (selected) {
            cv.FillRectGradH(int(l.rows_area.x), int(ry), int(l.rows_area.w), int(l.row_h) - bdr, WithAlpha(kAccent, 92),
                             WithAlpha(kAccent, 10));
            const int bar_pad = std::max(2, int(std::round(S(2))));
            cv.FillRect(int(l.rows_area.x), int(ry) + bar_pad, std::max(2, int(std::round(S(3)))),
                        std::max(1, int(l.row_h) - bar_pad * 2 - bdr), kIce);
        }
        cv.FillRect(int(l.rows_area.x), int(ry + l.row_h) - bdr, int(l.rows_area.w), bdr, WithAlpha(kAccent, 34));

        const float lbl_x = l.rows_area.x + S(10.0f);
        const std::string shown_lbl =
            TruncateText(kRajdhani600, row_px, row_ls, ToUpper(row.label), l.val_x - lbl_x - S(18.0f));
        DrawTextCenteredV(cv, kRajdhani600, row_px, row_ls, shown_lbl, lbl_x, ry, l.row_h, selected ? kWhite : kRowText);
        if (IsSettingModified(row)) {       // an amber dot: not the default
            const float lw = MeasureText(kRajdhani600, row_px, row_ls, shown_lbl);
            const int dot = std::max(4, int(std::round(S(5.5f))));
            cv.FillRect(int(lbl_x + lw + S(8)), int(ry + (l.row_h - float(dot)) * 0.5f), dot, dot, kAmber);
        }

        const std::string cur_v = CurrentSettingValue(row);
        const float cy = ry + l.row_h * 0.5f;
        if (row.kind == SettingKind::kKey) {
            const bool waiting = r == st.binding;
            const std::string txt = waiting ? "PRESS A KEY" : ToUpper(DisplaySettingLabel(row, cur_v));
            DrawTextCentered(cv, kOrbitron700, val_px, val_ls, txt, l.val_x + l.arrow_w, ry, l.val_w - 2.0f * l.arrow_w,
                             l.row_h, waiting ? kAmber : txt == "NONE" ? kMute : kWhite);
            continue;
        }
        DrawAmberArrow(cv, l.val_x + l.arrow_w * 0.5f, cy, s * 0.85f, false, selected);
        DrawAmberArrow(cv, l.val_x + l.val_w - l.arrow_w * 0.5f, cy, s * 0.85f, true, selected);
        if (row.kind == SettingKind::kSlider) {
            const float tw = l.slider_x1 - l.slider_x0;
            const float th = std::max(6.0f, S(10.0f));
            const float ty = cy - th * 0.5f;
            cv.FillRect(int(l.slider_x0), int(ty), int(tw), int(th), kWell);
            cv.StrokeRect(int(l.slider_x0), int(ty), int(tw), int(th), selected ? kIce : kLine, bdr);
            const float frac = std::clamp(
                float(std::atoi(cur_v.c_str()) - row.min_val) / float(std::max(1, row.max_val - row.min_val)), 0.0f, 1.0f);
            const int spad = std::max(2, int(std::round(S(2))));
            const int fill_w = int(std::round((tw - float(spad * 2)) * frac));
            if (fill_w > 0)
                cv.FillRect(int(l.slider_x0) + spad, int(ty) + spad, fill_w, std::max(1, int(th) - spad * 2),
                            selected ? kIce : kAccent);
            const float tx0 = l.slider_x1 + S(6);
            DrawTextCentered(cv, kOrbitron700, val_px, S(0.5f), DisplaySettingLabel(row, cur_v), tx0, ry,
                             (l.val_x + l.val_w - l.arrow_w) - tx0, l.row_h, kWhite);
        } else {
            DrawTextCentered(cv, kOrbitron700, val_px, val_ls, ToUpper(DisplaySettingLabel(row, cur_v)),
                             l.val_x + l.arrow_w + S(2), ry, l.val_w - 2.0f * l.arrow_w - S(4), l.row_h,
                             selected ? kWhite : kText);
        }
    }

    if (row_count > l.visible) {
        const float sb_x = l.rows_area.x + l.rows_area.w + S(5);
        const float sb_y = l.rows_area.y + S(2);
        const float sb_h = l.rows_area.h - S(4);
        const int sb_w = std::max(3, int(std::round(S(4))));
        cv.FillRect(int(sb_x), int(sb_y), sb_w, int(sb_h), WithAlpha(kAccent, 36));
        const float thumb_h = std::max(S(26), sb_h * float(l.visible) / float(row_count));
        const float thumb_y = sb_y + (sb_h - thumb_h) * float(st.scroll) / float(std::max(1, row_count - l.visible));
        cv.FillRect(int(sb_x), int(thumb_y), sb_w, int(thumb_h), kLine);
    }

    const bool reset_sel = st.sel == row_count;
    cv.DrawSlantBox(l.reset_btn.x, l.reset_btn.y, l.reset_btn.w, l.reset_btn.h, S(8.0f),
                    reset_sel ? WithAlpha(kAccent, 145) : Rgba{42, 157, 110, 78}, reset_sel ? kAmber : kLine,
                    std::max(1.0f, (reset_sel ? 2.0f : 1.1f) * s));
    DrawTextCentered(cv, kOrbitron700, std::max(8, int(std::round(S(11.5f)))), S(1.2f), "RESET TAB", l.reset_btn.x,
                     l.reset_btn.y, l.reset_btn.w, l.reset_btn.h, reset_sel ? kWhite : kText);
    DrawTextCenteredV(cv, kRajdhani600, std::max(9, int(std::round(S(13.0f)))), S(0.8f), "CHANGES APPLY LIVE ON SCREEN",
                      l.rows_area.x + S(4), l.reset_btn.y, l.reset_btn.h, kMute, l.reset_btn.x - l.rows_area.x - S(16));

    // The info panel: the row's help, a key awaited, or a change's notice.
    const CatalogRow* sel_row = st.sel < row_count ? cur_tab.rows[std::size_t(st.sel)] : nullptr;
    const bool flash_active = !st.flash.empty() && st.tick <= st.flash_until;
    const Rgba info_border = flash_active ? (st.flash_bad ? kBad : kAmber) : kLine;
    const RectF& ip = l.info_panel;
    cv.DrawChamferPanel(ip.x, ip.y, ip.w, ip.h, S(12), kPanelBg, info_border, true, s);
    const float px0 = ip.x + S(14);
    const float pw_inner = ip.w - S(28);
    const float top_y = ip.y + 10.0f * sy;
    const float top_h = 24.0f * sy;
    const int ptab_px = std::max(9, int(std::round(S(12.5f))));
    const std::string def_txt = sel_row ? "DEFAULT: " + ToUpper(DisplaySettingLabel(*sel_row, sel_row->def_val)) : "";
    const int def_px = std::max(8, int(std::round(S(11.0f))));
    const float def_w = def_txt.empty() ? 0.0f : MeasureText(kOrbitron700, def_px, S(0.6f), def_txt);
    const float pill_max_w = def_txt.empty() ? pw_inner : std::max(S(100), pw_inner - def_w - S(14));
    const std::string pill_raw = flash_active ? (st.flash_bad ? "NOTICE" : "UPDATED")
                                              : ToUpper(sel_row ? sel_row->label : std::string("RESET ") + cur_tab.tab->title);
    const std::string pill_shown = TruncateText(kRajdhani700, ptab_px, S(1.6f), pill_raw, pill_max_w - S(28));
    const float pill_w = std::min(pill_max_w, MeasureText(kRajdhani700, ptab_px, S(1.6f), pill_shown) + S(32));
    const Rgba pill_fill =
        flash_active ? (st.flash_bad ? Rgba{196, 68, 44, 110} : Rgba{244, 190, 60, 88}) : Rgba{42, 157, 110, 95};
    cv.DrawRightSlantBox(px0, top_y, pill_w, top_h, S(11), pill_fill, WithAlpha(pill_fill, 64), info_border,
                         std::max(1.0f, s));
    DrawTextCenteredV(cv, kRajdhani700, ptab_px, S(1.6f), pill_shown, px0 + S(10), top_y, top_h, kWhite);
    if (!def_txt.empty()) DrawTextCenteredV(cv, kOrbitron700, def_px, S(0.6f), def_txt, px0 + pw_inner - def_w, top_y, top_h, kMute);

    const float body_y = top_y + top_h + 8.0f * sy;
    const float body_h = std::max(24.0f, ip.y + ip.h - body_y - 10.0f * sy);
    const int note_px = std::max(10, int(std::round(S(14.5f))));
    const float note_lh = 18.5f * sy;
    std::string note;
    Rgba note_col = kNoteText;
    if (flash_active) {
        note = st.flash;
        note_col = st.flash_bad ? Rgba{255, 211, 192, 255} : kAmber;
    } else if (sel_row && st.binding == st.sel) {
        note = std::string("Press the new key for ") + sel_row->label + ". Esc cancels.";
        note_col = kAmber;
    } else if (sel_row) {
        note = sel_row->help;
    } else {
        note = std::string("RESET TAB puts every ") + ToLower(cur_tab.tab->title) + " setting back to its default.";
    }
    DrawTextWrapped(cv, kRajdhani600, note_px, note_lh, note, px0, body_y, pw_inner, body_h, note_col);

    const std::vector<RectF> hints = DrawPromptHints(cv, l.foot, kFootHints, prompt_style, s * 0.88f);
    l.hint_default = hints[0];
    l.hint_back = hints[2];
    const float left_max_w = std::max(0.0f, hints.front().x - l.foot.x - S(12));
    if (left_max_w >= S(56))
        DrawTextCenteredV(cv, kOrbitron700, std::max(9, int(std::round(S(12.5f)))), S(0.8f), "F9 CLOSES", l.foot.x,
                          l.foot.y, l.foot.h, kMute, left_max_w);
    if (out_layout) *out_layout = std::move(l);
}

namespace {

void SwitchSettingsTab(SettingsScreenState& st, int count, int step) {
    st.tab = ((st.tab + step) % count + count) % count;
    st.sel = 0;
    st.scroll = 0;
    st.binding = -1;
    st.sliding = false;
    st.sliding_row = -1;
}

void StepSettingsRow(SettingsScreenState& st, const ActiveTab& cur, int step) {
    if (st.sel < 0 || st.sel >= int(cur.rows.size())) return;
    const CatalogRow& row = *cur.rows[std::size_t(st.sel)];
    if (row.kind == SettingKind::kKey) {
        st.binding = st.sel;
        st.binding_armed = false;
        st.binding_until = st.tick + 6 * 60;
        return;
    }
    if (row.kind == SettingKind::kSlider) {
        // (a slider stops at its ends, not round to the other)
        const int now = std::atoi(CurrentSettingValue(row).c_str());
        const int snapped =
            row.min_val + int(std::lround(float(now + step * row.step_val - row.min_val) / float(row.step_val))) * row.step_val;
        const int next = std::clamp(snapped, row.min_val, row.max_val);
        if (next != now) ApplySetting(row, std::to_string(next));
        return;
    }
    if (row.kind == SettingKind::kChoice && row.value_count > 0) {
        const std::string now = CurrentSettingValue(row);
        int at = 0;
        for (int i = 0; i < row.value_count; ++i)
            if (now == row.values[i]) at = i;
        ApplySetting(row, row.values[((at + step) % row.value_count + row.value_count) % row.value_count]);
    }
}

void ResetSettingsTab(SettingsScreenState& st, const ActiveTab& cur) {
    // As the launcher's defaults(): every row of the tab, hidden ones too, but not the mods screen's.
    for (int i = 0; i < cur.tab->row_count; ++i) {
        const CatalogRow& r = cur.tab->rows[i];
        if (!(r.screen && r.screen[0]) && r.kind != SettingKind::kPath) ResetSetting(r);
    }
    FlashState(st, std::string(cur.tab->title) + " settings are back to their defaults.");
    std::fprintf(stderr, "[settings] reset tab %s\n", cur.tab->title);
}

void ResetSettingsRow(SettingsScreenState& st, const ActiveTab& cur) {
    if (st.sel >= int(cur.rows.size())) {
        ResetSettingsTab(st, cur);
        return;
    }
    const CatalogRow& row = *cur.rows[std::size_t(st.sel)];
    ResetSetting(row);
    FlashState(st, std::string(row.label) + " reset to default.");
}

/* A key awaited for a KEYBOARD row: the first one down once all were let go; Esc, six
   seconds or a right click leave it as it was. */
void AwaitSettingsKeyBinding(SettingsScreenState& st, const ActiveTab& cur, bool cancel) {
    if (st.binding < 0 || st.binding >= int(cur.rows.size())) {
        st.binding = -1;
        return;
    }
    const CatalogRow& row = *cur.rows[std::size_t(st.binding)];
    if (cancel || st.tick > st.binding_until) {
        st.binding = -1;
        return;
    }
    if (!(ps2host::WindowFocused() || ps2host::KeysScripted())) return;
    if (!st.binding_armed) {
        st.binding_armed = !ps2host::bindings::AnyKeyDown();
        return;
    }
    if (ps2host::HostKeyDown(VK_ESCAPE)) {
        st.binding = -1;
        return;
    }
    for (int vk : ps2host::bindings::BindableKeys()) {
        if (!ps2host::HostKeyDown(vk)) continue;
        const char* name = ps2host::bindings::KeyName(vk);
        if (const int input = BindInput(row); input >= 0) {
            ps2host::bindings::SetGameKey(input, vk);       // (a key another input had: swapped, saved)
            layered::NotifyMenuKeysChanged(ps2host::bindings::GameKeys());
        } else {
            // A purge key (purge.cpp reads the setting): clear any other purge row using the same key.
            const char* bound = name ? name : "NONE";
            if (std::strcmp(bound, "NONE") != 0) {
                for (int i = 0; i < cur.tab->row_count; ++i) {
                    const CatalogRow& other = cur.tab->rows[i];
                    if (other.kind == SettingKind::kKey && BindInput(other) < 0 &&
                        std::strcmp(other.key, row.key) != 0 && CurrentSettingValue(other) == bound) {
                        ps2host::SetSetting(other.key, "NONE");
                    }
                }
            }
            ps2host::SetSetting(row.key, bound);
        }
        FlashState(st, std::string(row.label) + " bound to " + (name ? name : "KEY") + ".");
        std::fprintf(stderr, "[settings] %s = %s\n", row.key, name ? name : "?");
        st.binding = -1;
        return;
    }
}

}  // namespace

bool HandleSettingsInput(SettingsScreenState& st, const SettingsLayout& l, const std::array<bool, kNavInputs>& edge,
                         const std::array<bool, kNavInputs>& repeated, bool has_mouse, float mx, float my, u32 m_held,
                         u32 m_pressed, float m_wheel, bool m_moved) {
    const std::vector<ActiveTab> tabs = BuildSettingsTabs();
    if (tabs.empty()) return edge[kBack];
    st.tab = std::clamp(st.tab, 0, int(tabs.size()) - 1);
    const ActiveTab& cur = tabs[std::size_t(st.tab)];
    const int row_count = int(cur.rows.size());
    st.sel = std::clamp(st.sel, 0, row_count);

    if (has_mouse && (m_pressed != 0 || m_moved || m_wheel != 0.0f)) layered::NotifyKeyboardMouseActivity();
    if (st.binding >= 0) {      // (the keys are the binding's until it is made, Esc too)
        AwaitSettingsKeyBinding(st, cur, edge[kBack] || (has_mouse && (m_pressed & 4u)));
        return false;
    }
    if (edge[kBack]) return true;

    const int nav_count = row_count + 1;        // (the last: RESET TAB)
    if (repeated[kUp]) st.sel = (st.sel + nav_count - 1) % nav_count;
    if (repeated[kDown]) st.sel = (st.sel + 1) % nav_count;
    // (held, only a slider steps again: a choice would rebuild the swapchain ten times a second)
    const auto& lr = st.sel < row_count && cur.rows[std::size_t(st.sel)]->kind == SettingKind::kSlider ? repeated : edge;
    if (lr[kLeft]) StepSettingsRow(st, cur, -1);
    if (lr[kRight]) StepSettingsRow(st, cur, +1);
    if (edge[kAccept]) {
        if (st.sel >= row_count) ResetSettingsTab(st, cur);
        else StepSettingsRow(st, cur, +1);
    }
    if (edge[kDefault]) ResetSettingsRow(st, cur);
    if (edge[kTabBefore]) SwitchSettingsTab(st, int(tabs.size()), -1);
    if (edge[kTabAfter]) SwitchSettingsTab(st, int(tabs.size()), +1);

    if (!has_mouse || l.tab_rects.size() != tabs.size()) return false;     // (no layout drawn for these tabs yet)
    if (m_pressed & 4u) return true;

    auto apply_slider_at_x = [&](int row_idx) {
        if (row_idx < 0 || row_idx >= row_count) return;
        const CatalogRow& r = *cur.rows[std::size_t(row_idx)];
        if (r.kind != SettingKind::kSlider) return;
        const float frac = std::clamp((mx - l.slider_x0) / std::max(1.0f, l.slider_x1 - l.slider_x0), 0.0f, 1.0f);
        const float raw = float(r.min_val) + frac * float(r.max_val - r.min_val);
        const int next = std::clamp(r.min_val + int(std::lround((raw - float(r.min_val)) / float(r.step_val))) * r.step_val,
                                    r.min_val, r.max_val);
        if (std::to_string(next) != CurrentSettingValue(r)) ApplySetting(r, std::to_string(next));
    };

    // A slider's bar dragged: on while the button is held, off the bar too.
    if (st.sliding) {
        st.sliding = (m_held & 1u) != 0;
        if (st.sliding) {
            apply_slider_at_x(st.sliding_row);
            return false;
        }
        st.sliding_row = -1;
    }

    if (m_wheel != 0.0f && row_count > l.visible) {
        st.scroll = std::clamp(st.scroll - int(std::lround(m_wheel)), 0, std::max(0, row_count - l.visible));
        // (RESET TAB too: left there, the redraw would scroll back down to it)
        st.sel = std::clamp(st.sel, st.scroll, std::min(row_count - 1, st.scroll + l.visible - 1));
    }

    if (mx < 0 || my < 0 || mx >= float(l.w) || my >= float(l.h)) return false;

    const bool clicked = (m_pressed & 1u) != 0;
    if (clicked) {
        if (l.l1_btn.Contains(mx, my)) {
            SwitchSettingsTab(st, int(tabs.size()), -1);
            return false;
        }
        if (l.r1_btn.Contains(mx, my)) {
            SwitchSettingsTab(st, int(tabs.size()), +1);
            return false;
        }
        for (int i = 0; i < int(l.tab_rects.size()); ++i) {
            if (l.tab_rects[std::size_t(i)].Contains(mx, my)) {
                if (i != st.tab) SwitchSettingsTab(st, int(tabs.size()), i - st.tab);
                return false;
            }
        }
        if (l.hint_back.Contains(mx, my)) return true;
        if (l.hint_default.Contains(mx, my)) {
            ResetSettingsRow(st, cur);
            return false;
        }
    }

    if (l.reset_btn.Contains(mx, my)) {
        if (m_moved || clicked) st.sel = row_count;
        if (clicked) ResetSettingsTab(st, cur);
        return false;
    }

    if (l.rows_area.Contains(mx, my)) {
        const int r = st.scroll + int((my - l.rows_area.y) / l.row_h);
        if (r < 0 || r >= row_count || r >= st.scroll + l.visible) return false;
        if (m_moved) st.sel = r;
        if (!clicked) return false;
        st.sel = r;
        const CatalogRow& row = *cur.rows[std::size_t(r)];
        if (row.kind == SettingKind::kSlider && mx >= l.slider_x0 - 6.0f * l.s && mx <= l.slider_x1 + 6.0f * l.s) {
            st.sliding = true;
            st.sliding_row = r;
            apply_slider_at_x(r);
        } else {
            // the value's arrows: back on the left one, on elsewhere
            const bool back = row.kind != SettingKind::kKey && mx >= l.val_x && mx < l.val_x + l.arrow_w + 6.0f * l.s;
            StepSettingsRow(st, cur, back ? -1 : +1);
        }
    }
    return false;
}

}  // namespace layered::ui

// ------------------------------------------------------------------ The in-game panel

namespace layered {
namespace {

struct InGamePanelState {
    bool open = false;
    bool releasing = false;         // closed, the game's input held back until the keys are let go
    ui::SettingsScreenState ui;
    ui::SettingsLayout layout;      // the last drawn (the mouse's)
    std::string last_draw_key;
};

InGamePanelState g_st;

/* A full-height side panel docked left (3:4, at most 45% of the window's width), the
   live game beside it to compare a change with. */
void ComputePanelStage(int ww, int wh, int* out_w, int* out_h) {
    const int h = std::max(240, wh);
    const int ideal_w = int(std::round(float(h) * 0.75f));
    const int max_side_w = int(std::round(float(ww) * 0.45f));
    const int min_w = std::min(std::max(1, ww), 320);
    *out_w = std::clamp(std::min(ideal_w, max_side_w), min_w, std::max(min_w, ww));
    *out_h = h;
}

void RenderPanel(int ww, int wh, std::vector<u32>* pixels, int* pw, int* ph) {
    ComputePanelStage(ww, wh, pw, ph);
    *pixels = ui::GetSidePanelBackdrop(*pw, *ph);
    ui::Canvas cv{*pw, *ph, pixels};
    ui::RenderSettingsOnCanvas(cv, g_st.ui, &g_st.layout);
}

void DrawIfNeeded(bool force = false) {
    u32 ww = 1280, wh = 720;
    ps2host::WindowPixelSize(&ww, &wh);
    const std::vector<ui::ActiveTab> tabs = ui::BuildSettingsTabs();
    if (tabs.empty()) return;
    const ui::ActiveTab& cur = tabs[std::size_t(std::clamp(g_st.ui.tab, 0, int(tabs.size()) - 1))];

    // Drawn again only when what it shows changed (a setting changed elsewhere, F11, too).
    const bool flash_active = !g_st.ui.flash.empty() && g_st.ui.tick <= g_st.ui.flash_until;
    std::string key = std::to_string(g_st.ui.tab) + "/" + std::to_string(g_st.ui.sel) + "/" +
                      std::to_string(g_st.ui.scroll) + "/" + std::to_string(g_st.ui.binding) + "/" +
                      std::to_string(ww) + "x" + std::to_string(wh) + "/" + std::to_string(tabs.size()) + "/" +
                      std::to_string(cur.rows.size()) + "/" + (flash_active ? g_st.ui.flash : "");
    for (const ui::CatalogRow* r : cur.rows) key += "|" + ui::CurrentSettingValue(*r);
    if (!force && key == g_st.last_draw_key) return;
    g_st.last_draw_key = key;

    std::vector<u32> pixels;
    int pw = 0, ph = 0;
    RenderPanel(int(ww), int(wh), &pixels, &pw, &ph);
    // PS2HOST_PANEL_DUMP=<dir>: each picture drawn, as pc_menu.cpp's (a scripted run's look at it).
    if (static const char* dump = std::getenv("PS2HOST_PANEL_DUMP"); dump && *dump) {
        static int n = 0;
        char name[32];
        std::snprintf(name, sizeof name, "panel_%03d.bmp", n++);
        ui::WriteBmp((std::filesystem::u8path(dump) / name).u8string(), pixels, u32(pw), u32(ph));
    }
    ps2host::SetWindowPanel(std::move(pixels), u32(pw), u32(ph), ps2host::WindowPanelAlign::kLeftDock);
}

void ClosePanel() {
    g_st.open = false;
    g_st.ui.binding = -1;
    g_st.ui.sliding = false;
    g_st.ui.sliding_row = -1;
    g_st.last_draw_key.clear();
    ps2host::SetWindowPanel({}, 0, 0);
    std::fprintf(stderr, "[settings] closed\n");
}

void OpenPanel() {
    if (g_st.open) return;
    g_st.open = true;
    layered::ReleaseMouseCapture();
    g_st.ui.binding = -1;
    g_st.ui.sliding = false;
    g_st.ui.sliding_row = -1;
    g_st.ui.flash.clear();
    ps2host::PanelMouseState stale;     // (the clicks and wheel piled up in play, not the panel's)
    ps2host::TakePanelMouse(&stale);
    std::fprintf(stderr, "[settings] open\n");
    DrawIfNeeded(true);
}

bool SettingsPanelOpen() { return g_st.open || g_st.releasing; }

void UpdateSettingsPanel() {
    ++g_st.ui.tick;
    static std::array<bool, ui::kNavInputs> before{};
    static std::array<std::chrono::steady_clock::time_point, ui::kNavInputs> next_repeat{};
    const auto now_tp = std::chrono::steady_clock::now();
    const std::array<bool, ui::kNavInputs> now = ui::ReadNavInputs();
    const bool was_open = g_st.open;

    // Each input on its press, then held: again after 340 ms, every 95 ms.
    std::array<bool, ui::kNavInputs> edge{};
    std::array<bool, ui::kNavInputs> repeated{};
    for (int i = 0; i < ui::kNavInputs; ++i) {
        edge[i] = now[i] && !before[i];
        if (edge[i]) {
            next_repeat[i] = now_tp + std::chrono::milliseconds(340);
            repeated[i] = true;
        } else if (now[i] && now_tp >= next_repeat[i]) {
            next_repeat[i] = now_tp + std::chrono::milliseconds(95);
            repeated[i] = true;
        }
    }

    if (edge[ui::kToggle]) {
        if (g_st.open) ClosePanel();
        else OpenPanel();
    } else if (g_st.open) {
        ps2host::PanelMouseState m;
        const bool has_mouse = ps2host::TakePanelMouse(&m) && m.over;
        // (docked at the window's left top: its pixels are the panel's)
        if (ui::HandleSettingsInput(g_st.ui, g_st.layout, edge, repeated, has_mouse, m.px, m.py, m.held, m.pressed,
                                    m.wheel, m.moved))
            ClosePanel();
    }

    before = now;
    if (!g_st.open && was_open) g_st.releasing = true;
    if (g_st.releasing) g_st.releasing = std::find(now.begin(), now.end(), true) != now.end();
    if (g_st.open) DrawIfNeeded();
}

}  // namespace

void RegisterSettingsPanel() {
    ps2host::CustomPcMenu menu;
    menu.update = UpdateSettingsPanel;
    menu.open = SettingsPanelOpen;
    menu.show = OpenPanel;
    ps2host::SetCustomPcMenu(menu);
}

bool DumpSettingsPanel(const std::string& dir) {
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::u8path(dir), ec);
    // (as RegisterCommonOverrides and gpu_bridge's OpenTexturePack do in game: the HD rows, saved state)
    ps2host::texture_pack::SetUpscaleAvailable(true);
    ps2host::texture_pack::SetUpscaleEnabled(ps2host::SettingOn("hd_textures", true));
    const std::vector<ui::ActiveTab> tabs = ui::BuildSettingsTabs();
    struct Shot {
        std::string name;
        int tab, sel, binding;
        const char* flash;
    };
    std::vector<Shot> shots;
    for (int t = 0; t < int(tabs.size()); ++t) shots.push_back({ui::ToLower(tabs[std::size_t(t)].tab->title), t, 0, -1, ""});
    for (int t = 0; t < int(tabs.size()); ++t) {
        if (tabs[std::size_t(t)].tab->id == std::string("keyboard")) shots.push_back({"keyboard_binding", t, 4, 4, ""});
        if (tabs[std::size_t(t)].tab->id == std::string("display"))
            shots.push_back({"display_reset", t, int(tabs[std::size_t(t)].rows.size()), -1,
                             "DISPLAY settings are back to their defaults."});
    }
    bool ok = !shots.empty();
    for (const auto& [ww, wh] : {std::pair{1280, 720}, std::pair{1920, 1080}}) {
        for (const Shot& shot : shots) {
            g_st.ui = {};
            g_st.ui.tab = shot.tab;
            g_st.ui.sel = shot.sel;
            g_st.ui.binding = shot.binding;
            g_st.ui.flash = shot.flash;
            g_st.ui.flash_until = 1;
            std::vector<u32> pixels;
            int pw = 0, ph = 0;
            RenderPanel(ww, wh, &pixels, &pw, &ph);
            const std::string path = (std::filesystem::u8path(dir) /
                                      ("settings_" + std::to_string(ww) + "x" + std::to_string(wh) + "_" + shot.name + ".bmp"))
                                         .u8string();
            const bool wrote = ui::WriteBmp(path, pixels, u32(pw), u32(ph));
            ok = wrote && ok;
            std::fprintf(stderr, "[settings] %s %s\n", wrote ? "wrote" : "could not write", path.c_str());
        }
    }
    return ok;
}

}  // namespace layered
