/*
 * Layered: the in-window Affogato launcher (registered with ps2host as the
 * custom launcher). Picks Armored Core 3 or Silent Line, keeps a disc image
 * for each (the disc_ac3 / disc_ac3sl settings) checked against the game's
 * boot executable SHA-256, and starts the chosen one.
 *
 * The look is Deimos's native Affogato launcher (games/ac2aa/port/launcher.cpp)
 * in Layered's brand: the same 1280x720 stage rendered at the window's own
 * 16:9 pixel size, tunnel backdrop, chamfered panels and Orbitron/Rajdhani
 * fonts (affogato_ui.h), with the Layered icon and mission patch.
 */

#include "launcher.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "affogato_ui.h"

#include "ps2host/disc.h"
#include "ps2host/platform.h"
#include "ps2host/run.h"
#include "ps2host/settings.h"

#include "stb_image.h"

namespace layered {
namespace {

#include "launcher_art.inc"

constexpr int kDesignW = 1280;
constexpr int kDesignH = 720;
constexpr int kMinStageW = 640;
constexpr int kMinStageH = 360;
constexpr int kMaxStageW = 3840;
constexpr int kMaxStageH = 2160;

/* Matches the 16:9 viewport computed by VulkanDisplay/D3D11Display so the
   presented launcher buffer maps 1:1 to display pixels (up to 4K). */
void ComputeLauncherStage(u32 ww, u32 wh, int* out_w, int* out_h) {
    if (ww == 0 || wh == 0) {
        *out_w = kDesignW;
        *out_h = kDesignH;
        return;
    }
    constexpr float kAspect = float(kDesignW) / float(kDesignH);
    int dw = int(ww);
    int dh = int(wh);
    if (float(dw) > float(dh) * kAspect) dw = int(float(dh) * kAspect + 0.5f);
    else dh = int(float(dw) / kAspect + 0.5f);

    if (dw > kMaxStageW || dh > kMaxStageH) {
        const float down = std::min(float(kMaxStageW) / float(dw), float(kMaxStageH) / float(dh));
        dw = int(std::round(float(dw) * down));
        dh = int(std::round(float(dh) * down));
    } else if (dw < kMinStageW || dh < kMinStageH) {
        const float up = std::max(float(kMinStageW) / float(dw), float(kMinStageH) / float(dh));
        dw = int(std::round(float(dw) * up));
        dh = int(std::round(float(dh) * up));
    }
    *out_w = std::clamp(dw, kMinStageW, kMaxStageW);
    *out_h = std::clamp(dh, kMinStageH, kMaxStageH);
}

struct DecodedImage {
    int w = 0, h = 0;
    std::vector<u8> rgba;
};

/* Premultiplied RGBA resampler: area-averaged box filter when downscaling (keeps
   the 1024px/256px brand art crisp at 720p..4K), bilinear when upscaling. */
DecodedImage ResampleRgba(const DecodedImage& src, int dst_w, int dst_h) {
    DecodedImage out;
    if (src.rgba.empty() || src.w <= 0 || src.h <= 0 || dst_w <= 0 || dst_h <= 0) return out;
    if (src.w == dst_w && src.h == dst_h) return src;
    out.w = dst_w;
    out.h = dst_h;
    out.rgba.resize(std::size_t(dst_w) * std::size_t(dst_h) * 4u);
    const float scale_x = float(src.w) / float(dst_w);
    const float scale_y = float(src.h) / float(dst_h);
    const bool box = (scale_x > 1.0f || scale_y > 1.0f);
    for (int dy = 0; dy < dst_h; ++dy) {
        for (int dx = 0; dx < dst_w; ++dx) {
            float sum_w = 0.0f, sum_a = 0.0f, sum_r = 0.0f, sum_g = 0.0f, sum_b = 0.0f;
            auto take = [&](int ix, int iy, float w) {
                const u8* p = src.rgba.data() + (std::size_t(iy) * std::size_t(src.w) + std::size_t(ix)) * 4u;
                const float wa = w * float(p[3]) * (1.0f / 255.0f);
                sum_w += w;
                sum_a += wa;
                sum_r += float(p[0]) * wa;
                sum_g += float(p[1]) * wa;
                sum_b += float(p[2]) * wa;
            };
            if (box) {
                const float sy0 = float(dy) * scale_y, sy1 = float(dy + 1) * scale_y;
                const float sx0 = float(dx) * scale_x, sx1 = float(dx + 1) * scale_x;
                const int iy0 = std::clamp(int(std::floor(sy0)), 0, src.h - 1);
                const int iy1 = std::clamp(int(std::ceil(sy1)) - 1, iy0, src.h - 1);
                const int ix0 = std::clamp(int(std::floor(sx0)), 0, src.w - 1);
                const int ix1 = std::clamp(int(std::ceil(sx1)) - 1, ix0, src.w - 1);
                for (int iy = iy0; iy <= iy1; ++iy) {
                    const float wy = std::min(sy1, float(iy + 1)) - std::max(sy0, float(iy));
                    if (wy <= 0.0f) continue;
                    for (int ix = ix0; ix <= ix1; ++ix) {
                        const float wx = std::min(sx1, float(ix + 1)) - std::max(sx0, float(ix));
                        if (wx > 0.0f) take(ix, iy, wx * wy);
                    }
                }
            } else {
                const float sy = (float(dy) + 0.5f) * scale_y - 0.5f;
                const float sx = (float(dx) + 0.5f) * scale_x - 0.5f;
                const int iy0 = std::clamp(int(std::floor(sy)), 0, src.h - 1), iy1 = std::min(iy0 + 1, src.h - 1);
                const int ix0 = std::clamp(int(std::floor(sx)), 0, src.w - 1), ix1 = std::min(ix0 + 1, src.w - 1);
                const float fy = std::clamp(sy - float(iy0), 0.0f, 1.0f), fx = std::clamp(sx - float(ix0), 0.0f, 1.0f);
                take(ix0, iy0, (1.0f - fx) * (1.0f - fy));
                take(ix1, iy0, fx * (1.0f - fy));
                take(ix0, iy1, (1.0f - fx) * fy);
                take(ix1, iy1, fx * fy);
            }
            u8* d = out.rgba.data() + (std::size_t(dy) * std::size_t(dst_w) + std::size_t(dx)) * 4u;
            if (sum_w <= 1e-6f || sum_a <= 1e-6f) {
                d[0] = d[1] = d[2] = d[3] = 0;
            } else {
                d[0] = u8(std::clamp(sum_r / sum_a + 0.5f, 0.0f, 255.0f));
                d[1] = u8(std::clamp(sum_g / sum_a + 0.5f, 0.0f, 255.0f));
                d[2] = u8(std::clamp(sum_b / sum_a + 0.5f, 0.0f, 255.0f));
                d[3] = u8(std::clamp(sum_a / sum_w * 255.0f + 0.5f, 0.0f, 255.0f));
            }
        }
    }
    return out;
}

/* The Layered icon and mission patch (assets/icon.png, docs/brand/patch), decoded once
   and kept resampled at the size last drawn. */
struct BrandArt {
    DecodedImage icon, patch, icon_scaled, patch_scaled;
    bool loaded = false;

