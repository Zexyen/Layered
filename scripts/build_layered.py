#!/usr/bin/env python3
"""Unified build pipeline for Layered (Armored Core 3 + Silent Line).

Drives the single ps2-port-engine lifter & VU recompiler across both games,
wraps each game's lifted C++ into its own C++ namespace so both link into a
single executable (`build/layered`), merges and deduplicates VU microprograms,
and builds/runs the unified port.

Examples:
    python3 scripts/build_layered.py pipeline
    python3 scripts/build_layered.py pipeline --games ac3        # fast single-game dev build
    python3 scripts/build_layered.py pipeline --ac3-disc /path/to/ac3.chd --sl-disc /path/to/sl.chd
    python3 scripts/build_layered.py run --title ac3 -- --window --gpu --audio
    python3 scripts/build_layered.py run --title ac3sl -- --window --gpu --audio
"""

from __future__ import annotations

import argparse
import csv
import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
ENGINE_TOOLS = REPO_ROOT / "engine" / "tools"
BUILD_ROOT = REPO_ROOT / "build"
GEN_ROOT = BUILD_ROOT / "generated"

GAMES = {
    "ac3": {
        "dir": REPO_ROOT / "games" / "ac3",
        "namespace": "layered_ac3",
    },
    "ac3sl": {
        "dir": REPO_ROOT / "games" / "ac3sl",
        "namespace": "layered_ac3sl",
    },
}

_FUNCTION_RE = re.compile(r"^void F_([0-9A-F]{8})\(lifted::Context& c\) \{$", re.M)


def _selected_games(choice: str) -> list[str]:
    if choice == "both":
        return ["ac3", "ac3sl"]
    if choice in GAMES:
        return [choice]
    raise SystemExit(f"unknown --games value: {choice!r}")


def _load_game_json(game_id: str) -> dict:
    path = GAMES[game_id]["dir"] / "game.json"
    with open(path, encoding="utf-8") as handle:
        return json.load(handle)


def _run(cmd: list[str], cwd: Path = REPO_ROOT) -> None:
    print("+", " ".join(cmd), flush=True)
    subprocess.run(cmd, cwd=cwd, check=True)


def _write_if_changed(path: Path, text: str) -> bool:
    path.parent.mkdir(parents=True, exist_ok=True)
    if path.exists() and path.read_text(encoding="utf-8") == text:
        return False
    path.write_text(text, encoding="utf-8")
    return True


def _resolve_disc(game_id: str, override: str | None) -> Path:
    if override:
        p = Path(override).expanduser().resolve()
        if not p.is_file():
            raise SystemExit(f"{game_id}: disc image not found: {p}")
        return p
    meta = _load_game_json(game_id)
    game_dir = GAMES[game_id]["dir"]
    candidate = (game_dir / meta["iso"]).resolve()
    if candidate.is_file():
        return candidate
    raise SystemExit(
        f"{game_id}: disc image not found at {candidate}. "
        f"Place your disc there or pass --{'ac3' if game_id == 'ac3' else 'sl'}-disc <path>."
    )


def cmd_extract(args: argparse.Namespace) -> None:
    for gid in _selected_games(args.games):
        meta = _load_game_json(gid)
        override = args.ac3_disc if gid == "ac3" else args.sl_disc
        disc = _resolve_disc(gid, override)
        out_dir = GAMES[gid]["dir"] / "extracted"
        out_dir.mkdir(parents=True, exist_ok=True)
        _run([
            sys.executable,
            str(ENGINE_TOOLS / "isotool.py"),
            "extract",
            str(disc),
            meta["executable"],
            "-o",
            str(out_dir),
        ])


def cmd_analyze(args: argparse.Namespace) -> None:
    for gid in _selected_games(args.games):
        gdir = GAMES[gid]["dir"]
        _run([sys.executable, str(ENGINE_TOOLS / "analyze.py"), "--game", str(gdir)])
        _run([sys.executable, str(ENGINE_TOOLS / "signatures.py"), "--game", str(gdir), "name"])
        vu_out = gdir / "build" / "vu_discovered.txt"
        vu_out.parent.mkdir(parents=True, exist_ok=True)
        _run([
            sys.executable,
            str(ENGINE_TOOLS / "vudiscover.py"),
            "--game",
            str(gdir),
            "--out",
            str(vu_out),
        ])


