#!/usr/bin/env python3
"""Generate the Affogato UI's embedded assets as C++ includes: the OFL
Orbitron/Rajdhani TTF fonts (port/fonts), the Layered brand art
(assets/icon.png, docs/brand/patch/layered-patch-1024.png) and the in-game
settings panel's catalog (launcher/settings.json, the Python launcher's).

Stdlib only, invoked at CMake build time by CMakeLists.txt. Ported from
Deimos's gen_settings_assets.py.
"""

from __future__ import annotations

import argparse
import json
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


def c_str(s: str) -> str:
    out = ['"']
    for ch in s:
        if ch in '\\"':
            out.append("\\" + ch)
        elif ord(ch) < 32 or ord(ch) >= 127:
            # (octal, not hex: a hex escape would run on into a following digit or a-f)
            out.extend(f"\\{b:03o}" for b in ch.encode("utf-8"))
        else:
            out.append(ch)
    out.append('"')
    return "".join(out)


def platform_mask(platforms: list[str] | None) -> str:
    names = {"linux": "kPlatLinux", "windows": "kPlatWindows"}
    parts = [names[p] for p in platforms or [] if p in names]
    if platforms is None:
        return "kPlatAll"
    return " | ".join(parts) if parts else "0"     # (as catalog_rows: listed for none of ours, shown on none)


def gen_catalog(catalog_path: str) -> str:
    with open(catalog_path, "r", encoding="utf-8") as f:
        data = json.load(f)
    kinds = {"choice": "kChoice", "slider": "kSlider", "key": "kKey", "path": "kPath"}
    lines = ["// Generated from launcher/settings.json by gen_launcher_assets.py. Do not edit.", ""]
    tabs = []
    for ti, tab in enumerate(data.get("tabs", [])):
        rows = []
        for ri, row in enumerate(tab.get("rows", [])):
            kind = row.get("kind", "choice")
            if kind not in kinds:
                raise ValueError(f"Unknown setting kind: {kind!r} in row {row.get('key')!r}")
            values = row.get("values") or []
            labels = row.get("labels") or values
            val_sym = lbl_sym = "nullptr"
            if values:
                val_sym, lbl_sym = f"kTab{ti}Row{ri}Values", f"kTab{ti}Row{ri}Labels"
                lines.append(f"static const char* const {val_sym}[] = {{" + ", ".join(c_str(str(v)) for v in values) + "};")
                lines.append(f"static const char* const {lbl_sym}[] = {{" + ", ".join(c_str(str(v)) for v in labels) + "};")
            rows.append("    {" + ", ".join([
                c_str(str(row["key"])), c_str(str(row["label"])), "SettingKind::" + kinds[kind], val_sym, lbl_sym,
                str(len(values)), str(int(row.get("min", 0))), str(int(row.get("max", 0))), str(int(row.get("step", 1))),
                c_str(str(row.get("unit", ""))), c_str(str(row.get("default", ""))), c_str(str(row.get("help", ""))),
                c_str(str(row.get("screen", ""))), platform_mask(row.get("platforms")),
            ]) + "},")
        lines.append(f"static const CatalogRow kTab{ti}Rows[] = {{")
        lines.extend(rows)
        lines.append("};")
        tabs.append(f"    {{{c_str(tab['id'])}, {c_str(tab['title'])}, kTab{ti}Rows, {len(rows)}}},")
    lines.append("static const CatalogTab kCatalogTabs[] = {")
    lines.extend(tabs)
    lines.append("};")
    lines.append(f"static constexpr int kCatalogTabCount = {len(tabs)};")
    lines.append("")
    return "\n".join(lines)


def main() -> None:
    parser = argparse.ArgumentParser(description="Generate the Layered Affogato UI's font, art and catalog includes.")
    parser.add_argument("--fonts", required=True, help="Directory with the Orbitron/Rajdhani TTF files")
    parser.add_argument("--out-fonts", required=True, help="Output path for launcher_fonts.inc")
    parser.add_argument("--art-icon", required=True, help="Path to assets/icon.png")
    parser.add_argument("--art-patch", required=True, help="Path to docs/brand/patch/layered-patch-1024.png")
    parser.add_argument("--out-art", required=True, help="Output path for launcher_art.inc")
    parser.add_argument("--catalog", required=True, help="Path to launcher/settings.json")
    parser.add_argument("--out-catalog", required=True, help="Output path for settings_catalog.inc")
    args = parser.parse_args()

    write_if_changed(args.out_fonts, blobs(
        "// Generated from port/fonts/*.ttf (SIL OFL 1.1) by gen_launcher_assets.py. Do not edit.",
        [(os.path.join(args.fonts, name), symbol) for name, symbol in FONTS]))
    write_if_changed(args.out_art, blobs(
        "// Generated from the Layered brand PNGs by gen_launcher_assets.py. Do not edit.",
        [(args.art_icon, "kArtIconPng"), (args.art_patch, "kArtPatchPng")]))
    write_if_changed(args.out_catalog, gen_catalog(args.catalog))


if __name__ == "__main__":
    main()