    void EnsureLoaded() {
        if (loaded) return;
        loaded = true;
        auto decode = [](const unsigned char* data, int size, DecodedImage* out) {
            int w = 0, h = 0, ch = 0;
            unsigned char* px = stbi_load_from_memory(data, size, &w, &h, &ch, 4);
            if (px && w > 0 && h > 0) {
                out->w = w;
                out->h = h;
                out->rgba.assign(px, px + std::size_t(w) * std::size_t(h) * 4u);
            }
            if (px) stbi_image_free(px);
        };
        decode(kArtIconPng, kArtIconPngSize, &icon);
        decode(kArtPatchPng, kArtPatchPngSize, &patch);
    }

    static const DecodedImage& At(const DecodedImage& src, DecodedImage& scaled, int sz) {
        if (sz <= 0 || src.rgba.empty()) return scaled;
        if (scaled.w != sz || scaled.h != sz) scaled = ResampleRgba(src, sz, sz);
        return scaled;
    }
    const DecodedImage& IconAt(int sz) { EnsureLoaded(); return At(icon, icon_scaled, sz); }
    const DecodedImage& PatchAt(int sz) { EnsureLoaded(); return At(patch, patch_scaled, sz); }
};

BrandArt& Art() {
    static BrandArt art;
    return art;
}

// ------------------------------------------------------------------ Disc verification

enum class DiscStatus { kMissing, kChecking, kNotFound, kWrongDisc, kBadHash, kUnreadable, kVerified };

struct DiscInfo {
    DiscStatus status = DiscStatus::kMissing;
    std::string path;
    u64 size = 0;
    bool has_size = false;
    std::string boot;
    std::string region;
    std::string sha256;
    std::string message;
};

std::string RegionForBoot(const std::string& boot) {
    if (boot.size() < 4) return "";
    const std::string p = ui::ToUpper(boot.substr(0, 4));
    if (p == "SLUS" || p == "SCUS") return "NTSC-U";
    if (p == "SLES" || p == "SCES") return "PAL";
    if (p == "SLPS" || p == "SLPM" || p == "SCPS") return "NTSC-J";
    return "";
}

const char* DiscStatusWord(DiscStatus st) {
    switch (st) {
        case DiscStatus::kVerified:   return "VERIFIED";
        case DiscStatus::kChecking:   return "CHECKING";
        case DiscStatus::kBadHash:    return "BAD DUMP";
        case DiscStatus::kMissing:    return "NOT SET";
        case DiscStatus::kNotFound:   return "NOT FOUND";
        case DiscStatus::kWrongDisc:  return "WRONG DISC";
        case DiscStatus::kUnreadable: return "UNREADABLE";
    }
    return "NOT SET";
}

ui::Rgba DiscStatusColor(DiscStatus st) {
    if (st == DiscStatus::kVerified) return ui::kOk;
    if (st == DiscStatus::kMissing || st == DiscStatus::kChecking) return ui::kAmber;
    return ui::kBad;
}

std::string MissingMessage(const GameSpec& spec) {
    return std::string("Choose your ") + spec.title + " disc image (.iso, .chd, or a .cue with its .bin).";
}

/* The disc at `path` checked as `spec`'s: SYSTEM.CNF's boot executable and its SHA-256. */
DiscInfo InspectDisc(const std::string& path, const GameSpec& spec) {
    DiscInfo info;
    info.path = path;
    info.message = MissingMessage(spec);
    if (path.empty()) return info;

    std::error_code ec;
    const std::filesystem::path fs_path = std::filesystem::u8path(path);
    if (!std::filesystem::is_regular_file(fs_path, ec)) {
        info.status = DiscStatus::kNotFound;
        info.message = "There's no file at that path.";
        return info;
    }
    const auto fsize = std::filesystem::file_size(fs_path, ec);
    if (!ec) {
        info.size = u64(fsize);
        info.has_size = true;
    }
    ps2host::Disc disc;
    if (!disc.Open(path)) {
        info.status = DiscStatus::kUnreadable;
        info.message = "This file isn't a disc image the launcher can read.";
        return info;
    }
    const std::string boot_path = disc.BootPath();
    if (boot_path.empty()) {
        info.status = DiscStatus::kWrongDisc;
        info.message = "This isn't a PlayStation 2 game disc (no SYSTEM.CNF BOOT2 line).";
        return info;
    }
    std::string boot = boot_path;
    if (const std::size_t semi = boot.find(';'); semi != std::string::npos) boot.resize(semi);
    while (!boot.empty() && (boot[0] == '\\' || boot[0] == '/')) boot.erase(0, 1);
    info.boot = boot;
    info.region = RegionForBoot(boot);
    if (ui::ToUpper(boot) != ui::ToUpper(spec.executable)) {
        const GameSpec* other = FindGameBySlug(boot);
        info.status = DiscStatus::kWrongDisc;
        info.message = "This is " + (other ? "the " + std::string(other->title) + " disc" : "another game's disc") +
                       " (" + boot + "). " + spec.title + " needs " + spec.executable + ".";
        return info;
    }
    std::vector<u8> elf;
    if (!disc.ReadFile(boot_path, &elf)) {
        info.status = DiscStatus::kWrongDisc;
        info.message = "This disc names " + boot + " in SYSTEM.CNF, but the file is missing.";
        return info;
    }
    info.sha256 = ps2host::Sha256Hex(elf.data(), elf.size());
    if (ui::ToUpper(info.sha256) != ui::ToUpper(spec.sha256)) {
        info.status = DiscStatus::kBadHash;
        info.message = "This " + boot + " image's checksum doesn't match (bad dump or unsupported revision; got " +
                       info.sha256.substr(0, 12) + "...).";
        return info;
    }
    info.status = DiscStatus::kVerified;
    info.message = "Verified: " + std::string(spec.title) + ", " + boot +
                   (info.region.empty() ? "." : " (" + info.region + ").");
    return info;
}

/* The game's saved disc (a relative one is the exe folder's, the game's working directory). */
std::string SavedDisc(const GameSpec& spec, const std::string& exe_dir) {
    std::string saved = ps2host::Setting(spec.disc_setting);
    if (saved.empty()) return saved;
    const std::filesystem::path p = std::filesystem::u8path(saved);
    if (p.is_relative() && !exe_dir.empty()) saved = (std::filesystem::u8path(exe_dir) / p).lexically_normal().u8string();
    return saved;
}

bool WriteBmp(const std::string& path, const std::vector<u32>& pixels, u32 w, u32 h) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const u32 bytes = w * h * 4u;
    unsigned char head[54] = {'B', 'M'};
    auto put32 = [&](int at, u32 v) {
        for (int i = 0; i < 4; ++i) head[at + i] = u8(v >> (8 * i));
    };
    put32(2, 54 + bytes);
    put32(10, 54);
    put32(14, 40);
    put32(18, w);
    put32(22, u32(-s32(h)));        // (top-down)
    head[26] = 1;
    head[28] = 32;
    put32(34, bytes);
    const bool ok = std::fwrite(head, 1, 54, f) == 54 && std::fwrite(pixels.data(), 4, pixels.size(), f) == pixels.size();
    return std::fclose(f) == 0 && ok;
}

// ------------------------------------------------------------------ Input

enum Nav : int { kUp, kDown, kLeft, kRight, kAccept, kBack, kBrowse, kNavCount };

std::array<bool, kNavCount> ReadNav() {
    std::array<bool, kNavCount> held{};
    const bool focused = ps2host::WindowFocused() || ps2host::KeysScripted();
    auto key = [&](int vk) { return focused && ps2host::HostKeyDown(vk); };
    held[kUp] = key(VK_UP);
    held[kDown] = key(VK_DOWN);
    held[kLeft] = key(VK_LEFT);
    held[kRight] = key(VK_RIGHT);
    held[kAccept] = key(VK_RETURN);
    held[kBack] = key(VK_ESCAPE);
    held[kBrowse] = key('B');
    ps2host::HostPadState pad;
    if (focused && ps2host::HostPad(&pad)) {      // (libpad's order: Up 4, Right 5, Down 6, Left 7, Triangle 12...)
        auto btn = [&](int bit) { return ((pad.buttons >> bit) & 1u) != 0; };
        held[kUp] = held[kUp] || btn(4) || pad.sticks[3] < 0x40;
        held[kDown] = held[kDown] || btn(6) || pad.sticks[3] > 0xC0;
        held[kLeft] = held[kLeft] || btn(7) || pad.sticks[2] < 0x40;
        held[kRight] = held[kRight] || btn(5) || pad.sticks[2] > 0xC0;
        held[kAccept] = held[kAccept] || btn(14);
        held[kBack] = held[kBack] || btn(13);
        held[kBrowse] = held[kBrowse] || btn(12);
    }
    return held;
}

// ------------------------------------------------------------------ The launcher

class AffogatoLauncher {
public:
    enum class Screen { kTitle, kSetup };

