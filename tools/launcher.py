#!/usr/bin/env python3
"""
launcher.py - One-click build, flash, and launch orchestrator for RVPC-Projects.

Discovers all PlatformIO projects under projects/, ensures PlatformIO + CH32V
platform + per-project PC packages are installed, builds & flashes the selected
firmware via wlink (with clean reset), and starts the project's companion workflow.

Usage:
  python tools/launcher.py
  python tools/launcher.py --list
  python tools/launcher.py 04-media-player [--no-launch] [--no-pause]
  python tools/launcher.py 1 [--no-launch] [--no-pause]

License: MIT
"""

from __future__ import annotations

import os
import shutil
import subprocess
import sys
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Dict, List, Optional, Tuple

REPO_ROOT = Path(__file__).resolve().parent.parent
PROJECTS_DIR = REPO_ROOT / "projects"
CH32V_PLATFORM_DIR = Path.home() / ".platformio" / "platforms" / "ch32v"
CH32V_GIT_URL = "https://github.com/Community-PIO-CH32V/platform-ch32v.git"
CH32V_ZIP_URL = "https://github.com/Community-PIO-CH32V/platform-ch32v/archive/refs/heads/main.zip"

PROJECT_INFO: Dict[str, Tuple[str, str]] = {
    "01-hardware-test": (
        "VGA 31x15 calibration, PS/2 key test, and 48-note buzzer",
        "Press any key on the keyboard (matching character blinks and plays its note).",
    ),
    "02-chip8-emulator": (
        "Monochrome CHIP-8 emulator (5 built-in games)",
        "Arrows / WASD / Space / Hex pad  |  ESC: Game selector menu",
    ),
    "01-3d-turbo-racer": (
        "Pseudo-3D OutRun-style curving highway racer",
        "A/D or Left/Right: Steer  |  W/Up/Space: Turbo  |  S/Down: Brake  |  Enter: Retry",
    ),
    "02-3d-tunnel-racer": (
        "Pseudo-3D first-person wireframe tunnel racer",
        "WASD / Arrows: Steer  |  Space: Hyper-boost  |  Enter: Retry",
    ),
    "03-tetris": (
        "Classic 10x20 Tetris (wall-kick, hard drop)",
        "A/D: Move  |  W/Up: Rotate  |  S/Down: Soft drop  |  Space: Hard drop",
    ),
    "04-snake": (
        "Classic Snake (progressive speed on 30x13 grid)",
        "WASD / Arrows: Steer  |  Enter/Space: Start/Retry",
    ),
    "05-breakout": (
        "Brick breaker (5x10 bricks, fixed-point physics)",
        "A/D or Left/Right: Paddle  |  Space: Launch ball",
    ),
    "06-space-invaders": (
        "4x8 alien invasion with destructible bunkers",
        "A/D or Left/Right: Move  |  Space: Fire",
    ),
    "07-pong": (
        "Classic Pong (1P vs AI or 2P shared keyboard)",
        "1: vs AI  |  2: 2-Player (W/S vs Up/Down)",
    ),
    "08-flappy-rvpc": (
        "Flappy RVPC (gravity and scrolling pipes)",
        "Space / W / Up: Flap",
    ),
    "09-dino-runner": (
        "Desert runner (jump / duck past cacti and birds)",
        "Space / W / Up: Jump  |  S / Down: Duck",
    ),
    "10-asteroids": (
        "Vector Asteroids (16-angle LUT, splitting rocks)",
        "A/D: Rotate  |  W: Thrust  |  Space: Fire",
    ),
    "11-meteor-dodge": (
        "4-way starfighter, meteors, and bonus crystals",
        "WASD / Arrows: Move",
    ),
    "12-minesweeper": (
        "Minesweeper (12x8 grid, iterative BFS flood-fill)",
        "WASD/Arrows: Cursor  |  Space/Enter: Reveal  |  F: Flag  |  R: New game",
    ),
    "04-media-player": (
        "Real-time Audio + Video player (PC GUI + WCH-LinkE)",
        "Launches the RVPC Media Player GUI on PC and auto-connects to the board.",
    ),
}


@dataclass
class RvProject:
    rel_path: str
    name: str
    group: str
    path: Path
    description: str
    controls: str


def _discover_projects() -> List[RvProject]:
    found: List[Path] = []
    for root, dirs, files in os.walk(PROJECTS_DIR):
        rel = Path(root).relative_to(PROJECTS_DIR)
        depth = len(rel.parts)
        dirs[:] = sorted(d for d in dirs if not d.startswith(".") and d != ".pio")
        if "platformio.ini" in files:
            found.append(Path(root))
            dirs[:] = []  # don't descend inside a PlatformIO project
        elif depth >= 3:
            dirs[:] = []

    projects: List[RvProject] = []
    for p in sorted(found, key=lambda x: str(x.relative_to(PROJECTS_DIR)).lower()):
        rel = p.relative_to(PROJECTS_DIR)
        rel_str = rel.as_posix()
        name = p.name
        group = rel.parts[0] if len(rel.parts) > 1 else "Projects"
        desc, ctrl = PROJECT_INFO.get(name, ("Custom RVPC PlatformIO project", "Flashed to RVPC."))
        projects.append(RvProject(rel_str, name, group, p, desc, ctrl))
    return projects


