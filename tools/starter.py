#!/usr/bin/env python3
"""
starter.py - One-click build, flash, and launch orchestrator for RVPC-Projects.

Discovers all PlatformIO projects under projects/, ensures PlatformIO + CH32V
platform + per-project PC packages are installed, builds & flashes the selected
firmware via wlink (with clean reset), and starts the project's companion workflow.

Usage:
  python tools/starter.py
  python tools/starter.py --list
  python tools/starter.py 04-media-player [--no-launch] [--no-pause]
  python tools/starter.py 1 [--no-launch] [--no-pause]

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
        "VGA 31x15 kalibrasyon, PS/2 tus testi ve 48-nota buzzer",
        "Klavyeden herhangi bir tusa basin (ilgili karakter yanip soner ve notasi calar).",
    ),
    "02-chip8-emulator": (
        "Monokrom CHIP-8 emulator (5 dahili oyun)",
        "Yon tuslari / WASD / Space / Hex pad  |  ESC: Oyun secici menu",
    ),
    "01-3d-turbo-racer": (
        "Pseudo-3D OutRun tarzi otoban yarisi",
        "A/D veya Sol/Sag: Yon  |  W/Yukari/Space: Turbo  |  S/Asagi: Fren  |  Enter: Tekrar",
    ),
    "02-3d-tunnel-racer": (
        "Pseudo-3D birinci sahis tel-kafes tunel yarisi",
        "WASD / Yon tuslari: Yon  |  Space: Hyper-boost  |  Enter: Tekrar",
    ),
    "03-tetris": (
        "Klasik 10x20 Tetris (wall-kick, hard drop)",
        "A/D: Tasi  |  W/Yukari: Dondur  |  S/Asagi: Yavas in  |  Space: Hard drop",
    ),
    "04-snake": (
        "Klasik Yilan (30x13 izgarada hizlanan)",
        "WASD / Yon tuslari: Yon  |  Enter/Space: Basla/Tekrar",
    ),
    "05-breakout": (
        "Tugla kirici (5x10 tugla, fixed-point fizik)",
        "A/D veya Sol/Sag: Raket  |  Space: Topu firlat",
    ),
    "06-space-invaders": (
        "4x8 uzayli istilasi ve yikilabilir siperler",
        "A/D veya Sol/Sag: Hareket  |  Space: Ates",
    ),
    "07-pong": (
        "Klasik Pong (1P AI veya 2P ayni klavye)",
        "1: AI'a karsi  |  2: 2 Kisilik (W/S vs Yukari/Asagi)",
    ),
    "08-flappy-rvpc": (
        "Flappy RVPC (yercekimi ve borular)",
        "Space / W / Yukari: Kanat cirp",
    ),
    "09-dino-runner": (
        "Col kosucusu (zipla / egil, kaktus ve kuslar)",
        "Space / W / Yukari: Zipla  |  S / Asagi: Egil",
    ),
    "10-asteroids": (
        "Vektor Asteroids (16-aci LUT, parcalanan taslar)",
        "A/D: Don  |  W: Itki  |  Space: Ates",
    ),
    "11-meteor-dodge": (
        "4 yonlu uzay savascisi, meteorlar ve kristaller",
        "WASD / Yon tuslari: Hareket",
    ),
    "12-minesweeper": (
        "Mayin Tarlasi (12x8, iterative BFS)",
        "WASD/Yon: Imlec  |  Space/Enter: Ac  |  F: Bayrak  |  R: Yeni oyun",
    ),
    "04-media-player": (
        "Gercek zamanli Ses + Video oynatici (PC GUI + WCH-LinkE)",
        "PC tarafinda RVPC Media Player GUI otomatik acilir ve karta baglanir.",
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
        group = rel.parts[0] if len(rel.parts) > 1 else "Projeler"
        desc, ctrl = PROJECT_INFO.get(name, ("Ozel RVPC PlatformIO projesi", "Karta yuklendi."))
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
        print("[SETUP] PlatformIO bulunamadi, kuruluyor...")
        rc = subprocess.call([sys.executable, "-m", "pip", "install", "platformio"])
        if rc != 0:
            raise RuntimeError("PlatformIO kurulumu basarisiz oldu.")
        pio = _find_pio()
        if not pio:
            raise RuntimeError("PlatformIO kuruldu ancak pio.exe bulunamadi.")

    if not CH32V_PLATFORM_DIR.is_dir():
        print("[SETUP] CH32V003 PlatformIO platformu kuruluyor (ilk seferde 1-2 dk surebilir)...")
        url = CH32V_GIT_URL if shutil.which("git") else CH32V_ZIP_URL
        rc = subprocess.call([pio, "pkg", "install", "-g", "-p", url])
        if rc != 0:
            print("[WARN] CH32V on-kurulumu tamamlanamadi, derleme sirasinda tekrar denenecek.")
    return pio


def _ensure_media_deps() -> bool:
    check = "import PySide6, numpy, PIL, av, cv2"
    if subprocess.call([sys.executable, "-c", check], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) == 0:
        return True
    req = PROJECTS_DIR / "04-media-player" / "pc_player" / "requirements.txt"
    print("[SETUP] Medya oynatici PC paketleri kuruluyor (PySide6, numpy, Pillow, PyAV, opencv)...")
    rc = subprocess.call([sys.executable, "-m", "pip", "install", "-r", str(req)])
    return rc == 0


def _build_project(pio: str, proj: RvProject) -> Path:
    print()
    print(f"[1/3] Derleniyor: {proj.rel_path}")
    print("-" * 72)
    rc = subprocess.call([pio, "run", "-d", str(proj.path)])
    if rc != 0:
        raise RuntimeError(f"Derleme basarisiz oldu: {proj.rel_path}")
    fw = proj.path / ".pio" / "build" / "RVPC" / "firmware.bin"
    if not fw.is_file():
        # Fall back to searching any firmware.bin under .pio/build
        matches = list((proj.path / ".pio" / "build").rglob("firmware.bin"))
        if not matches:
            raise RuntimeError(f"firmware.bin bulunamadi: {proj.path}")
        fw = matches[0]
    return fw


def _flash_project(pio: str, proj: RvProject, fw: Path) -> None:
    print()
    print(f"[2/3] Karta yukleniyor (WCH-LinkE): {fw.name} ({fw.stat().st_size} B)")
    print("-" * 72)
    wlink = _find_wlink()
    if wlink:
        rc = subprocess.call([wlink, "flash", "--erase", str(fw)])
        if rc != 0:
            raise RuntimeError(
                "Karta yukleme basarisiz! WCH-LinkE bagli mi, RISC-V modunda mi ve "
                "RVPC'ye 5V guc veriliyor mu kontrol edin."
            )
        subprocess.call([wlink, "reset"])
    else:
        print("[INFO] wlink.exe bulunamadi, 'pio run -t upload' deneniyor...")
        rc = subprocess.call([pio, "run", "-d", str(proj.path), "-t", "upload"])
        if rc != 0:
            raise RuntimeError("Karta yukleme basarisiz!")


def _launch_post_workflow(proj: RvProject, no_launch: bool) -> None:
    print()
    print(f"[3/3] Hazir! '{proj.name}' RVPC kartinda calisiyor.")
    print("-" * 72)
    print(f"  Kontroller: {proj.controls}")

    if no_launch:
        print("  (--no-launch secili, PC eslikci uygulamasi baslatilmadi.)")
        return

    # Special companion workflows
    if proj.name == "04-media-player":
        if not _ensure_media_deps():
            print("[ERROR] Medya oynatici paketleri kurulamadi.")
            return
        player_py = proj.path / "pc_player" / "rvpc_player.py"
        print("  RVPC'nin acilmasi bekleniyor...")
        time.sleep(0.6)
        print("  RVPC Media Player GUI baslatiliyor (otomatik WCH-LinkE baglantisi)...")
        # Run interactively so user sees any diagnostics; returns to menu when closed
        subprocess.call([sys.executable, str(player_py), "--auto-connect"], cwd=str(player_py.parent))
        return

    if proj.name == "01-hardware-test":
        cap_py = REPO_ROOT / "tools" / "capture_framebuffer.py"
        if cap_py.is_file():
            ans = input("\n  Canli SRAM ekran goruntusu almak ister misiniz? [s = al / Enter = menuye don]: ").strip().lower()
            if ans == "s":
                out_png = REPO_ROOT / "docs" / "images" / "screen-hardware-test.png"
                subprocess.call([sys.executable, str(cap_py), "--project", str(proj.path), "--out", str(out_png)])
        return

    if proj.name == "02-chip8-emulator":
        print("  Ozel .ch8 ROM eklemek icin: python tools/pack_ch8_rom.py <oyun.ch8> --name AD")
        return

    # Generic companion script support for future projects
    for rel in ("pc_player/main.py", "run_pc.py"):
        cand = proj.path / rel
        if cand.is_file():
            print(f"  PC uygulamasi baslatiliyor: {cand}")
            subprocess.call([sys.executable, str(cand)], cwd=str(cand.parent))
            return


def _print_menu(projects: List[RvProject]) -> None:
    print()
    print("=" * 74)
    print("   RVPC-Projects Starter  |  Derle -> Karta Yukle -> Baslat")
    print("=" * 74)
    last_group = None
    for idx, p in enumerate(projects, 1):
        if p.group != last_group:
            last_group = p.group
            if p.group == "03-native-games":
                print("\n  -- 03-native-games (12 Native Oyun) --")
            elif p.group != p.name:
                print(f"\n  -- {p.group} --")
            else:
                print()
        print(f"  [{idx:2d}] {p.name:<22s}  {p.description}")
    print("\n  [ 0] Cikis")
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
        print(f"[ERROR] '{PROJECTS_DIR}' altinda PlatformIO projesi bulunamadi.")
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
            print(f"[ERROR] Proje bulunamadi: {positional[0]}")
            print("Listeyi gormek icin: starter.bat --list")
            return 1
        try:
            fw = _build_project(pio, proj)
            _flash_project(pio, proj, fw)
            _launch_post_workflow(proj, no_launch=no_launch)
        except Exception as exc:
            print(f"\n[ERROR] {exc}")
            if not no_pause:
                input("\nDevam etmek icin Enter'a basin...")
            return 1
        return 0

    # Interactive menu loop
    while True:
        _print_menu(projects)
        try:
            choice = input("  Baslatmak istediginiz proje no veya adi: ").strip()
        except (EOFError, KeyboardInterrupt):
            print()
            return 0
        if not choice or choice == "0" or choice.lower() in ("q", "quit", "exit"):
            return 0
        proj = _resolve_target(projects, choice)
        if proj is None:
            print(f"  [!] Gecersiz secim: {choice}")
            continue
        try:
            fw = _build_project(pio, proj)
            _flash_project(pio, proj, fw)
            _launch_post_workflow(proj, no_launch=no_launch)
        except Exception as exc:
            print(f"\n[ERROR] {exc}")
        if not no_pause:
            input("\n  Menuye donmek icin Enter'a basin...")


if __name__ == "__main__":
    raise SystemExit(main())