    explicit AffogatoLauncher(ps2host::LauncherContext* ctx) : ctx_(ctx) {
        Art().EnsureLoaded();
        const auto& games = AvailableGames();
        cards_.resize(games.size());
        const std::string last = ps2host::Setting("last_game");
        for (std::size_t i = 0; i < games.size(); ++i) {
            cards_[i].spec = &games[i];
            if (last == games[i].slug) title_sel_ = int(i);
            StartVerify(int(i), SavedDisc(games[i], ctx_->exe_dir));
        }
    }

    ~AffogatoLauncher() {
        for (Card& c : cards_)
            if (c.worker.joinable()) c.worker.join();
        if (browse_thread_.joinable()) browse_thread_.join();
    }

    bool Run() {
        ps2host::BeginLauncherWindow("Layered \xc2\xb7 Affogato Launcher", 16.0f / 9.0f);
        std::array<bool, kNavCount> before{};
        std::array<std::chrono::steady_clock::time_point, kNavCount> next_repeat{};
        const auto start_tp = std::chrono::steady_clock::now();
        std::vector<u32> frame;

        while (!done_) {
            const auto frame_begin = std::chrono::steady_clock::now();
            ++tick_;
            if (!ps2host::PumpLauncherWindow()) {
                start_game_ = false;
                break;
            }
            PollAsync();

            const std::array<bool, kNavCount> now = ReadNav();
            std::array<bool, kNavCount> edge{}, repeated{};
            for (int i = 0; i < kNavCount; ++i) {
                edge[i] = now[i] && !before[i];
                if (now[i] && (!before[i] || frame_begin >= next_repeat[i])) {
                    repeated[i] = true;
                    next_repeat[i] = frame_begin + std::chrono::milliseconds(before[i] ? 95 : 340);
                }
            }
            before = now;

            u32 ww = kDesignW, wh = kDesignH;
            const bool has_win = ps2host::WindowPixelSize(&ww, &wh);
            int stage_w = kDesignW, stage_h = kDesignH;
            if (has_win) ComputeLauncherStage(ww, wh, &stage_w, &stage_h);

            // The mouse in 1280x720 design coordinates (the stage letterboxed to 16:9).
            ps2host::PanelMouseState m{};
            const bool has_mouse = has_win && ps2host::TakePanelMouse(&m) && m.over;
            float mx = -1.0f, my = -1.0f;
            if (has_mouse) {
                float dw = float(ww), dh = float(wh);
                const float aspect = float(kDesignW) / float(kDesignH);
                if (dw > dh * aspect) dw = dh * aspect;
                else dh = dw / aspect;
                mx = (m.px - (float(ww) - dw) * 0.5f) * (float(kDesignW) / std::max(1.0f, dw));
                my = (m.py - (float(wh) - dh) * 0.5f) * (float(kDesignH) / std::max(1.0f, dh));
            }
            HandleInput(edge, repeated, has_mouse, mx, my, m.pressed, m.moved);

            const double elapsed = std::chrono::duration<double>(frame_begin - start_tp).count();
            RenderFrame(&frame, stage_w, stage_h, float(std::fmod(elapsed / 1.8, 1.0)), std::fmod(elapsed, 1.6) < 0.8);
            if (!ps2host::PresentLauncherFrame(frame.data(), u32(stage_w), u32(stage_h))) {
                start_game_ = false;
                break;
            }
            const auto spent = std::chrono::steady_clock::now() - frame_begin;
            if (spent < std::chrono::milliseconds(16)) std::this_thread::sleep_for(std::chrono::milliseconds(16) - spent);
        }
        return start_game_;
    }