def _find_pio() -> Optional[str]:
    candidates = [
        REPO_ROOT / ".venv" / "Scripts" / "pio.exe",
        REPO_ROOT / ".venv" / "bin" / "pio",
        Path.home() / ".platformio" / "penv" / "Scripts" / "pio.exe",
        Path.home() / ".platformio" / "penv" / "bin" / "pio",
        Path(sys.executable).parent / "pio.exe",
        Path(sys.executable).parent / "pio",
    ]
    for c in candidates:
        if c.is_file():
            return str(c)
    return shutil.which("pio")


def _find_wlink() -> Optional[str]:
    candidates = [
        Path.home() / ".platformio" / "packages" / "tool-wlink" / "wlink.exe",
        Path.home() / ".platformio" / "packages" / "tool-wlink" / "wlink",
    ]
    for c in candidates:
        if c.is_file():
            return str(c)
    return shutil.which("wlink")


def _ensure_platformio() -> str:
    pio = _find_pio()
    if not pio:
        print("[SETUP] PlatformIO not found, installing...")
        rc = subprocess.call([sys.executable, "-m", "pip", "install", "platformio"])
        if rc != 0:
            raise RuntimeError("PlatformIO installation failed.")
        pio = _find_pio()
        if not pio:
            raise RuntimeError("PlatformIO was installed, but pio.exe could not be found.")

    if not CH32V_PLATFORM_DIR.is_dir():
        print("[SETUP] Installing CH32V003 PlatformIO platform (first run may take 1-2 min)...")
        url = CH32V_GIT_URL if shutil.which("git") else CH32V_ZIP_URL
        rc = subprocess.call([pio, "pkg", "install", "-g", "-p", url])
        if rc != 0:
            print("[WARN] CH32V pre-install did not complete; it will retry during build.")
    return pio


def _ensure_media_deps() -> bool:
    check = "import PySide6, numpy, PIL, av, cv2"
    if subprocess.call([sys.executable, "-c", check], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) == 0:
        return True
    req = PROJECTS_DIR / "04-media-player" / "pc_player" / "requirements.txt"
    print("[SETUP] Installing Media Player PC packages (PySide6, numpy, Pillow, PyAV, opencv)...")
    rc = subprocess.call([sys.executable, "-m", "pip", "install", "-r", str(req)])
    return rc == 0


def _build_project(pio: str, proj: RvProject) -> Path:
    print()
    print(f"[1/3] Building: {proj.rel_path}")
    print("-" * 72)
    rc = subprocess.call([pio, "run", "-d", str(proj.path)])
    if rc != 0:
        raise RuntimeError(f"Build failed: {proj.rel_path}")
    fw = proj.path / ".pio" / "build" / "RVPC" / "firmware.bin"
    if not fw.is_file():
        # Fall back to searching any firmware.bin under .pio/build
        matches = list((proj.path / ".pio" / "build").rglob("firmware.bin"))
        if not matches:
            raise RuntimeError(f"firmware.bin not found: {proj.path}")
        fw = matches[0]
    return fw


def _flash_project(pio: str, proj: RvProject, fw: Path) -> None:
    print()
    print(f"[2/3] Flashing to RVPC (WCH-LinkE): {fw.name} ({fw.stat().st_size} B)")
    print("-" * 72)
    wlink = _find_wlink()
    if wlink:
        rc = subprocess.call([wlink, "flash", "--erase", str(fw)])
        if rc != 0:
            raise RuntimeError(
                "Flash failed! Check that WCH-LinkE is connected, in RISC-V mode, "
                "and the RVPC board has 5V power."
            )
        subprocess.call([wlink, "reset"])
    else:
        print("[INFO] wlink.exe not found, trying 'pio run -t upload'...")
        rc = subprocess.call([pio, "run", "-d", str(proj.path), "-t", "upload"])
        if rc != 0:
            raise RuntimeError("Flash failed!")