def cmd_lift(args: argparse.Namespace) -> None:
    for gid in _selected_games(args.games):
        gdir = GAMES[gid]["dir"]
        cmd = [sys.executable, str(ENGINE_TOOLS / "lift.py"), "--game", str(gdir)]
        if args.verify:
            cmd += ["--structure", "--emit", "--csv"]
        else:
            cmd += ["--no-verify", "--emit"]
        if args.jobs:
            cmd += ["--jobs", str(args.jobs)]
        _run(cmd)


def _read_names(game_dir: Path) -> dict[int, str]:
    names: dict[int, str] = {}
    csv_path = game_dir / "config" / "names.csv"
    if not csv_path.is_file():
        return names
    with open(csv_path, encoding="utf-8", newline="") as handle:
        for row in csv.DictReader(handle):
            addr_s = (row.get("address") or "").strip()
            name = (row.get("name") or "").strip()
            if addr_s and name:
                names[int(addr_s, 16)] = name
    return names


def _read_db_functions(game_dir: Path) -> tuple[set[int], dict[int, int]]:
    db_path = game_dir / "build" / "functions.json"
    if not db_path.is_file():
        return set(), {}
    db = json.loads(db_path.read_text(encoding="utf-8"))
    all_addrs: set[int] = set()
    sizes: dict[int, int] = {}
    funcs = db.get("functions", [])
    items = funcs.values() if isinstance(funcs, dict) else funcs
    for fn in items:
        addr = fn.get("addr")
        if addr is None:
            continue
        if isinstance(addr, str):
            addr = int(addr, 16)
        all_addrs.add(addr)
        sizes[addr] = int(fn.get("size") or 0)
    return all_addrs, sizes


def _read_discovered_pairs(game_dir: Path) -> set[tuple[int, int]]:
    pairs: set[tuple[int, int]] = set()
    for p in (game_dir / "config" / "discovered.txt", game_dir / "build" / "discovered.txt"):
        if not p.is_file():
            continue
        for raw in p.read_text(encoding="utf-8").splitlines():
            line = raw.split("#", 1)[0].strip()
            if not line:
                continue
            parts = line.split()
            if len(parts) >= 2:
                pairs.add((int(parts[0], 16), int(parts[1], 16)))
    return pairs


def _generate_discovered_sources(game_id: str, gdir: Path, ns: str, out_dir: Path,
                                 already_translated: set[int]) -> set[int]:
    pairs = {p for p in _read_discovered_pairs(gdir) if p[0] not in already_translated}
    disc_cpp = out_dir / f"discovered_{game_id}.cpp"
    if not pairs:
        if disc_cpp.exists():
            disc_cpp.unlink()
        return set()

    sys.path[:0] = [str(ENGINE_TOOLS), str(REPO_ROOT / "engine")]
    from ps2decomp import game as game_config
    import port as engine_port

    g = game_config.load(str(gdir))
    found = engine_port.discovered_functions(g, "", pairs)
    if not found:
        if disc_cpp.exists():
            disc_cpp.unlink()
        return set()

    chunks = [
        f"/* Generated by scripts/build_layered.py: discovered functions for {game_id}. */",
        '#include "ps2rt/lifted.h"',
        "",
        f"namespace {ns} {{",
        "using namespace generated;",
        "using namespace lifted;",
        "",
    ]
    for run, (source, text) in sorted(found.items()):
        chunks.append(f"/* discovered at 0x{run:08X} (from 0x{source:08X}) */")
        chunks.append(text)
    chunks.append(f"}}  // namespace {ns}")
    chunks.append("")
    _write_if_changed(disc_cpp, "\n".join(chunks))
    return set(found.keys())