    /* Each screen at 1280x720 once the discs are checked (PS2HOST_LAUNCHER_DUMP). */
    bool Dump(const std::string& dir) {
        for (Card& c : cards_)
            if (c.worker.joinable()) c.worker.join();
        PollAsync();
        bool ok = true;
        const std::pair<Screen, const char*> screens[] = {{Screen::kTitle, "title"}, {Screen::kSetup, "setup"}};
        for (const auto& [screen, name] : screens) {
            screen_ = screen;
            std::vector<u32> snap;
            RenderFrame(&snap, kDesignW, kDesignH, 0.25f, true);
            const std::string path = (std::filesystem::u8path(dir) / ("launcher_" + std::string(name) + ".bmp")).u8string();
            ok = WriteBmp(path, snap, kDesignW, kDesignH) && ok;
            std::fprintf(stderr, "[launcher] %s %s\n", ok ? "wrote" : "could not write", path.c_str());
        }
        return ok;
    }

private:
    struct Card {
        const GameSpec* spec = nullptr;
        DiscInfo disc;
        std::thread worker;
        u64 gen = 0;              // (a result for an older check is dropped)
        bool result_ready = false;
        DiscInfo result;
    };

    int GameCount() const { return int(cards_.size()); }
    bool Verified(int i) const { return cards_[std::size_t(i)].disc.status == DiscStatus::kVerified; }
    bool AnyChecking() const {
        return std::any_of(cards_.begin(), cards_.end(),
                           [](const Card& c) { return c.disc.status == DiscStatus::kChecking; });
    }
    /* The game the title screen's readout is about: the one selected, else the last one selected. */
    int FocusGame() const { return title_sel_ < GameCount() ? title_sel_ : last_game_sel_; }

    void Flash(const std::string& text, bool bad = false, u64 frames = 300) {
        flash_ = text;
        flash_bad_ = bad;
        flash_until_ = tick_ + frames;
    }

    /* Checks card i's disc in a worker: `path`, or with none the images beside the game and its data. */
    void StartVerify(int i, const std::string& path) {
        Card& c = cards_[std::size_t(i)];
        if (c.worker.joinable()) c.worker.join();
        const u64 gen = ++c.gen;
        c.result_ready = false;
        c.disc = DiscInfo{};
        c.disc.path = path;
        c.disc.status = DiscStatus::kChecking;
        c.disc.message = "Checking the " + std::string(c.spec->title) + " disc image...";
        const GameSpec* spec = c.spec;
        const std::string player = ctx_->player_dir, exe = ctx_->exe_dir;
        c.worker = std::thread([this, i, spec, path, player, exe, gen] {
            const std::string candidate = path.empty() ? DiscoverDiscForGame(*spec, player, exe) : path;
            DiscInfo res = InspectDisc(candidate, *spec);
            std::lock_guard<std::mutex> lock(async_lock_);
            Card& card = cards_[std::size_t(i)];
            if (gen == card.gen) {
                card.result = std::move(res);
                card.result_ready = true;
            }
        });
    }

    void StartBrowse(int i) {
        if (browsing_) return;
        if (browse_thread_.joinable()) browse_thread_.join();
        browsing_ = true;
        {
            std::lock_guard<std::mutex> lock(async_lock_);
            browse_ready_ = false;
        }
        const GameSpec* spec = cards_[std::size_t(i)].spec;
        browse_thread_ = std::thread([this, i, spec] {
            const std::string picked =
                ps2host::BrowseForDisc(std::string("Choose your ") + spec->title + " disc image (.chd / .iso / .cue)");
            // The picked image for this game, or (picked from the wrong card) the game it is.
            int target = i;
            DiscInfo res = InspectDisc(picked, *spec);
            if (!picked.empty() && res.status != DiscStatus::kVerified) {
                for (int k = 0; k < GameCount(); ++k) {
                    if (k == i) continue;
                    DiscInfo other = InspectDisc(picked, *cards_[std::size_t(k)].spec);
                    if (other.status == DiscStatus::kVerified) {
                        target = k;
                        res = std::move(other);
                        break;
                    }
                }
            }
            std::lock_guard<std::mutex> lock(async_lock_);
            browse_picked_ = !picked.empty();
            browse_from_ = i;
            browse_target_ = target;
            browse_result_ = std::move(res);
            browse_ready_ = true;
        });
    }

    void ApplyDisc(int i, DiscInfo info) {
        Card& c = cards_[std::size_t(i)];
        ++c.gen;            // (an older check of this card's no longer counts)
        c.result_ready = false;
        c.disc = std::move(info);
        if (c.disc.status == DiscStatus::kVerified && ps2host::Setting(c.spec->disc_setting) != c.disc.path)
            ps2host::SetSetting(c.spec->disc_setting, c.disc.path);
    }

    void PollAsync() {
        std::lock_guard<std::mutex> lock(async_lock_);
        for (int i = 0; i < GameCount(); ++i) {
            Card& c = cards_[std::size_t(i)];
            if (!c.result_ready) continue;
            c.result_ready = false;
            DiscInfo res = std::move(c.result);
            if (res.path.empty()) res.message = MissingMessage(*c.spec);
            const u64 gen = c.gen;
            ApplyDisc(i, std::move(res));
            c.gen = gen;    // (its own result: nothing newer to drop)
        }
        if (browse_ready_) {
            browse_ready_ = false;
            browsing_ = false;
            if (!browse_picked_) {
                Flash("No file chosen.");
                return;
            }
            const bool moved = browse_target_ != browse_from_;
            const bool ok = browse_result_.status == DiscStatus::kVerified;
            ApplyDisc(browse_target_, browse_result_);
            if (screen_ == Screen::kSetup) setup_sel_ = browse_target_;
            else if (title_sel_ < GameCount()) title_sel_ = browse_target_;
            if (moved) {
                Flash(std::string("That's the ") + cards_[std::size_t(browse_target_)].spec->title +
                      " disc: it's set for that game.");
            } else {
                Flash(browse_result_.message, !ok);
            }
        }
    }

