#!/usr/bin/env python3
"""Release builder for Layered (Armored Core 3 + Silent Line in one executable).

Builds the release executables from the lifted sources already in the tree
(scripts/build_layered.py pipeline first), packages them with the player's
README and the third-party licences, and writes SHA256SUMS.txt:

    python3 scripts/release.py                    # Linux (Docker, Ubuntu 22.04) + Windows (cross)
    python3 scripts/release.py --linux-only       # build/release/Layered-PC-<v>-linux-x64.{tar.gz,AppImage}
    python3 scripts/release.py --windows-only     # build/release/Layered-PC-<v>-windows-x64.zip
    python3 scripts/release.py --package-only     # package the builds in build/linux, build/windows again
    python3 scripts/release.py --dry-run          # print the commands

Each platform gets two executables: `layered` (AVX2) and `layered-sse4`, which
the AVX2 one starts on a processor without AVX2 (engine/host/src/cpu_check.cpp).
Linux is built in engine/tools/linux.py's container (glibc 2.35, the C++
runtime linked in); Windows with engine/tools/win_cross.py's clang-cl + xwin
(the CRT linked in). engine/tools/package.py's checks refuse an executable that
needs a runtime installed or names a folder of this machine or the container.
Nothing of the disc goes in a package: only the executables (the translated
program, no assets), Steam Audio's runtime, the README, the notices and
recomplauncher.json. Publishing (tag, GitHub release) is done by hand.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import shlex
import shutil
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
ENGINE_TOOLS = REPO_ROOT / "engine" / "tools"
BUILD_DIR = REPO_ROOT / "build"
RELEASE_DIR = BUILD_DIR / "release"
LINUX_OUT = BUILD_DIR / "linux"
WINDOWS_OUT = BUILD_DIR / "windows"
GAME_JSONS = (REPO_ROOT / "games" / "ac3" / "game.json", REPO_ROOT / "games" / "ac3sl" / "game.json")
TARGET = "layered"
TITLE = "Layered (Armored Core 3 and Silent Line: Armored Core)"
DOCKER_VOLUME = "layered_linux"
# The launcher's embedded fonts (port/fonts, SIL OFL 1.1), beside the engine's licences.
FONT_LICENCES = [
    ("Orbitron (font, in the launcher)", str(REPO_ROOT / "port" / "fonts" / "OFL-Orbitron.txt")),
    ("Rajdhani (font, in the launcher)", str(REPO_ROOT / "port" / "fonts" / "OFL-Rajdhani.txt")),
]

APPIMAGE_REQUIRED_EXECS = ("AppRun", f"usr/bin/{TARGET}", f"usr/bin/{TARGET}-sse4", "usr/bin/libphonon.so")
APPIMAGE_REQUIRED_FILES = (
    f"{TARGET}.desktop",
    f"{TARGET}.png",
    "recomplauncher.json",
    f"usr/share/doc/{TARGET}/README.txt",
    f"usr/share/doc/{TARGET}/THIRD-PARTY-NOTICES.txt",
    f"usr/share/doc/{TARGET}/LICENSE.txt",
)


def fail(msg: str) -> None:
    raise SystemExit(f"release: {msg}")


def engine_tool(name: str):
    """One of engine/tools' modules (linux, win_cross, package, deps_cache, port)."""
    if str(ENGINE_TOOLS) not in sys.path:
        sys.path[:0] = [str(ENGINE_TOOLS), str(REPO_ROOT / "engine")]
    return __import__(name)


def load_release_meta(game_jsons=GAME_JSONS) -> dict:
    """games/ac3/game.json's, checked to carry the same version and release as Silent Line's."""
    metas = [json.loads(Path(p).read_text(encoding="utf-8")) for p in game_jsons]
    for key in ("version", "release"):
        if any(m.get(key) != metas[0].get(key) for m in metas[1:]):
            fail(f"games/*/game.json disagree on {key!r}: " + ", ".join(repr(m.get(key)) for m in metas))
    return metas[0]


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def run_cmd(cmd: list[str], dry_run: bool = False, **kw) -> None:
    print("+ " + " ".join(shlex.quote(c) for c in cmd), flush=True)
    if dry_run:
        return
    result = subprocess.run(cmd, cwd=REPO_ROOT, **kw)
    if result.returncode != 0:
        fail(f"command failed (exit {result.returncode}): {cmd[0]}")


