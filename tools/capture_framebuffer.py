#!/usr/bin/env python3
"""Capture the live 31x15 text framebuffer directly from Olimex RVPC SRAM.

Reads `rvpc_vga_fb` (16x32 bytes) via wlink, parses the 8x8 bitmap glyphs from
`hal/rvpc_hal/include/rvpc_font.h`, resets the MCU cleanly, and saves a crisp
authentic monochrome PNG matching the 640x480@60Hz TV aspect ratio.
"""

from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

from PIL import Image

COLS = 31
ROWS = 15
STRIDE = 32
FB_SIZE = (ROWS + 1) * STRIDE  # 512 bytes


def find_tool(name: str, extra_paths: list[Path]) -> str:
    found = shutil.which(name)
    if found:
        return found
    for p in extra_paths:
        if p.is_file():
            return str(p)
    raise FileNotFoundError(f"Could not find {name}. Checked PATH and {extra_paths}")


def parse_font_header(font_header: Path) -> dict[int, list[int]]:
    text = font_header.read_text(encoding="utf-8")
    pattern = re.compile(r"#define\s+RVPC_G_([0-9A-Fa-f]{2})_([0-7])\s+0b([01]{8})")
    glyphs: dict[int, list[int]] = {i: [0] * 8 for i in range(128)}
    matched = 0
    for code_hex, row_str, bits_str in pattern.findall(text):
        code = int(code_hex, 16)
        row = int(row_str)
        glyphs[code][row] = int(bits_str, 2)
        matched += 1
    if matched < 128 * 8:
        raise RuntimeError(f"Expected 1024 glyph rows in {font_header}, parsed {matched}")
    return glyphs


def find_symbol_addr(nm_exe: str, elf_path: Path, symbol: str) -> int:
    out = subprocess.check_output([nm_exe, str(elf_path)], text=True)
    for line in out.splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[2] == symbol:
            return int(parts[0], 16)
    raise RuntimeError(f"Symbol '{symbol}' not found in {elf_path}")


def dump_memory(wlink_exe: str, addr: int, length: int) -> bytes:
    proc = subprocess.run(
        [wlink_exe, "dump", f"0x{addr:08x}", f"0x{length:x}"],
        capture_output=True,
        text=True,
        check=True,
    )
    ansi_re = re.compile(r"\x1b\[[0-9;]*m")
    data = bytearray()
    for raw_line in proc.stdout.splitlines():
        line = ansi_re.sub("", raw_line)
        m = re.match(r"^[0-9a-fA-F]{8}:\s+((?:[0-9a-fA-F]{2}\s+)+)", line)
        if m:
            for tok in m.group(1).split():
                data.append(int(tok, 16))
    if len(data) < length:
        raise RuntimeError(f"Expected {length} bytes from wlink dump, got {len(data)}\n{proc.stdout}")
    return bytes(data[:length])


def render_framebuffer(
    fb: bytes,
    glyphs: dict[int, list[int]],
    out_path: Path,
    scale_x: int = 3,
    scale_y: int = 4,
    fg: tuple[int, int, int] = (232, 238, 245),
    bg: tuple[int, int, int] = (10, 14, 22),
) -> None:
    """Render 31x15 cells with TV-like pixel proportions plus slim bezel margin."""
    active_w = COLS * 8 * scale_x      # 31 * 8 * 3 = 744
    active_h = ROWS * 8 * scale_y      # 15 * 8 * 4 = 480
    pad_x = 28
    pad_y = 20
    img = Image.new("RGB", (active_w + pad_x * 2, active_h + pad_y * 2), bg)
    px = img.load()

    for r in range(ROWS):
        for c in range(COLS):
            cell = fb[r * STRIDE + c]
            inv = (cell & 0x80) != 0
            code = cell & 0x7F
            rows_bits = glyphs.get(code, glyphs[0])
            base_x = pad_x + c * 8 * scale_x
            base_y = pad_y + r * 8 * scale_y
            for gy in range(8):
                bits = rows_bits[gy]
                for gx in range(8):
                    lit = ((bits >> (7 - gx)) & 1) != 0
                    if inv:
                        lit = not lit
                    color = fg if lit else bg
                    x0 = base_x + gx * scale_x
                    y0 = base_y + gy * scale_y
                    for dy in range(scale_y):
                        for dx in range(scale_x):
                            px[x0 + dx, y0 + dy] = color

    out_path.parent.mkdir(parents=True, exist_ok=True)
    img.save(out_path, optimize=True)


def main() -> int:
    repo_root = Path(__file__).resolve().parent.parent
    parser = argparse.ArgumentParser(description="Capture live RVPC VGA framebuffer via wlink.")
    parser.add_argument(
        "--project",
        type=Path,
        default=repo_root / "projects" / "01-hardware-test",
        help="Path to PlatformIO project directory",
    )
    parser.add_argument(
        "--font",
        type=Path,
        default=repo_root / "hal" / "rvpc_hal" / "include" / "rvpc_font.h",
        help="Path to rvpc_font.h",
    )
    parser.add_argument(
        "--out",
        type=Path,
        default=repo_root / "docs" / "images" / "screen-hardware-test.png",
        help="Output PNG path",
    )
    args = parser.parse_args()

    home = Path.home()
    ext = ".exe" if os.name == "nt" else ""
    wlink = find_tool("wlink", [home / ".platformio" / "packages" / "tool-wlink" / f"wlink{ext}"])
    nm = find_tool(
        "riscv-wch-elf-nm",
        [home / ".platformio" / "packages" / "toolchain-riscv" / "bin" / f"riscv-wch-elf-nm{ext}"],
    )

    elf = args.project / ".pio" / "build" / "RVPC" / "firmware.elf"
    if not elf.is_file():
        print(f"ERROR: ELF not found: {elf}", file=sys.stderr)
        return 1

    glyphs = parse_font_header(args.font)
    fb_addr = find_symbol_addr(nm, elf, "rvpc_vga_fb")
    print(f"rvpc_vga_fb @ 0x{fb_addr:08x} ({FB_SIZE} bytes)")

    try:
        fb = dump_memory(wlink, fb_addr, FB_SIZE)
    finally:
        # Always reset MCU cleanly after wlink dump (CH32V003 register-clobber safeguard)
        subprocess.run([wlink, "reset"], check=False)

    render_framebuffer(fb, glyphs, args.out)
    print(f"Saved live VGA framebuffer screenshot -> {args.out}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