    void Sortie(int i) {
        if (AnyChecking() && !Verified(i)) {
            Flash("Still checking the disc images...");
            return;
        }
        if (!Verified(i)) {
            Flash(std::string("Choose your ") + cards_[std::size_t(i)].spec->title + " disc image first.", true);
            setup_sel_ = i;
            screen_ = Screen::kSetup;
            return;
        }
        const Card& c = cards_[std::size_t(i)];
        ps2host::SetSetting("last_game", c.spec->slug);
        ActivateGame(*c.spec, ctx_->player_dir, ctx_->exe_dir);
        ctx_->disc_path = c.disc.path;
        ctx_->game_title = c.spec->title;
        ctx_->game_executable = c.spec->executable;
        ctx_->game_sha256 = c.spec->sha256;
        start_game_ = true;
        done_ = true;
    }

    // -------------------------------------------------------------- Geometry (1280x720 design space)

    int TitleItemCount() const { return GameCount() + 3; }       // games, ASSEMBLY, DATA FOLDER, EXIT
    static ui::RectF TitleItemRect(int i) { return {52.0f, 144.0f + float(i) * 68.0f, 380.0f, 60.0f}; }
    ui::RectF SetupPanelRect(int i) const {
        const float h = GameCount() > 1 ? 222.0f : 300.0f;
        return {52.0f, 100.0f + float(i) * (h + 18.0f), 1176.0f, h};
    }
    ui::RectF BrowseRect(int i) const {
        const ui::RectF p = SetupPanelRect(i);
        return {p.x + p.w - 238.0f, p.y + 52.0f, 220.0f, 40.0f};
    }

    void ActivateTitle(int idx) {
        if (idx < GameCount()) return Sortie(idx);
        idx -= GameCount();
        if (idx == 0) {
            screen_ = Screen::kSetup;
            setup_sel_ = std::clamp(FocusGame(), 0, GameCount() - 1);
        } else if (idx == 1) {
            if (ctx_->player_dir.empty() || !ps2host::OpenFolderWithOs(ctx_->player_dir))
                Flash("Could not open the data folder: " + ctx_->player_dir, true);
            else
                Flash("Opened the data folder: the shared memory card and settings.");
        } else {
            done_ = true;
        }
    }

    void HandleInput(const std::array<bool, kNavCount>& edge, const std::array<bool, kNavCount>& rep, bool has_mouse,
                     float mx, float my, u32 pressed, bool moved) {
        const bool click = has_mouse && (pressed & 1u) != 0;
        if (has_mouse && click && back_hint_.Contains(mx, my)) {
            if (screen_ == Screen::kSetup) screen_ = Screen::kTitle;
            else done_ = true;
            return;
        }
        if (screen_ == Screen::kTitle) {
            const int n = TitleItemCount();
            if (rep[kUp]) title_sel_ = (title_sel_ + n - 1) % n;
            if (rep[kDown]) title_sel_ = (title_sel_ + 1) % n;
            if (has_mouse) {
                for (int i = 0; i < n; ++i) {
                    if (!TitleItemRect(i).Contains(mx, my)) continue;
                    if (moved || click) title_sel_ = i;
                    if (click) ActivateTitle(i);
                }
            }
            if (title_sel_ < GameCount()) last_game_sel_ = title_sel_;
            if (edge[kAccept]) ActivateTitle(title_sel_);
            else if (edge[kBrowse]) StartBrowse(std::clamp(FocusGame(), 0, GameCount() - 1));
            else if (edge[kBack]) done_ = true;
            return;
        }
        // ASSEMBLY: one BROWSE per game.
        const int n = GameCount();
        if (rep[kUp] || rep[kLeft]) setup_sel_ = (setup_sel_ + n - 1) % n;
        if (rep[kDown] || rep[kRight]) setup_sel_ = (setup_sel_ + 1) % n;
        if (has_mouse) {
            for (int i = 0; i < n; ++i) {
                if (!SetupPanelRect(i).Contains(mx, my)) continue;
                if (moved || click) setup_sel_ = i;
                if (click && BrowseRect(i).Contains(mx, my)) StartBrowse(i);
            }
        }
        if (edge[kAccept] || edge[kBrowse]) StartBrowse(setup_sel_);
        else if (edge[kBack]) screen_ = Screen::kTitle;
    }

    // -------------------------------------------------------------- Rendering

    void RenderFrame(std::vector<u32>* out, int stage_w, int stage_h, float tunnel_phase, bool blink_on) {
        const std::vector<u32>& bg = ui::GetSpaceBackdrop(stage_w, stage_h);
        out->resize(bg.size());
        std::memcpy(out->data(), bg.data(), bg.size() * sizeof(u32));
        ui::Canvas cv{stage_w, stage_h, out};
        ui::DrawTunnelRings(cv, tunnel_phase);
        const float s = std::min(float(stage_w) / float(kDesignW), float(stage_h) / float(kDesignH));
        if (screen_ == Screen::kTitle) RenderTitle(cv, s, blink_on);
        else RenderSetup(cv, s);
    }

    std::string BandText(bool* bad) const {
        *bad = false;
        if (!flash_.empty() && tick_ < flash_until_) {
            *bad = flash_bad_;
            return flash_;
        }
        if (browsing_) return "Choose the disc image in the file dialog.";
        const int g = std::clamp(screen_ == Screen::kSetup ? setup_sel_ : FocusGame(), 0, GameCount() - 1);
        const Card& c = cards_[std::size_t(g)];
        if (c.disc.status == DiscStatus::kChecking) return c.disc.message;
        if (screen_ == Screen::kSetup) {
            *bad = c.disc.status != DiscStatus::kVerified && c.disc.status != DiscStatus::kMissing;
            return c.disc.status == DiscStatus::kVerified ? c.disc.message + " Return to the main menu to play."
                                                          : c.disc.message;
        }
        if (title_sel_ == GameCount()) return "Set the disc image for each game you own. Both share one memory card.";
        if (title_sel_ == GameCount() + 1) return "Settings and the memory card both games share: " + ctx_->player_dir;
        if (title_sel_ == GameCount() + 2) return "Close the launcher.";
        if (c.disc.status == DiscStatus::kVerified)
            return std::string("Ready for sortie: ") + c.spec->title + ". Press Enter to start.";
        *bad = c.disc.status != DiscStatus::kMissing;
        return c.disc.status == DiscStatus::kMissing
                   ? std::string("Choose your ") + c.spec->title + " disc image in ASSEMBLY, or press B to browse."
                   : c.disc.message;
    }