def cmake_common(generated: str, sse4: bool, lto: bool) -> list[str]:
    return [
        "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
        "-DLAYERED_BUILD_GAMES=both",
        f"-DLAYERED_GENERATED_DIR={generated}",
        f"-DPS2HOST_AVX2={'OFF' if sse4 else 'ON'}",
        f"-DPS2HOST_LTO={'ON' if lto else 'OFF'}",
    ]


def build_linux_docker(jobs: int, lto: bool, dry_run: bool) -> None:
    """Both executables in linux.py's Ubuntu 22.04 image (the repository at /src, the build in a volume)."""
    linux = engine_tool("linux")
    deps_cache = engine_tool("deps_cache")
    if not dry_run:
        linux.image()
    cache_root = deps_cache.default_cache_dir()
    dep_dirs = deps_cache.ensure_deps(cache_root) if (cache_root and not dry_run) else {}
    mounts = ["-v", f"{REPO_ROOT}:/src", "-v", f"{DOCKER_VOLUME}:/build"]
    extra: list[str] = ["-DPS2_HOST_GLSLANG=/opt/glslang/bin/glslang",
                        "-DCMAKE_EXE_LINKER_FLAGS=-static-libstdc++ -static-libgcc"]
    if dep_dirs:
        mounts += ["-v", f"{cache_root}:/deps:ro"]
        extra += deps_cache.cmake_args(dep_dirs, root_override="/deps")
        extra += ["-DCMAKE_C_FLAGS=-ffile-prefix-map=/deps/=_deps/", "-DCMAKE_CXX_FLAGS=-ffile-prefix-map=/deps/=_deps/"]
    steps = ["set -e", "export CCACHE_DIR=/build/ccache", "mkdir -p /src/build/linux"]
    for sse4 in (False, True):
        folder = TARGET + ("-sse4" if sse4 else "")
        configure = ["cmake", "-S", "/src", "-B", f"/build/{folder}",
                     "-DCMAKE_C_COMPILER=clang-19", "-DCMAKE_CXX_COMPILER=clang++-19",
                     "-DCMAKE_C_COMPILER_LAUNCHER=ccache", "-DCMAKE_CXX_COMPILER_LAUNCHER=ccache",
                     *cmake_common("/src/build/generated", sse4, lto), *extra]
        steps += [
            " ".join(shlex.quote(c) for c in configure)
            + f" > /build/{folder}.configure.log 2>&1 || {{ cat /build/{folder}.configure.log >&2; exit 1; }}",
            f"cmake --build /build/{folder} --target {TARGET} -j {jobs}",
            f"cp /build/{folder}/{TARGET} /src/build/linux/{folder}",
        ]
    steps += [f"cp /build/{TARGET}/libphonon.so /src/build/linux/libphonon.so",
              linux._export_licences_script(f"/build/{TARGET}", "/src/build/linux/cmake", dep_dirs=dep_dirs),
              f"chown -R {os.getuid()}:{os.getgid()} /src/build/linux"]
    run_cmd(["docker", "run", "--rm", *mounts, "-w", "/src", "ps2port-linux", "bash", "-c", " && ".join(steps)],
            dry_run=dry_run)