def _launch_post_workflow(proj: RvProject, no_launch: bool) -> None:
    print()
    print(f"[3/3] Ready! '{proj.name}' is running on the RVPC board.")
    print("-" * 72)
    print(f"  Controls: {proj.controls}")

    if no_launch:
        print("  (--no-launch set, skipping PC companion app.)")
        return

    # Special companion workflows
    if proj.name == "04-media-player":
        if not _ensure_media_deps():
            print("[ERROR] Failed to install Media Player packages.")
            return
        player_py = proj.path / "pc_player" / "rvpc_player.py"
        print("  Waiting for RVPC boot...")
        time.sleep(0.6)
        print("  Launching RVPC Media Player GUI (auto-connect WCH-LinkE)...")
        # Run interactively so user sees any diagnostics; returns to menu when closed
        subprocess.call([sys.executable, str(player_py), "--auto-connect"], cwd=str(player_py.parent))
        return

    if proj.name == "01-hardware-test":
        cap_py = REPO_ROOT / "tools" / "capture_framebuffer.py"
        if cap_py.is_file():
            ans = input("\n  Capture a live SRAM screenshot? [y = capture / Enter = return to menu]: ").strip().lower()
            if ans in ("y", "yes", "s"):
                out_png = REPO_ROOT / "docs" / "images" / "screen-hardware-test.png"
                subprocess.call([sys.executable, str(cap_py), "--project", str(proj.path), "--out", str(out_png)])
        return

    if proj.name == "02-chip8-emulator":
        print("  To pack a custom .ch8 ROM: python tools/pack_ch8_rom.py <game.ch8> --name NAME")
        return

    # Generic companion script support for future projects
    for rel in ("pc_player/main.py", "run_pc.py"):
        cand = proj.path / rel
        if cand.is_file():
            print(f"  Launching PC app: {cand}")
            subprocess.call([sys.executable, str(cand)], cwd=str(cand.parent))
            return


def _print_menu(projects: List[RvProject]) -> None:
    print()
    print("=" * 74)
    print("   RVPC-Projects Launcher  |  Build -> Flash -> Start")
    print("=" * 74)
    last_group = None
    for idx, p in enumerate(projects, 1):
        if p.group != last_group:
            last_group = p.group
            if p.group == "03-native-games":
                print("\n  -- 03-native-games (12 Native Games) --")
            elif p.group != p.name:
                print(f"\n  -- {p.group} --")
            else:
                print()
        print(f"  [{idx:2d}] {p.name:<22s}  {p.description}")
    print("\n  [ 0] Exit")
    print("-" * 74)


def _resolve_target(projects: List[RvProject], token: str) -> Optional[RvProject]:
    tok = token.strip()
    if tok.isdigit():
        i = int(tok)
        if 1 <= i <= len(projects):
            return projects[i - 1]
        return None
    low = tok.lower().replace("\\", "/")
    for p in projects:
        if p.name.lower() == low or p.rel_path.lower() == low:
            return p
    for p in projects:
        if low in p.rel_path.lower():
            return p
    return None


def main() -> int:
    args = sys.argv[1:]
    no_pause = "--no-pause" in args
    no_launch = "--no-launch" in args
    list_only = "--list" in args
    positional = [a for a in args if not a.startswith("--")]

    projects = _discover_projects()
    if not projects:
        print(f"[ERROR] No PlatformIO projects found under '{PROJECTS_DIR}'.")
        return 1

    if list_only:
        print(f"DISCOVERED {len(projects)} PROJECTS:")
        for idx, p in enumerate(projects, 1):
            print(f"  {idx:2d}. {p.rel_path:<36s} {p.description}")
        return 0

    try:
        pio = _ensure_platformio()
    except Exception as exc:
        print(f"[ERROR] {exc}")
        return 1

    # Direct CLI mode
    if positional:
        proj = _resolve_target(projects, positional[0])
        if proj is None:
            print(f"[ERROR] Project not found: {positional[0]}")
            print("To view available projects: launcher.bat --list")
            return 1
        try:
            fw = _build_project(pio, proj)
            _flash_project(pio, proj, fw)
            _launch_post_workflow(proj, no_launch=no_launch)
        except Exception as exc:
            print(f"\n[ERROR] {exc}")
            if not no_pause:
                input("\nPress Enter to continue...")
            return 1
        return 0

    # Interactive menu loop
    while True:
        _print_menu(projects)
        try:
            choice = input("  Enter project number or name to start: ").strip()
        except (EOFError, KeyboardInterrupt):
            print()
            return 0
        if not choice or choice == "0" or choice.lower() in ("q", "quit", "exit"):
            return 0
        proj = _resolve_target(projects, choice)
        if proj is None:
            print(f"  [!] Invalid selection: {choice}")
            continue
        try:
            fw = _build_project(pio, proj)
            _flash_project(pio, proj, fw)
            _launch_post_workflow(proj, no_launch=no_launch)
        except Exception as exc:
            print(f"\n[ERROR] {exc}")
        if not no_pause:
            input("\n  Press Enter to return to menu...")


if __name__ == "__main__":
    raise SystemExit(main())
