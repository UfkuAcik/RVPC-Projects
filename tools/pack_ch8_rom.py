#!/usr/bin/env python3
"""Convert a standard CHIP-8 (.ch8) ROM binary into a C array snippet.

Usage:
    python tools/pack_ch8_rom.py path/to/game.ch8 --name my_game
"""

from __future__ import annotations

import argparse
import re
from pathlib import Path


def main() -> int:
    parser = argparse.ArgumentParser(description="Pack a .ch8 ROM into a C byte array for 02-chip8-emulator.")
    parser.add_argument("rom", type=Path, help="Path to .ch8 binary file")
    parser.add_argument("--name", type=str, default="", help="C identifier prefix (defaults to filename stem)")
    parser.add_argument("--out", type=Path, default=None, help="Optional output header path (stdout if omitted)")
    args = parser.parse_args()

    data = args.rom.read_bytes()
    if len(data) == 0:
        raise SystemExit("ERROR: ROM file is empty.")
    if len(data) > 3584:
        raise SystemExit(f"ERROR: ROM too large ({len(data)} bytes > 3584 byte CHIP-8 limit).")

    ident = args.name or args.rom.stem
    ident = re.sub(r"[^A-Za-z0-9_]", "_", ident).lower()
    if ident[0].isdigit():
        ident = "rom_" + ident

    lines = [f"static const uint8_t rom_{ident}[{len(data)}] = {{"]
    for i in range(0, len(data), 12):
        chunk = ", ".join(f"0x{b:02X}" for b in data[i : i + 12])
        comma = "," if i + 12 < len(data) else ""
        lines.append(f"    {chunk}{comma}")
    lines.append("};")
    lines.append(f'/* Add entry to chip8_rom_list[]: {{ "{args.rom.stem.upper()[:10]}", rom_{ident}, sizeof(rom_{ident}) }}, */')
    output = "\n".join(lines) + "\n"

    if args.out:
        args.out.write_text(output, encoding="utf-8")
        print(f"Wrote {len(data)} bytes -> {args.out}")
    else:
        print(output, end="")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