def build_windows(jobs: int, lto: bool, dry_run: bool) -> None:
    """Both executables with win_cross.py's clang-cl + lld-link + xwin toolchain."""
    win = engine_tool("win_cross")
    deps_cache = engine_tool("deps_cache")
    sysroot = win.default_sysroot()
    tools = {name: shutil.which(name) or name for name in ("clang-cl", "lld-link", "llvm-rc", "llvm-lib", "cmake", "ninja")}
    glslang = os.environ.get("PS2_HOST_GLSLANG") or shutil.which("glslang") or shutil.which("glslangValidator") or "glslang"
    cache_root = deps_cache.default_cache_dir()
    dep_dirs: dict = {}
    toolchain = BUILD_DIR / "win-cross" / "toolchain-win64.cmake"
    if not dry_run:
        tools = win.require_tools()
        win.setup_sysroot(sysroot)
        dep_dirs = deps_cache.ensure_deps(cache_root) if cache_root else {}
        win.write_toolchain(str(toolchain), sysroot, tools, deps_cache_dir=cache_root if dep_dirs else None)
        WINDOWS_OUT.mkdir(parents=True, exist_ok=True)
    for sse4 in (False, True):
        binary = BUILD_DIR / "win-cross" / ("cmake-sse4" if sse4 else "cmake")
        configure = [tools["cmake"], "-S", str(REPO_ROOT), "-B", str(binary),
                     f"-DCMAKE_TOOLCHAIN_FILE={toolchain}", f"-DCMAKE_MAKE_PROGRAM={tools['ninja']}",
                     f"-DPS2_HOST_GLSLANG={glslang}", f"-DPS2HOST_LTO_JOBS={max(1, jobs // 2)}",
                     *cmake_common(str(BUILD_DIR / "generated"), sse4, lto)]
        if dep_dirs:
            configure += deps_cache.cmake_args(dep_dirs)
        run_cmd(configure, dry_run=dry_run)
        run_cmd([tools["cmake"], "--build", str(binary), "--target", TARGET, "-j", str(jobs)], dry_run=dry_run)
        if not dry_run:
            shutil.copy2(binary / f"{TARGET}.exe", WINDOWS_OUT / f"{TARGET}{'-sse4' if sse4 else ''}.exe")
            if not sse4:
                shutil.copy2(binary / "phonon.dll", WINDOWS_OUT / "phonon.dll")


def engine_package():
    """engine/tools/package.py, its notices with the launcher's fonts and stb headers added."""
    pkg = engine_tool("package")
    pkg.FILE_LICENCES = [l for l in pkg.FILE_LICENCES if l not in FONT_LICENCES] + FONT_LICENCES
    # stb_truetype (the launcher's text) and stb_easy_font are built in too, under stb_image's licence.
    pkg.HEADER_LICENCES = [("stb_image, stb_truetype, stb_easy_font", h, start) if h == "stb_image.h" else (n, h, start)
                           for n, h, start in pkg.HEADER_LICENCES]
    return pkg


def package_linux(meta: dict) -> None:
    if not (LINUX_OUT / "libphonon.so").is_file():
        fail(f"no Steam Audio runtime at {LINUX_OUT / 'libphonon.so'}: build Linux first")
    engine_package().package_linux(str(REPO_ROOT), TARGET, TITLE, meta["version"], meta["release"],
                                   str(BUILD_DIR), str(LINUX_OUT / "cmake"), str(REPO_ROOT), fmt="all")


def package_windows(meta: dict) -> Path:
    """package.py's Windows zip, for an executable not named after a game directory."""
    pkg = engine_package()
    exe, exe_sse4, phonon = (WINDOWS_OUT / f"{TARGET}.exe", WINDOWS_OUT / f"{TARGET}-sse4.exe",
                             WINDOWS_OUT / "phonon.dll")
    for path in (exe, exe_sse4, phonon):
        if not path.is_file():
            fail(f"no {path}: build Windows first")
    roots = {os.path.expanduser("~"), str(REPO_ROOT)}
    dlls = [pkg.check_executable(str(BUILD_DIR), str(p), roots) for p in (exe, exe_sse4)][0]
    cmake = BUILD_DIR / "win-cross" / "cmake"
    notices = pkg.notices(TITLE, str(cmake / "_deps"), str(cmake / "ps2host" / "third_party"))
    readme = (REPO_ROOT / "port" / "release" / "README.txt").read_text(encoding="utf-8").replace("{version}", meta["version"])
    manifest = (REPO_ROOT / "recomplauncher.json").read_text(encoding="utf-8")
    name = f"{meta['release']['name']}-{meta['version']}"
    RELEASE_DIR.mkdir(parents=True, exist_ok=True)
    out = RELEASE_DIR / f"{name}-windows-x64.zip"
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        z.write(exe, f"{name}/{TARGET}.exe")
        z.write(exe_sse4, f"{name}/{TARGET}-sse4.exe")
        z.write(phonon, f"{name}/phonon.dll")
        z.writestr(f"{name}/README.txt", readme.replace("\n", "\r\n"))
        z.writestr(f"{name}/THIRD-PARTY-NOTICES.txt", notices)
        z.writestr(f"{name}/recomplauncher.json", manifest)
        for inside, source in meta["release"].get("extras", {}).items():
            z.writestr(f"{name}/{inside}", (REPO_ROOT / source).read_text(encoding="utf-8").replace("\n", "\r\n"))
    print(f"release: {out.name} ({out.stat().st_size / 1e6:.1f} MB; imports {', '.join(dlls)})", flush=True)
    return out