def _generate_game_sources(game_id: str) -> None:
    gdir = GAMES[game_id]["dir"]
    ns = GAMES[game_id]["namespace"]
    lifted_dir = gdir / "src" / "lifted"
    if not lifted_dir.is_dir():
        raise SystemExit(
            f"{game_id}: lifted sources not found in {lifted_dir}. Run `lift` first."
        )

    out_dir = GEN_ROOT / game_id
    out_dir.mkdir(parents=True, exist_ok=True)

    lifted_files = sorted(p for p in lifted_dir.glob("*.cpp"))
    if not lifted_files:
        raise SystemExit(f"{game_id}: no lifted .cpp files in {lifted_dir}")

    translated_addrs: set[int] = set()
    expected_wrappers: set[str] = set()

    for src in lifted_files:
        text = src.read_text(encoding="utf-8")
        translated_addrs.update(int(m.group(1), 16) for m in _FUNCTION_RE.finditer(text))
        rel_include = os.path.relpath(src, out_dir).replace("\\", "/")
        wrapper_name = f"wrap_{src.name}"
        expected_wrappers.add(wrapper_name)
        wrapper_code = (
            f"/* Generated by scripts/build_layered.py: namespace wrapper for {game_id}. */\n"
            f"#include \"ps2rt/lifted.h\"\n\n"
            f"namespace {ns} {{\n"
            f"#include \"{rel_include}\"\n"
            f"}}  // namespace {ns}\n"
        )
        _write_if_changed(out_dir / wrapper_name, wrapper_code)

    # Remove stale wrapper files if the chunk count changed.
    for existing in out_dir.glob("wrap_*.cpp"):
        if existing.name not in expected_wrappers:
            existing.unlink()

    discovered_addrs = _generate_discovered_sources(game_id, gdir, ns, out_dir, translated_addrs)
    all_translated = translated_addrs | discovered_addrs

    all_db_addrs, sizes = _read_db_functions(gdir)
    names = _read_names(gdir)
    untranslated = all_db_addrs - all_translated
    entries = sorted(all_translated | untranslated)

    lines = [
        f"/* Generated by scripts/build_layered.py: dispatch table for {game_id}. */",
        '#include "ps2host/host.h"',
        "",
        f"namespace {ns} {{",
        "",
    ]
    for addr in sorted(all_translated):
        lines.append(f"void F_{addr:08X}(lifted::Context& c);")
    lines += [
        "",
        "extern const ps2host::FunctionEntry kGuestFunctions[] = {",
    ]
    for addr in entries:
        name = names.get(addr)
        label = f'"{name.replace(chr(34), "")}"' if name else "nullptr"
        code = f"F_{addr:08X}" if addr in all_translated else "nullptr"
        size = sizes.get(addr, 0)
        lines.append(f"    {{0x{addr:08X}u, {code}, {label}, {size}u}},")
    lines += [
        "};",
        f"extern const std::size_t kGuestFunctionCount = {len(entries)};",
        "",
        f"}}  // namespace {ns}",
        "",
    ]
    _write_if_changed(out_dir / f"dispatch_{game_id}.cpp", "\n".join(lines))
    print(
        f"[generate] {game_id}: {len(translated_addrs)} translated, "
        f"{len(discovered_addrs)} discovered, {len(untranslated)} untranslated "
        f"({len(lifted_files)} wrapped units)",
        flush=True,
    )


def _generate_vu_sources(games: list[str]) -> None:
    manifests: list[Path] = []
    for gid in games:
        for candidate in (
            GAMES[gid]["dir"] / "build" / "vu_discovered.txt",
            GAMES[gid]["dir"] / "build" / "vu_programs.txt",
        ):
            if candidate.is_file():
                manifests.append(candidate)
    vu_dir = GEN_ROOT / "vu"
    vu_dir.mkdir(parents=True, exist_ok=True)
    if not manifests:
        print("[generate] vu: no manifests found; skipping AOT VU compilation", flush=True)
        return
    cmd = [sys.executable, str(ENGINE_TOOLS / "vurecomp.py"), "--out-dir", str(vu_dir)]
    for m in manifests:
        cmd += ["--manifest", str(m)]
    _run(cmd)


def cmd_generate(args: argparse.Namespace) -> None:
    games = _selected_games(args.games)
    for gid in games:
        _generate_game_sources(gid)
    _generate_vu_sources(games)


def _cmake_build_dir(args: argparse.Namespace) -> Path:
    suffix = args.games
    if args.sse4:
        suffix += "-sse4"
    if args.debug:
        suffix += "-debug"
    return BUILD_ROOT / f"cmake-{suffix}"


def cmd_build(args: argparse.Namespace) -> None:
    cmd_generate(args)
    bdir = _cmake_build_dir(args)
    build_type = "Debug" if args.debug else "RelWithDebInfo"

    cmake_args = [
        "cmake",
        "-S", str(REPO_ROOT),
        "-B", str(bdir),
        f"-DCMAKE_BUILD_TYPE={build_type}",
        f"-DLAYERED_BUILD_GAMES={args.games}",
        f"-DLAYERED_GENERATED_DIR={GEN_ROOT}",
        f"-DPS2HOST_AVX2={'OFF' if args.sse4 else 'ON'}",
        f"-DPS2HOST_LTO={'ON' if args.lto else 'OFF'}",
    ]

    if shutil.which("ninja"):
        cmake_args += ["-G", "Ninja"]
    if os.name != "nt" and shutil.which("clang") and shutil.which("clang++"):
        cmake_args += [
            "-DCMAKE_C_COMPILER=clang",
            "-DCMAKE_CXX_COMPILER=clang++",
        ]

    _run(cmake_args)

    build_cmd = ["cmake", "--build", str(bdir), "--target", "layered"]
    if args.jobs:
        build_cmd += ["--parallel", str(args.jobs)]
    _run(build_cmd)

    exe_name = "layered.exe" if os.name == "nt" else "layered"
    built = bdir / exe_name
    link = BUILD_ROOT / exe_name
    if built.is_file():
        shutil.copy2(built, link)
        # Steam Audio is loaded from beside the executable (Headphones mode falls back without it).
        for runtime in ("phonon.dll", "libphonon.so", "libphonon.dylib"):
            if (bdir / runtime).is_file():
                shutil.copy2(bdir / runtime, BUILD_ROOT / runtime)
        print(f"[build] ready: {link}", flush=True)