    void DrawFooter(ui::Canvas& cv, float s, bool title) {
        const ui::RectF foot{36.0f * s, 672.0f * s, 1208.0f * s, 30.0f * s};
        const std::vector<ui::KeyHint> hints = {{"ENTER", title ? "SELECT" : "BROWSE"}, {"B", "BROWSE"},
                                                {"ESC", title ? "EXIT" : "BACK"}};
        const std::vector<ui::RectF> rects = ui::DrawKeyHints(cv, foot, title ? hints : std::vector<ui::KeyHint>{
                                                                                    hints[0], hints[2]}, s);
        const ui::RectF back = rects.back();
        back_hint_ = {back.x / s, back.y / s, back.w / s, back.h / s};
        ui::DrawTextCenteredV(cv, ui::kRajdhani600, std::max(8, int(std::round(15.0f * s))), 0.6f * s,
                              "Requires your own disc images \xc2\xb7 no game assets included", foot.x, foot.y, foot.h,
                              ui::kMute, rects.front().x - foot.x - 20.0f * s);
        bool bad = false;
        const std::string band = BandText(&bad);
        ui::DrawBand(cv, {36.0f * s, 622.0f * s, 1208.0f * s, 38.0f * s}, band, bad, s);
    }

    void RenderTitle(ui::Canvas& cv, float s, bool blink_on) {
        const auto S = [&](float v) { return v * s; };
        const auto Px = [&](float v) { return std::max(8, int(std::round(v * s))); };
        const auto I = [&](float v) { return int(std::round(v * s)); };
        const auto R = [&](const ui::RectF& r) -> ui::RectF { return {r.x * s, r.y * s, r.w * s, r.h * s}; };

        // Brand top-left: the icon, LAYERED and the version.
        const DecodedImage& icon = Art().IconAt(std::max(16, I(64.0f)));
        if (!icon.rgba.empty()) cv.BlitRgba1To1(I(52.0f), I(40.0f), icon.rgba.data(), icon.w, icon.h);
        ui::DrawTextCenteredV(cv, ui::kOrbitron900, Px(21), S(2.0f), "LAYERED", S(130.0f), S(46.0f), S(28.0f), ui::kText);
        ui::DrawTextCenteredV(cv, ui::kRajdhani600, Px(14), S(3.2f), "AC3 + SILENT LINE RECOMP \xc2\xb7 V" LAYERED_VERSION,
                              S(130.0f), S(74.0f), S(22.0f), ui::kMute);

        // The menu: a SORTIE per game, then ASSEMBLY, DATA FOLDER, EXIT.
        for (int i = 0; i < TitleItemCount(); ++i) {
            const ui::RectF r = R(TitleItemRect(i));
            const bool sel = i == title_sel_;
            const bool game = i < GameCount();
            std::string key, sub;
            ui::Rgba dot = ui::kMute;
            if (game) {
                const Card& c = cards_[std::size_t(i)];
                key = c.spec->short_name;
                sub = std::string("Sortie \xc2\xb7 ") + c.spec->subtitle;
                dot = DiscStatusColor(c.disc.status);
            } else {
                static const char* const kKeys[] = {"ASSEMBLY", "DATA FOLDER", "EXIT"};
                static const char* const kSubs[] = {"Disc images for each game", "Shared memory card & settings",
                                                    "Close the launcher"};
                key = kKeys[i - GameCount()];
                sub = kSubs[i - GameCount()];
            }
            const bool dim = game && !Verified(i);
            cv.DrawMenuCutBox(r.x, r.y, r.w, r.h, S(12.0f), sel ? ui::Rgba{57, 240, 143, 100} : ui::Rgba{8, 30, 24, 118},
                              sel ? ui::Rgba{57, 240, 143, 20} : ui::Rgba{8, 30, 24, 118}, sel ? ui::kIce : ui::kLineDim,
                              std::max(1.0f, (sel ? 1.4f : 1.0f) * s));
            if (sel) {
                const ui::Canvas::Pt tri[3] = {{r.x + S(6.0f), r.y + r.h * 0.5f - S(8.0f)},
                                               {r.x + S(16.0f), r.y + r.h * 0.5f},
                                               {r.x + S(6.0f), r.y + r.h * 0.5f + S(8.0f)}};
                cv.FillPolygon(tri, 3, ui::kAmber);
            }
            char num[4];
            std::snprintf(num, sizeof num, "%02d", i + 1);
            ui::DrawTextCenteredV(cv, ui::kOrbitron700, Px(12), S(0.8f), num, r.x + S(24.0f), r.y, r.h, ui::kLine);
            const ui::Rgba key_col = sel ? ui::kWhite : dim ? ui::Rgba{100, 136, 122, 255} : ui::kRowText;
            ui::DrawTextCenteredV(cv, ui::kOrbitron900, Px(19), S(2.2f), key, r.x + S(60.0f), r.y + S(7.0f), S(26.0f),
                                  key_col, r.w - S(100.0f));
            ui::DrawTextCenteredV(cv, ui::kRajdhani600, Px(15), S(0.8f), sub, r.x + S(60.0f), r.y + S(33.0f), S(20.0f),
                                  ui::kMute, r.w - S(100.0f));
            if (game) cv.FillRect(I(r.x / s + 348.0f), I(r.y / s + 25.0f), I(10.0f), I(10.0f), dot);
        }

        // The mission patch over the tunnel.
        const int patch_sz = std::max(32, I(296.0f));
        const DecodedImage& patch = Art().PatchAt(patch_sz);
        if (!patch.rgba.empty()) {
            const float px = S(480.0f) + (S(764.0f) - float(patch_sz)) * 0.5f, py = S(102.0f);
            cv.FillCircleAA(px + patch_sz * 0.5f, py + patch_sz * 0.5f + S(8.0f), patch_sz * 0.45f, {0, 0, 0, 88});
            cv.BlitRgba1To1(int(std::round(px)), int(std::round(py)), patch.rgba.data(), patch.w, patch.h);
        }

        // Readout: each game's disc and the shared memory card; the focused game's state.
        const ui::RectF stat_p{S(520.0f), S(418.0f), S(348.0f), S(190.0f)};
        const ui::RectF ready_p{S(886.0f), S(418.0f), S(318.0f), S(190.0f)};
        cv.DrawChamferPanel(stat_p.x, stat_p.y, stat_p.w, stat_p.h, S(16.0f), ui::kPanelBg, ui::kLine, true, s);
        cv.DrawChamferPanel(ready_p.x, ready_p.y, ready_p.w, ready_p.h, S(16.0f), ui::kPanelBg, ui::kLine, true, s);
        cv.DrawRightSlantBox(stat_p.x + S(18.0f), stat_p.y + S(12.0f), S(114.0f), S(26.0f), S(13.0f),
                             {42, 157, 110, 95}, {42, 157, 110, 70}, ui::kLine, std::max(1.0f, 1.1f * s));
        ui::DrawTextCenteredV(cv, ui::kRajdhani700, Px(14), S(2.2f), "STATUS", stat_p.x + S(30.0f),
                              stat_p.y + S(12.0f), S(26.0f), ui::kWhite);
        struct StatRow {
            std::string k, v;
            ui::Rgba vc;
        };
        std::vector<StatRow> stats;
        for (const Card& c : cards_) stats.push_back({c.spec->short_name, DiscStatusWord(c.disc.status),
                                                      DiscStatusColor(c.disc.status)});
        stats.push_back({"MEMORY CARD", "SHARED", ui::kWhite});
        stats.push_back({"VERSION", ui::ToUpper("v" LAYERED_VERSION), ui::kWhite});
        for (std::size_t i = 0; i < stats.size(); ++i) {
            const float ry = stat_p.y + S(48.0f) + float(i) * S(32.0f);
            ui::DrawTextCenteredV(cv, ui::kRajdhani600, Px(17), S(1.2f), stats[i].k, stat_p.x + S(18.0f), ry, S(28.0f),
                                  {191, 236, 220, 255});
            const float vw = ui::MeasureText(ui::kOrbitron700, Px(13), S(0.8f), stats[i].v);
            ui::DrawTextCenteredV(cv, ui::kOrbitron700, Px(13), S(0.8f), stats[i].v, stat_p.x + stat_p.w - S(18.0f) - vw,
                                  ry, S(28.0f), stats[i].vc);
        }

        const Card& f = cards_[std::size_t(std::clamp(FocusGame(), 0, GameCount() - 1))];
        const DiscStatus st = f.disc.status;
        const ui::Rgba pill_col = DiscStatusColor(st);
        const char* pill = st == DiscStatus::kVerified ? "READY FOR SORTIE"
                         : st == DiscStatus::kChecking ? "CHECKING DISC"
                                                       : "DISC NEEDED";
        const float rx0 = ready_p.x + S(22.0f);
        cv.FillRect(int(std::round(rx0)), int(std::round(ready_p.y + S(38.0f))), std::max(1, I(10.0f)),
                    std::max(1, I(10.0f)), ui::WithAlpha(pill_col, blink_on ? 255 : 68));
        ui::DrawTextCenteredV(cv, ui::kRajdhani700, Px(15), S(2.8f), pill, rx0 + S(18.0f), ready_p.y + S(30.0f),
                              S(26.0f), pill_col);
        const std::string big = f.spec->id == GameId::kAc3 ? "AC3" : "SILENT LINE";
        ui::DrawTextCenteredV(cv, ui::kOrbitron900, Px(big.size() > 4 ? 30.0f : 54.0f), S(1.0f), big, rx0,
                              ready_p.y + S(66.0f), S(64.0f), ui::kAccent, ready_p.w - S(44.0f));
        char note[96];
        std::snprintf(note, sizeof note, "%s \xc2\xb7 %zu lifted functions", f.spec->executable, f.spec->function_count);
        ui::DrawTextCenteredV(cv, ui::kRajdhani600, Px(16), S(0.4f), note, rx0, ready_p.y + S(134.0f), S(24.0f),
                              ui::kNoteText, ready_p.w - S(44.0f));
        ui::DrawTextCenteredV(cv, ui::kRajdhani600, Px(15), S(0.4f),
                              f.disc.path.empty() ? "No disc image set" : std::filesystem::u8path(f.disc.path).filename().u8string(),
                              rx0, ready_p.y + S(156.0f), S(24.0f), ui::kMute, ready_p.w - S(44.0f));
        DrawFooter(cv, s, true);
    }