def verify_appimage(appimage_path: Path) -> None:
    """The AppImage extracts and holds both executables, Steam Audio, the README and the notices."""
    if not appimage_path.is_file() or not os.access(appimage_path, os.X_OK):
        fail(f"AppImage missing or not executable: {appimage_path}")
    with tempfile.TemporaryDirectory(prefix="layered-appimage-check-") as tmp:
        env = dict(os.environ, APPIMAGE_EXTRACT_AND_RUN="1")
        res = subprocess.run([str(appimage_path.resolve()), "--appimage-extract"],
                             cwd=tmp, env=env, capture_output=True, text=True)
        if res.returncode != 0:
            fail(f"AppImage extract failed ({res.returncode}): {(res.stdout + res.stderr)[-1000:]}")
        root = Path(tmp) / "squashfs-root"
        for rel in APPIMAGE_REQUIRED_EXECS:
            if not (root / rel).is_file() or not os.access(root / rel, os.X_OK):
                fail(f"AppImage missing executable {rel}")
        for rel in APPIMAGE_REQUIRED_FILES:
            if not (root / rel).is_file():
                fail(f"AppImage missing file {rel}")
    print(f"release: AppImage structure verified: {appimage_path.name}", flush=True)


def write_checksums(release_dir: Path) -> Path:
    files = sorted(p for p in release_dir.iterdir()
                   if p.is_file() and p.name.endswith((".zip", ".tar.gz", ".AppImage")))
    if not files:
        fail(f"no release archives found in {release_dir}")
    lines = [f"{sha256_file(p)}  {p.name}" for p in files]
    out = release_dir / "SHA256SUMS.txt"
    out.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print("\nSHA256SUMS.txt:\n" + "\n".join("  " + line for line in lines))
    return out


def parse_targets(args: argparse.Namespace) -> set[str]:
    if args.linux_only and args.windows_only:
        fail("cannot combine --linux-only and --windows-only")
    if args.linux_only:
        return {"linux"}
    if args.windows_only:
        return {"windows"}
    return {"linux", "windows"}


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--linux-only", action="store_true", help="build and package Linux x64 only")
    parser.add_argument("--windows-only", action="store_true", help="build and package Windows x64 only")
    parser.add_argument("--package-only", action="store_true", help="package the existing builds, no build")
    parser.add_argument("--lto", action="store_true", help="ThinLTO (a long, memory-hungry link)")
    parser.add_argument("--jobs", type=int, default=0, help="compile jobs (default: port.py's, by CPU and RAM)")
    parser.add_argument("--dry-run", action="store_true", help="print the build commands, build and package nothing")
    return parser


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    targets = parse_targets(args)
    meta = load_release_meta()
    jobs = args.jobs or engine_tool("port")._build_jobs()
    print(f"=== Layered release v{meta['version']} ({', '.join(sorted(targets))}) ===", flush=True)

    if not args.package_only:
        for gid in ("ac3", "ac3sl"):
            if not (REPO_ROOT / "games" / gid / "src" / "lifted").is_dir() and not args.dry_run:
                fail(f"games/{gid}/src/lifted is missing: run scripts/build_layered.py pipeline first")
        run_cmd([sys.executable, str(REPO_ROOT / "scripts" / "build_layered.py"), "generate"], dry_run=args.dry_run)
        if "linux" in targets:
            build_linux_docker(jobs, args.lto, args.dry_run)
        if "windows" in targets:
            build_windows(jobs, args.lto, args.dry_run)
    if args.dry_run:
        return 0

    RELEASE_DIR.mkdir(parents=True, exist_ok=True)
    for stale in RELEASE_DIR.iterdir():  # (a platform built alone keeps the other's packages)
        if any(f"-{t}-x64." in stale.name for t in targets) or stale.name == "SHA256SUMS.txt":
            stale.unlink()
    if "linux" in targets:
        package_linux(meta)
        verify_appimage(RELEASE_DIR / f"{meta['release']['name']}-{meta['version']}-linux-x64.AppImage")
    if "windows" in targets:
        package_windows(meta)
    write_checksums(RELEASE_DIR)
    print(f"\nArtifacts: {RELEASE_DIR}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