def cmd_pipeline(args: argparse.Namespace) -> None:
    cmd_extract(args)
    cmd_analyze(args)
    cmd_lift(args)
    cmd_build(args)


def cmd_run(args: argparse.Namespace) -> None:
    exe_name = "layered.exe" if os.name == "nt" else "layered"
    exe = BUILD_ROOT / exe_name
    if not exe.is_file():
        raise SystemExit(f"executable not found at {exe}; run `build` or `pipeline` first")
    cmd = [str(exe)]
    if args.title:
        cmd += ["--title", args.title]
    extra = list(args.extra)
    if extra and extra[0] == "--":
        extra = extra[1:]
    cmd += extra
    _run(cmd)


def main() -> None:
    parser = argparse.ArgumentParser(description="Layered unified build pipeline (AC3 + Silent Line)")
    sub = parser.add_subparsers(dest="command", required=True)

    def add_common(p: argparse.ArgumentParser) -> None:
        p.add_argument("--games", choices=("both", "ac3", "ac3sl"), default="both",
                       help="Which game(s) to process/link (default: both)")
        p.add_argument("--ac3-disc", help="Path to Armored Core 3 disc image (.chd/.iso)")
        p.add_argument("--sl-disc", help="Path to Silent Line disc image (.chd/.iso)")

    p_ext = sub.add_parser("extract", help="Extract game ELF(s) from player disc image(s)")
    add_common(p_ext)
    p_ext.set_defaults(func=cmd_extract)

    p_ana = sub.add_parser("analyze", help="Run analyze.py, signatures.py, and vudiscover.py")
    add_common(p_ana)
    p_ana.set_defaults(func=cmd_analyze)

    p_lift = sub.add_parser("lift", help="Lift game ELF(s) to C++")
    add_common(p_lift)
    p_lift.add_argument("--verify", action="store_true", help="Run full differential verification")
    p_lift.add_argument("-j", "--jobs", type=int, help="Parallel worker count")
    p_lift.set_defaults(func=cmd_lift)

    p_gen = sub.add_parser("generate", help="Generate namespace wrappers, dispatch tables, and merged VU C++")
    add_common(p_gen)
    p_gen.set_defaults(func=cmd_generate)

    p_bld = sub.add_parser("build", help="Generate glue and compile the unified layered executable")
    add_common(p_bld)
    p_bld.add_argument("--lto", action="store_true", help="Enable ThinLTO (slower link, faster runtime)")
    p_bld.add_argument("--sse4", action="store_true", help="Build SSE4.1 fallback instead of AVX2")
    p_bld.add_argument("--debug", action="store_true", help="Debug build")
    p_bld.add_argument("-j", "--jobs", type=int, help="Parallel compile jobs")
    p_bld.set_defaults(func=cmd_build)

    p_pipe = sub.add_parser("pipeline", help="Run extract -> analyze -> lift -> build end-to-end")
    add_common(p_pipe)
    p_pipe.add_argument("--verify", action="store_true", help="Run full differential verification during lift")
    p_pipe.add_argument("--lto", action="store_true", help="Enable ThinLTO")
    p_pipe.add_argument("--sse4", action="store_true", help="Build SSE4.1 fallback instead of AVX2")
    p_pipe.add_argument("--debug", action="store_true", help="Debug build")
    p_pipe.add_argument("-j", "--jobs", type=int, help="Parallel jobs")
    p_pipe.set_defaults(func=cmd_pipeline)

    p_run = sub.add_parser("run", help="Run the built layered executable")
    p_run.add_argument("--title", choices=("ac3", "ac3sl"), help="Select game directly")
    p_run.add_argument("extra", nargs=argparse.REMAINDER, help="Arguments forwarded to layered")
    p_run.set_defaults(func=cmd_run)

    args = parser.parse_args()
    args.func(args)


if __name__ == "__main__":
    main()