    void RenderSetup(ui::Canvas& cv, float s) {
        const auto S = [&](float v) { return v * s; };
        const auto Px = [&](float v) { return std::max(8, int(std::round(v * s))); };
        const auto R = [&](const ui::RectF& r) -> ui::RectF { return {r.x * s, r.y * s, r.w * s, r.h * s}; };
        ui::DrawHeaderStrip(cv, "ASSEMBLY", "DISCS", s);

        for (int i = 0; i < GameCount(); ++i) {
            const Card& c = cards_[std::size_t(i)];
            const DiscInfo& d = c.disc;
            const bool sel = i == setup_sel_;
            const ui::RectF p = R(SetupPanelRect(i));
            cv.DrawChamferPanel(p.x, p.y, p.w, p.h, S(16.0f), ui::kPanelBg, sel ? ui::kIce : ui::kLine, true, s);

            // Tab: the game, its serial and the disc's state.
            const std::string tab = c.spec->short_name;
            const float tab_w = ui::MeasureText(ui::kRajdhani700, Px(15), S(2.6f), tab) + S(44.0f);
            cv.DrawRightSlantBox(p.x + S(18.0f), p.y + S(12.0f), tab_w, S(28.0f), S(14.0f), {42, 157, 110, 120},
                                 {42, 157, 110, 70}, ui::kLine, std::max(1.0f, 1.1f * s));
            ui::DrawTextCenteredV(cv, ui::kRajdhani700, Px(15), S(2.6f), tab, p.x + S(30.0f), p.y + S(12.0f), S(28.0f),
                                  ui::kWhite);
            ui::DrawTextCenteredV(cv, ui::kRajdhani600, Px(15), S(2.0f), std::string(c.spec->title) + " \xc2\xb7 " +
                                  c.spec->subtitle, p.x + S(30.0f) + tab_w, p.y + S(12.0f), S(28.0f), ui::kMute);
            const std::string word = DiscStatusWord(d.status);
            const float ww = ui::MeasureText(ui::kOrbitron700, Px(14), S(1.0f), word);
            ui::DrawTextCenteredV(cv, ui::kOrbitron700, Px(14), S(1.0f), word, p.x + p.w - S(18.0f) - ww,
                                  p.y + S(12.0f), S(28.0f), DiscStatusColor(d.status));

            // The image's path and BROWSE.
            const ui::RectF well{p.x + S(18.0f), p.y + S(52.0f), p.w - S(274.0f), S(40.0f)};
            cv.FillRect(int(well.x), int(well.y), int(well.w), int(well.h), ui::kWell);
            cv.StrokeRect(int(well.x), int(well.y), int(well.w), int(well.h), ui::kLine, std::max(1, int(std::round(s))));
            const std::string path = d.path.empty() ? "No disc image set" : d.path;
            const float max_w = well.w - S(28.0f);
            std::string shown = path;      // (the file name is the useful end: cut from the front)
            while (shown.size() > 4 && ui::MeasureText(ui::kRajdhani600, Px(17), S(0.6f), shown) > max_w)
                shown = "..." + shown.substr(std::min(shown.size(), std::size_t(8)));
            ui::DrawTextCenteredV(cv, ui::kRajdhani600, Px(17), S(0.6f), shown, well.x + S(14.0f), well.y, well.h,
                                  d.path.empty() ? ui::kMute : ui::kWhite);
            const ui::RectF b = R(BrowseRect(i));
            const bool busy = browsing_ || d.status == DiscStatus::kChecking;
            cv.DrawSlantBox(b.x, b.y, b.w, b.h, S(10.0f), sel ? ui::Rgba{57, 240, 143, 150} : ui::Rgba{42, 157, 110, 77},
                            sel ? ui::kAmber : ui::kLine, std::max(1.0f, (sel ? 2.0f : 1.1f) * s));
            ui::DrawTextCentered(cv, ui::kOrbitron700, Px(15), S(2.4f), busy ? "CHECKING" : "BROWSE", b.x, b.y, b.w, b.h,
                                 sel ? ui::kWhite : ui::kText);

            // The checks, as in the web launcher's list.
            char size[32] = "-";
            if (d.has_size) std::snprintf(size, sizeof size, "%.2f GB", double(d.size) / 1e9);
            const bool boot_ok = !d.boot.empty() && ui::ToUpper(d.boot) == ui::ToUpper(c.spec->executable);
            struct Check {
                const char* name;
                std::string value;
                int state;      // 0 waiting, 1 done, 2 failed
            };
            const Check checks[4] = {
                {"Disc image found", d.has_size ? size : d.status == DiscStatus::kNotFound ? "NOT FOUND" : "-",
                 d.has_size ? 1 : d.status == DiscStatus::kNotFound ? 2 : 0},
                {"Boot executable", d.boot.empty() ? "-" : d.boot, d.boot.empty() ? 0 : boot_ok ? 1 : 2},
                {"Region", d.region.empty() ? "-" : d.region, d.region.empty() ? 0 : boot_ok ? 1 : 0},
                {"Executable SHA-256", d.sha256.empty() ? "-" : d.sha256.substr(0, 12) + "...",
                 d.sha256.empty() ? 0 : d.status == DiscStatus::kVerified ? 1 : 2},
            };
            for (int k = 0; k < 4; ++k) {
                const float cx = p.x + S(18.0f) + float(k % 2) * (p.w - S(36.0f)) * 0.5f;
                const float cy = p.y + S(104.0f) + float(k / 2) * S(34.0f);
                const float cw = (p.w - S(36.0f)) * 0.5f - S(24.0f);
                const ui::Rgba dc = checks[k].state == 1 ? ui::kOk : checks[k].state == 2 ? ui::kBad : ui::kMute;
                cv.FillRect(int(cx), int(cy + S(10.0f)), std::max(1, int(S(12.0f))), std::max(1, int(S(12.0f))),
                            checks[k].state == 0 ? ui::WithAlpha(dc, 60) : dc);
                ui::DrawTextCenteredV(cv, ui::kRajdhani600, Px(17), S(1.0f), checks[k].name, cx + S(24.0f), cy, S(32.0f),
                                      checks[k].state == 0 ? ui::kMute : ui::kRowText);
                const float vw = ui::MeasureText(ui::kOrbitron700, Px(13), S(0.8f), checks[k].value);
                ui::DrawTextCenteredV(cv, ui::kOrbitron700, Px(13), S(0.8f), checks[k].value, cx + cw - vw, cy, S(32.0f),
                                      checks[k].state == 2 ? ui::kBad : ui::kWhite);
                cv.FillRect(int(cx), int(cy + S(32.0f)), int(cw), std::max(1, int(std::round(s))), {57, 240, 143, 36});
            }
            ui::DrawTextCenteredV(cv, ui::kRajdhani600, Px(15), S(0.4f), d.message, p.x + S(18.0f),
                                  p.y + p.h - S(40.0f), S(28.0f),
                                  d.status == DiscStatus::kVerified || d.status == DiscStatus::kMissing ||
                                          d.status == DiscStatus::kChecking
                                      ? ui::kNoteText
                                      : ui::Rgba{255, 200, 186, 255},
                                  p.w - S(36.0f));
        }
        DrawFooter(cv, s, false);
    }

