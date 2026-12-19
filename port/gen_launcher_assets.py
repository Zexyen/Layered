#!/usr/bin/env python3
"""Generate the in-window Affogato launcher's embedded assets as C++ includes:
the OFL Orbitron/Rajdhani TTF fonts (port/fonts) and the Layered brand art
(assets/icon.png, docs/brand/patch/layered-patch-1024.png).

Stdlib only, invoked at CMake build time by CMakeLists.txt. Ported from
Deimos's gen_settings_assets.py, without its settings catalog (Layered has no
in-game settings panel).
"""

from __future__ import annotations

import argparse
import os

FONTS = [
    ("orbitron-700.ttf", "kFontOrbitron700"),
    ("orbitron-900.ttf", "kFontOrbitron900"),
    ("rajdhani-600.ttf", "kFontRajdhani600"),
    ("rajdhani-700.ttf", "kFontRajdhani700"),
]


def write_if_changed(path: str, content: str) -> None:
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    if os.path.exists(path):
        with open(path, "r", encoding="utf-8") as f:
            if f.read() == content:
                return
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(content)


def blobs(header: str, specs: list[tuple[str, str]]) -> str:
    lines = [header, ""]
    for path, symbol in specs:
        with open(path, "rb") as f:
            blob = f.read()
        lines.append(f"static constexpr unsigned char {symbol}[] = {{")
        for i in range(0, len(blob), 20):
            lines.append("    " + ",".join(f"0x{b:02x}" for b in blob[i : i + 20]) + ",")
        lines.append("};")
        lines.append(f"static constexpr int {symbol}Size = {len(blob)};")
        lines.append("")
    return "\n".join(lines)


def main() -> None:
    parser = argparse.ArgumentParser(description="Generate the Layered launcher's font and art includes.")
    parser.add_argument("--fonts", required=True, help="Directory with the Orbitron/Rajdhani TTF files")
    parser.add_argument("--out-fonts", required=True, help="Output path for launcher_fonts.inc")
    parser.add_argument("--art-icon", required=True, help="Path to assets/icon.png")
    parser.add_argument("--art-patch", required=True, help="Path to docs/brand/patch/layered-patch-1024.png")
    parser.add_argument("--out-art", required=True, help="Output path for launcher_art.inc")
    args = parser.parse_args()

    write_if_changed(args.out_fonts, blobs(
        "// Generated from port/fonts/*.ttf (SIL OFL 1.1) by gen_launcher_assets.py. Do not edit.",
        [(os.path.join(args.fonts, name), symbol) for name, symbol in FONTS]))
    write_if_changed(args.out_art, blobs(
        "// Generated from the Layered brand PNGs by gen_launcher_assets.py. Do not edit.",
        [(args.art_icon, "kArtIconPng"), (args.art_patch, "kArtPatchPng")]))


if __name__ == "__main__":
    main()
