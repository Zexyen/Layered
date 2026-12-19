/*
 * Layered unified entry point: a single native executable / AppImage serving
 * both Armored Core 3 (SLUS-20435) and Silent Line: Armored Core (SLUS-20644)
 * on one ps2-port-engine host and one deduplicated VU microprogram table.
 */

#include <algorithm>
#include <cctype>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "ps2host/platform.h"
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

#include "ps2host/crash_report.h"
#include "ps2host/disc.h"
#include "ps2host/host.h"
#include "ps2host/run.h"
#include "ps2host/settings.h"

#include "common_overrides.h"
#include "game_registry.h"
#include "launcher.h"
#if LAYERED_HAS_AC3
#include "ac3/ac3_port.h"
#endif
#if LAYERED_HAS_AC3SL
#include "ac3sl/ac3sl_port.h"
#endif

namespace layered {
namespace {

const GameSpec* g_active_game = nullptr;
bool g_overrides_registered = false;

std::string Lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

}  // namespace

const std::vector<GameSpec>& AvailableGames() {
    static const std::vector<GameSpec> kGames = [] {
        std::vector<GameSpec> v;
#if LAYERED_HAS_AC3
        v.push_back(MakeAc3GameSpec());
#endif
#if LAYERED_HAS_AC3SL
        v.push_back(MakeAc3SlGameSpec());
#endif
        return v;
    }();
    return kGames;
}

const GameSpec* FindGameBySlug(const std::string& slug) {
    const std::string key = Lower(slug);
    for (const auto& g : AvailableGames()) {
        if (key == g.slug || key == Lower(g.executable)) return &g;
        if (g.id == GameId::kAc3Sl && (key == "sl" || key == "silentline" || key == "silent-line")) return &g;
        if (g.id == GameId::kAc3 && (key == "armoredcore3" || key == "ac3-usa")) return &g;
    }
    return nullptr;
}

const GameSpec* FindGameById(GameId id) {
    for (const auto& g : AvailableGames()) {
        if (g.id == id) return &g;
    }
    return nullptr;
}

bool VerifyDiscForGame(const GameSpec& spec, const std::string& disc_path, std::string* problem) {
    ps2host::Disc disc;
    if (!disc.Open(disc_path)) {
        if (problem) *problem = "cannot be read as a disc image";
        return false;
    }
    return disc.VerifyBootExecutable(spec.executable, spec.sha256, problem);
}

const GameSpec* DetectGameFromDisc(const std::string& disc_path, std::string* problem) {
    ps2host::Disc disc;
    if (!disc.Open(disc_path)) {
        if (problem) *problem = "cannot be read as a disc image";
        return nullptr;
    }
    for (const auto& g : AvailableGames()) {
        if (disc.VerifyBootExecutable(g.executable, g.sha256, nullptr)) return &g;
    }
    if (problem) {
        const std::string boot = disc.BootPath();
        *problem = boot.empty() ? "not a PS2 disc image"
                                : "disc boots " + boot + " (not AC3 SLUS_204.35 or Silent Line SLUS_206.44)";
    }
    return nullptr;
}

void ActivateGame(const GameSpec& spec, const std::string& player_dir, const std::string& exe_dir) {
    g_active_game = &spec;
    ps2host::SetGameTitle(spec.title);
    ps2host::SetGameIdentity(spec.title, LAYERED_VERSION, spec.executable, spec.sha256, player_dir, exe_dir);
    ps2host::RegisterFunctions(spec.functions, spec.function_count);
    ps2host::RegisterOverlays(nullptr, 0);
    if (!g_overrides_registered) {
        g_overrides_registered = true;
        RegisterCommonOverrides();
        if (spec.register_overrides) spec.register_overrides();
    }
    std::fprintf(stderr, "[layered] activated %s (%s, %zu functions)\n",
                 spec.title, spec.executable, spec.function_count);
}

const GameSpec* ActiveGame() { return g_active_game; }

}  // namespace layered