    ps2host::LauncherContext* ctx_;
    std::vector<Card> cards_;
    Screen screen_ = Screen::kTitle;
    int title_sel_ = 0;
    int last_game_sel_ = 0;
    int setup_sel_ = 0;
    u64 tick_ = 0;
    bool done_ = false;
    bool start_game_ = false;
    std::string flash_;
    bool flash_bad_ = false;
    u64 flash_until_ = 0;
    ui::RectF back_hint_{};

    std::mutex async_lock_;
    std::thread browse_thread_;
    bool browsing_ = false;
    bool browse_ready_ = false;
    bool browse_picked_ = false;
    int browse_from_ = 0;
    int browse_target_ = 0;
    DiscInfo browse_result_;
};

bool RunUnifiedLauncher(ps2host::LauncherContext* ctx) {
    if (AvailableGames().empty()) return false;
    AffogatoLauncher launcher(ctx);
    return launcher.Run();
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

bool DumpLauncherScreens(const std::string& dir, const std::string& player_dir, const std::string& exe_dir) {
    if (AvailableGames().empty()) return false;
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::u8path(dir), ec);
    ps2host::LauncherContext ctx;
    ctx.player_dir = player_dir;
    ctx.exe_dir = exe_dir;
    AffogatoLauncher launcher(&ctx);
    return launcher.Dump(dir);
}

}  // namespace layered
