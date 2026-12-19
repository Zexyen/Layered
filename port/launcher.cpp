#include "launcher.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include "stb_easy_font.h"

#include "ps2host/disc.h"
#include "ps2host/run.h"
#include "ps2host/settings.h"

namespace layered {
namespace {

constexpr int kW = 1280;
constexpr int kH = 720;

constexpr u32 RGBA(u8 r, u8 g, u8 b, u8 a = 255) {
    // ps2host::PresentLauncherFrame expects BGRA8 little-endian (0xAARRGGBB).
    return (u32(a) << 24) | (u32(r) << 16) | (u32(g) << 8) | u32(b);
}

struct Rect {
    int x, y, w, h;
    bool Contains(float px, float py) const {
        return px >= float(x) && px < float(x + w) && py >= float(y) && py < float(y + h);
    }
};

void FillRect(std::vector<u32>& fb, int x, int y, int w, int h, u32 color) {
    const int x0 = std::max(0, x);
    const int y0 = std::max(0, y);
    const int x1 = std::min(kW, x + w);
    const int y1 = std::min(kH, y + h);
    for (int py = y0; py < y1; ++py) {
        u32* row = fb.data() + py * kW;
        for (int px = x0; px < x1; ++px) row[px] = color;
    }
}

void StrokeRect(std::vector<u32>& fb, int x, int y, int w, int h, int thickness, u32 color) {
    FillRect(fb, x, y, w, thickness, color);
    FillRect(fb, x, y + h - thickness, w, thickness, color);
    FillRect(fb, x, y, thickness, h, color);
    FillRect(fb, x + w - thickness, y, thickness, h, color);
}

void DrawText(std::vector<u32>& fb, int x, int y, const std::string& text, float scale, u32 color) {
    if (text.empty()) return;
    static char vbuf[64 * 1024];
    int quads = stb_easy_font_print(0.0f, 0.0f, const_cast<char*>(text.c_str()), nullptr, vbuf, sizeof(vbuf));
    struct Vertex {
        float x, y, z;
        unsigned char c[4];
    };
    const auto* verts = reinterpret_cast<const Vertex*>(vbuf);
    for (int q = 0; q < quads; ++q) {
        const Vertex& v0 = verts[q * 4 + 0];
        const Vertex& v2 = verts[q * 4 + 2];
        const int rx0 = x + int(std::floor(v0.x * scale));
        const int ry0 = y + int(std::floor(v0.y * scale));
        const int rx1 = x + int(std::ceil(v2.x * scale));
        const int ry1 = y + int(std::ceil(v2.y * scale));
        FillRect(fb, rx0, ry0, std::max(1, rx1 - rx0), std::max(1, ry1 - ry0), color);
    }
}

std::string TruncatePath(const std::string& s, std::size_t max_chars) {
    if (s.size() <= max_chars) return s;
    return "..." + s.substr(s.size() - (max_chars - 3));
}

struct GameCardState {
    const GameSpec* spec = nullptr;
    std::string disc_path;
    bool verified = false;
    std::string status_msg;
};

void RefreshCard(GameCardState& card, const std::string& player_dir, const std::string& exe_dir) {
    if (!card.spec) return;
    std::string candidate = ps2host::Setting(card.spec->disc_setting);
    if (!candidate.empty()) {
        std::filesystem::path p(candidate);
        if (p.is_relative() && !exe_dir.empty()) {
            candidate = (std::filesystem::path(exe_dir) / p).lexically_normal().string();
        }
    }
    if (candidate.empty()) {
        candidate = DiscoverDiscForGame(*card.spec, player_dir, exe_dir);
    }
    card.disc_path = candidate;
    card.verified = false;
    card.status_msg.clear();
    if (card.disc_path.empty()) {
        card.status_msg = "NO DISC CONFIGURED";
        return;
    }
    std::string problem;
    if (VerifyDiscForGame(*card.spec, card.disc_path, &problem)) {
        card.verified = true;
        card.status_msg = "VERIFIED (" + std::string(card.spec->executable) + ")";
        ps2host::SetSetting(card.spec->disc_setting, card.disc_path);
    } else {
        card.status_msg = problem.empty() ? "INVALID DISC" : problem;
    }
}

bool RunUnifiedLauncher(ps2host::LauncherContext* ctx) {
    const auto& games = AvailableGames();
    if (games.empty()) return false;

    std::vector<GameCardState> cards;
    cards.reserve(games.size());
    for (const auto& g : games) {
        GameCardState card;
        card.spec = &g;
        RefreshCard(card, ctx->player_dir, ctx->exe_dir);
        cards.push_back(std::move(card));
    }

    // Default selection: last_game setting, else first verified game, else index 0.
    int selected = 0;
    const std::string last = ps2host::Setting("last_game");
    bool matched_last = false;
    for (int i = 0; i < int(cards.size()); ++i) {
        if (last == cards[i].spec->slug) {
            selected = i;
            matched_last = true;
            break;
        }
    }
    if (!matched_last) {
        for (int i = 0; i < int(cards.size()); ++i) {
            if (cards[i].verified) {
                selected = i;
                break;
            }
        }
    }

    ps2host::BeginLauncherWindow("Layered // Armored Core 3 & Silent Line", 16.0f / 9.0f);

    std::vector<u32> fb(kW * kH, RGBA(10, 14, 18));
    bool prev_left = false, prev_right = false, prev_enter = false, prev_esc = false, prev_b = false;

    while (ps2host::PumpLauncherWindow()) {
        u32 win_w = kW, win_h = kH;
        ps2host::WindowPixelSize(&win_w, &win_h);
        ps2host::PanelMouseState mouse{};
        const bool has_mouse = ps2host::TakePanelMouse(&mouse) && mouse.over;
        const float mx = (win_w > 0) ? (mouse.px * float(kW) / float(win_w)) : -1.0f;
        const float my = (win_h > 0) ? (mouse.py * float(kH) / float(win_h)) : -1.0f;
        const bool clicked = has_mouse && ((mouse.pressed & 1u) != 0);

        const bool focused = ps2host::WindowFocused();
        const bool key_left = focused && ps2host::HostKeyDown(0x25);
        const bool key_right = focused && ps2host::HostKeyDown(0x27);
        const bool key_enter = focused && ps2host::HostKeyDown(0x0D);
        const bool key_esc = focused && ps2host::HostKeyDown(0x1B);
        const bool key_b = focused && ps2host::HostKeyDown(0x42);

        const bool edge_left = key_left && !prev_left;
        const bool edge_right = key_right && !prev_right;
        const bool edge_enter = key_enter && !prev_enter;
        const bool edge_esc = key_esc && !prev_esc;
        const bool edge_b = key_b && !prev_b;
        prev_left = key_left;
        prev_right = key_right;
        prev_enter = key_enter;
        prev_esc = key_esc;
        prev_b = key_b;

        if (edge_esc) return false;
        if (edge_left && selected > 0) --selected;
        if (edge_right && selected + 1 < int(cards.size())) ++selected;

        // Layout
        const int card_w = 540;
        const int card_h = 340;
        const int gap = 48;
        const int total_w = int(cards.size()) * card_w + std::max(0, int(cards.size()) - 1) * gap;
        const int start_x = (kW - total_w) / 2;
        const int card_y = 175;

        const Rect browse_btn{start_x, 560, 260, 56};
        const Rect sortie_btn{start_x + total_w - 300, 560, 300, 56};
        const Rect folder_btn{start_x + 280, 560, 240, 56};

        for (int i = 0; i < int(cards.size()); ++i) {
            const Rect r{start_x + i * (card_w + gap), card_y, card_w, card_h};
            if (clicked && r.Contains(mx, my)) selected = i;
        }

        auto& active = cards[selected];
        bool trigger_browse = edge_b || (clicked && browse_btn.Contains(mx, my));
        bool trigger_sortie = edge_enter || (clicked && sortie_btn.Contains(mx, my));
        bool trigger_folder = clicked && folder_btn.Contains(mx, my);

        if (trigger_folder && !ctx->player_dir.empty()) {
            ps2host::OpenFolderWithOs(ctx->player_dir);
        }

        if (trigger_browse) {
            const std::string picked = ps2host::BrowseForDisc(
                std::string("Select ") + active.spec->title + " disc image (.chd / .iso / .cue)");
            if (!picked.empty()) {
                std::string problem;
                if (VerifyDiscForGame(*active.spec, picked, &problem)) {
                    active.disc_path = picked;
                    active.verified = true;
                    active.status_msg = "VERIFIED (" + std::string(active.spec->executable) + ")";
                    ps2host::SetSetting(active.spec->disc_setting, picked);
                } else {
                    // Check if the user selected the *other* game's disc and assign it helpfully.
                    bool assigned_other = false;
                    for (int i = 0; i < int(cards.size()); ++i) {
                        if (i == selected) continue;
                        if (VerifyDiscForGame(*cards[i].spec, picked, nullptr)) {
                            cards[i].disc_path = picked;
                            cards[i].verified = true;
                            cards[i].status_msg = "VERIFIED (" + std::string(cards[i].spec->executable) + ")";
                            ps2host::SetSetting(cards[i].spec->disc_setting, picked);
                            selected = i;
                            assigned_other = true;
                            break;
                        }
                    }
                    if (!assigned_other) {
                        active.disc_path = picked;
                        active.verified = false;
                        active.status_msg = problem.empty() ? "WRONG DISC IMAGE" : problem;
                    }
                }
            }
        }

        if (trigger_sortie && cards[selected].verified) {
            const auto& chosen = cards[selected];
            ps2host::SetSetting("last_game", chosen.spec->slug);
            ActivateGame(*chosen.spec, ctx->player_dir, ctx->exe_dir);
            ctx->disc_path = chosen.disc_path;
            ctx->game_title = chosen.spec->title;
            ctx->game_executable = chosen.spec->executable;
            ctx->game_sha256 = chosen.spec->sha256;
            return true;
        }

        // Render frame
        std::fill(fb.begin(), fb.end(), RGBA(11, 15, 20));
        FillRect(fb, 0, 0, kW, 96, RGBA(17, 23, 30));
        FillRect(fb, 0, 96, kW, 2, RGBA(74, 158, 196));

        DrawText(fb, 64, 24, "LAYERED", 4.0f, RGBA(230, 242, 248));
        DrawText(fb, 290, 38, "NEST PROGRAM  //  ARMORED CORE 3 & SILENT LINE", 2.0f, RGBA(130, 175, 198));
        DrawText(fb, kW - 220, 38, "v" LAYERED_VERSION, 2.0f, RGBA(120, 145, 162));

        DrawText(fb, start_x, 128, "SELECT OPERATION  (LEFT/RIGHT OR CLICK, ENTER TO SORTIE, B TO BROWSE DISC)",
                 1.6f, RGBA(155, 178, 194));

        for (int i = 0; i < int(cards.size()); ++i) {
            const auto& c = cards[i];
            const Rect r{start_x + i * (card_w + gap), card_y, card_w, card_h};
            const bool is_sel = (i == selected);
            const bool is_hov = has_mouse && r.Contains(mx, my);

            const u32 bg = is_sel ? RGBA(22, 34, 46) : (is_hov ? RGBA(18, 26, 35) : RGBA(15, 21, 28));
            const u32 border = is_sel ? RGBA(84, 190, 235) : RGBA(52, 68, 82);
            FillRect(fb, r.x, r.y, r.w, r.h, bg);
            StrokeRect(fb, r.x, r.y, r.w, r.h, is_sel ? 3 : 1, border);

            // Top accent bar
            FillRect(fb, r.x + 20, r.y + 20, r.w - 40, 4,
                     is_sel ? RGBA(84, 190, 235) : RGBA(48, 66, 80));

            DrawText(fb, r.x + 24, r.y + 42, c.spec->short_name, 3.0f,
                     is_sel ? RGBA(242, 248, 252) : RGBA(190, 206, 218));
            DrawText(fb, r.x + 24, r.y + 84, c.spec->subtitle, 1.8f, RGBA(130, 165, 188));

            const u32 badge_bg = c.verified ? RGBA(24, 78, 56) : RGBA(88, 36, 36);
            const u32 badge_fg = c.verified ? RGBA(140, 240, 190) : RGBA(245, 160, 160);
            FillRect(fb, r.x + 24, r.y + 132, r.w - 48, 36, badge_bg);
            DrawText(fb, r.x + 36, r.y + 143, c.status_msg, 1.6f, badge_fg);

            DrawText(fb, r.x + 24, r.y + 190, "DISC IMAGE:", 1.5f, RGBA(120, 145, 162));
            DrawText(fb, r.x + 24, r.y + 214,
                     c.disc_path.empty() ? "(not set - click BROWSE DISC)" : TruncatePath(c.disc_path, 48),
                     1.5f, RGBA(210, 222, 230));

            char fn_buf[96];
            std::snprintf(fn_buf, sizeof(fn_buf), "LIFTED FUNCTIONS: %zu", c.spec->function_count);
            DrawText(fb, r.x + 24, r.y + 266, fn_buf, 1.5f, RGBA(120, 148, 168));
            DrawText(fb, r.x + 24, r.y + 292,
                     c.spec->id == GameId::kAc3 ? "IOP AUDIO: FSIOPSND / FSIOPAPM / ACIOPSS"
                                                : "IOP AUDIO: FSSD v2 (ADS / EVAG / SYTH)",
                     1.4f, RGBA(110, 136, 154));
        }

        // Action buttons
        auto draw_button = [&](const Rect& r, const std::string& label, bool primary, bool enabled) {
            const bool hov = has_mouse && r.Contains(mx, my) && enabled;
            u32 bg = RGBA(24, 34, 44);
            u32 bd = RGBA(72, 96, 114);
            u32 fg = RGBA(220, 232, 240);
            if (primary) {
                bg = enabled ? (hov ? RGBA(56, 152, 196) : RGBA(38, 122, 164)) : RGBA(30, 38, 46);
                bd = enabled ? RGBA(120, 214, 250) : RGBA(54, 64, 74);
                fg = enabled ? RGBA(255, 255, 255) : RGBA(110, 122, 132);
            } else if (hov) {
                bg = RGBA(34, 48, 62);
                bd = RGBA(110, 175, 205);
            }
            FillRect(fb, r.x, r.y, r.w, r.h, bg);
            StrokeRect(fb, r.x, r.y, r.w, r.h, 2, bd);
            DrawText(fb, r.x + 22, r.y + 20, label, 2.0f, fg);
        };

        draw_button(browse_btn, "BROWSE DISC [B]", false, true);
        draw_button(folder_btn, "OPEN DATA DIR", false, !ctx->player_dir.empty());
        draw_button(sortie_btn, "SORTIE  [ENTER]", true, cards[selected].verified);

        DrawText(fb, start_x, 650,
                 "SHARED MEMORY CARD: " + (ctx->player_dir.empty() ? "memcard/" : ctx->player_dir + "/memcard"),
                 1.4f, RGBA(108, 130, 146));

        ps2host::PresentLauncherFrame(fb.data(), kW, kH);
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }

    return false;
}

}  // namespace

std::string DiscoverDiscForGame(const GameSpec& spec, const std::string& player_dir,
                                const std::string& exe_dir) {
    auto scan = [&](const std::filesystem::path& dir) -> std::string {
        if (dir.empty()) return {};
        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            std::string ext = entry.path().extension().string();
            for (char& ch : ext) ch = char(std::tolower(static_cast<unsigned char>(ch)));
            if ((ext == ".chd" || ext == ".iso" || ext == ".cue" || ext == ".bin") &&
                VerifyDiscForGame(spec, entry.path().string())) {
                return entry.path().string();
            }
        }
        return {};
    };

    std::string found = scan(player_dir);
    if (found.empty() && exe_dir != player_dir) found = scan(exe_dir);
    if (found.empty()) {
        std::error_code ec;
        const auto cwd = std::filesystem::current_path(ec);
        if (!ec && cwd != player_dir && cwd != exe_dir) found = scan(cwd);
    }
#if defined(__linux__) && !defined(__ANDROID__)
    if (found.empty()) {
        if (const char* appimage = std::getenv("APPIMAGE"); appimage && *appimage) {
            found = scan(std::filesystem::path(appimage).parent_path());
        }
    }
#endif
    return found;
}

void RegisterUnifiedLauncher() {
    ps2host::SetCustomLauncher({&RunUnifiedLauncher});
}

}  // namespace layered