namespace {

void ResolvePaths(std::filesystem::path* out_exe, std::filesystem::path* out_program,
                  std::filesystem::path* out_data, const std::string& data_override) {
#ifdef _WIN32
    wchar_t buf[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    *out_exe = std::filesystem::path(buf);
    *out_program = out_exe->parent_path();
#else
    std::error_code ec;
    *out_exe = std::filesystem::read_symlink("/proc/self/exe", ec);
    *out_program = ec ? std::filesystem::current_path() : out_exe->parent_path();
#endif
    if (!data_override.empty()) {
        *out_data = std::filesystem::u8path(data_override);
    } else if (const char* env_data = std::getenv("RECOMPLAUNCHER_DATA"); env_data && *env_data) {
        *out_data = std::filesystem::u8path(env_data);
    } else {
#ifdef _WIN32
        *out_data = *out_program;
#else
        if (const char* xdg = std::getenv("XDG_DATA_HOME"); xdg && *xdg) {
            *out_data = std::filesystem::path(xdg) / "layered";
        } else if (const char* home = std::getenv("HOME"); home && *home) {
            *out_data = std::filesystem::path(home) / ".local" / "share" / "layered";
        } else {
            *out_data = *out_program;
        }
#endif
    }
    std::error_code mk_ec;
    std::filesystem::create_directories(*out_data, mk_ec);
}

}  // namespace

int main(int argc, char** argv) {
#ifndef _WIN32
    std::signal(SIGPIPE, SIG_IGN);
#endif

    const auto& games = layered::AvailableGames();
    if (games.empty()) {
        std::fprintf(stderr, "[layered] error: no games compiled into this build\n");
        return 1;
    }

    // Parse Layered-specific flags (--title ac3|ac3sl) while preserving all ps2host args.
    std::string title_arg;
    std::string disc_arg;
    std::string data_arg;
    std::vector<std::pair<std::string, std::string>> game_discs;   // --disc-<slug>=<image>
    bool no_launcher = false;
    bool explicit_launcher = false;
    bool has_host_args = false;
    std::vector<std::string> forwarded;
    forwarded.push_back(argv[0]);

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--title" && i + 1 < argc) {
            title_arg = argv[++i];
        } else if (arg.rfind("--title=", 0) == 0) {
            title_arg = arg.substr(8);
        } else if (arg == "--disc" && i + 1 < argc) {
            disc_arg = argv[++i];
            forwarded.push_back("--disc");
            forwarded.push_back(disc_arg);
        } else if (arg.rfind("--disc-", 0) == 0 && arg.find('=') != std::string::npos) {
            // A launcher's disc for each game (recomplauncher.json): kept as that game's disc setting.
            const std::size_t eq = arg.find('=');
            game_discs.emplace_back(arg.substr(7, eq - 7), arg.substr(eq + 1));
        } else if (arg == "--data" && i + 1 < argc) {
            data_arg = argv[++i];
            forwarded.push_back("--data");
            forwarded.push_back(data_arg);
        } else if (arg.rfind("--data=", 0) == 0) {
            data_arg = arg.substr(7);
            forwarded.push_back(arg);
        } else if (arg == "--no-launcher") {
            no_launcher = true;
            forwarded.push_back(arg);
        } else if (arg == "--launcher") {
            explicit_launcher = true;
            forwarded.push_back(arg);
        } else if (arg == "--list-games") {
            for (const auto& g : games) {
                std::printf("%s\t%s\t%s\t%zu\n", g.slug, g.executable, g.title, g.function_count);
            }
            return 0;
        } else {
            forwarded.push_back(arg);
            has_host_args = true;
        }
    }

    std::filesystem::path exe_path, exe_dir, data_dir;
    ResolvePaths(&exe_path, &exe_dir, &data_dir, data_arg);
    ps2host::LoadSettings((data_dir / "pc_settings.ini").string());
    for (const auto& [slug, image] : game_discs) {
        const layered::GameSpec* spec = layered::FindGameBySlug(slug);
        if (!spec) {
            std::fprintf(stderr, "[layered] --disc-%s: no such game in this build (ignored)\n", slug.c_str());
        } else if (!image.empty()) {
            ps2host::SetSetting(spec->disc_setting, image);
        }
    }
    layered::RegisterUnifiedLauncher();

    // PS2HOST_LAUNCHER_DUMP=<dir>: the launcher's screens as BMPs, with no window (a headless look at it).
    if (const char* dump = std::getenv("PS2HOST_LAUNCHER_DUMP"); dump && *dump) {
        return layered::DumpLauncherScreens(dump, data_dir.string(), exe_dir.string()) ? 0 : 1;
    }

    const layered::GameSpec* chosen = nullptr;
    if (!title_arg.empty()) {
        chosen = layered::FindGameBySlug(title_arg);
        if (!chosen) {
            std::fprintf(stderr, "[layered] unknown --title '%s' (available:", title_arg.c_str());
            for (const auto& g : games) std::fprintf(stderr, " %s", g.slug);
            std::fprintf(stderr, ")\n");
            return 2;
        }
    } else if (!disc_arg.empty()) {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(std::filesystem::u8path(disc_arg), ec)) {
            std::fprintf(stderr, "[layered] disc image not found: %s\n", disc_arg.c_str());
            return 66;
        }
        std::string problem;
        chosen = layered::DetectGameFromDisc(disc_arg, &problem);
        if (!chosen) {
            std::fprintf(stderr, "[layered] %s: %s\n", disc_arg.c_str(), problem.c_str());
            return 65;
        }
    }
    // A disc given with --title must be that game's (exit codes 66 and 65: recomplauncher.json, the launchers).
    if (chosen && !title_arg.empty() && !disc_arg.empty()) {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(std::filesystem::u8path(disc_arg), ec)) {
            std::fprintf(stderr, "[layered] %s disc image not found: %s\n", chosen->title, disc_arg.c_str());
            return 66;
        }
        std::string problem;
        if (!layered::VerifyDiscForGame(*chosen, disc_arg, &problem)) {
            std::fprintf(stderr, "[layered] %s isn't the %s (%s) disc: %s\n", disc_arg.c_str(), chosen->title,
                         chosen->executable, problem.c_str());
            return 65;
        }
    }

    const bool use_launcher = explicit_launcher || (!no_launcher && !has_host_args && chosen == nullptr);

    std::vector<std::string> run_args;
    if (use_launcher) {
        ps2host::SetGameTitle("Layered");
        ps2host::SetGameIdentity("Layered", LAYERED_VERSION, "", "", data_dir.string(), exe_dir.string());
        run_args = {argv[0], "--launcher", "--memcard", (data_dir / "memcard").string(),
                    "--window", "--gpu", "--audio", "--timeout", "315360000"};
    } else {
        if (!chosen) chosen = &games.front();
        layered::ActivateGame(*chosen, data_dir.string(), exe_dir.string());
        run_args = forwarded;
        if (disc_arg.empty()) {
            std::string disc = ps2host::Setting(chosen->disc_setting);
            if (disc.empty()) disc = layered::DiscoverDiscForGame(*chosen, data_dir.string(), exe_dir.string());
            if (!disc.empty()) {
                run_args.push_back("--disc");
                run_args.push_back(disc);
            }
        }
        // Supply default player flags when invoked with just `--title <slug>` and no host options.
        if (!has_host_args) {
            run_args.push_back("--memcard");
            run_args.push_back((data_dir / "memcard").string());
            run_args.push_back("--window");
            run_args.push_back("--gpu");
            run_args.push_back("--audio");
            run_args.push_back("--timeout");
            run_args.push_back("315360000");
        }
    }

    std::vector<char*> run_argv;
    run_argv.reserve(run_args.size() + 1);
    for (auto& s : run_args) run_argv.push_back(s.data());
    run_argv.push_back(nullptr);

    std::fprintf(stderr, "[layered] version %s (%zu game%s compiled)\n",
                 LAYERED_VERSION, games.size(), games.size() == 1 ? "" : "s");
    const int code = ps2host::Main(int(run_args.size()), run_argv.data());

    ps2host::CloseAudio();
    ps2host::ReleaseController();
    std::fflush(nullptr);
#ifdef _WIN32
    TerminateProcess(GetCurrentProcess(), UINT(code));
#else
    std::_Exit(code);
#endif
    return code;
}
