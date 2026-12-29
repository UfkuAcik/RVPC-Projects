#!/usr/bin/env python3
"""
starter_gui.py - Modern PySide6 desktop launcher for RVPC-Projects.

Launched silently via pythonw.exe from starter.bat so no terminal window remains open.
Features:
  - Auto-discovers all PlatformIO projects under projects/ (incl. custom user apps)
  - Searchable categorized project tree (double-click to build, flash & start)
  - One-click Build / Quick Flash / Build, Flash & Start with live console output
  - All subprocesses run with CREATE_NO_WINDOW on Windows (zero popup terminals)
  - Contextual actions: Open Media Player GUI, Capture Live SRAM Screenshot, Pack .ch8 ROM

License: MIT
"""

from __future__ import annotations

import os
import shutil
import subprocess
import sys
import time
from pathlib import Path
from typing import Optional

from PySide6.QtCore import Qt, QThread, Signal, QTimer
from PySide6.QtGui import QFont
from PySide6.QtWidgets import (
    QApplication,
    QFileDialog,
    QFrame,
    QHBoxLayout,
    QLabel,
    QLineEdit,
    QMainWindow,
    QMessageBox,
    QPlainTextEdit,
    QProgressBar,
    QPushButton,
    QSplitter,
    QTreeWidget,
    QTreeWidgetItem,
    QVBoxLayout,
    QWidget,
)

# Reuse discovery & tool helpers from starter.py
_TOOLS_DIR = Path(__file__).resolve().parent
if str(_TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(_TOOLS_DIR))

from starter import (
    CH32V_GIT_URL,
    CH32V_PLATFORM_DIR,
    CH32V_ZIP_URL,
    PROJECTS_DIR,
    REPO_ROOT,
    RvProject,
    _discover_projects,
    _find_pio,
    _find_wlink,
)

CREATE_NO_WINDOW = 0x08000000 if os.name == "nt" else 0

DARK_QSS = """
QMainWindow, QWidget {
    background-color: #0d1217;
    color: #e6edf3;
    font-family: 'Segoe UI', 'Inter', sans-serif;
    font-size: 13px;
}
QLabel {
    background-color: transparent;
    border: none;
}
QFrame#card {
    background-color: #141b22;
    border: 1px solid #24303c;
    border-radius: 10px;
}
QFrame#headerBar {
    background-color: #121820;
    border: 1px solid #222e3a;
    border-radius: 10px;
}
QLabel#appTitle {
    font-size: 19px;
    font-weight: 700;
    color: #52e5a7;
}
QLabel#appSub {
    font-size: 12px;
    color: #8898ab;
}
QLabel#projTitle {
    font-size: 20px;
    font-weight: 700;
    color: #f0f6fc;
}
QLabel#projPath {
    font-family: 'Consolas', monospace;
    font-size: 12px;
    color: #7d8fa3;
}
QLabel#pillOk {
    background-color: #123328;
    border: 1px solid #268c67;
    border-radius: 11px;
    padding: 3px 11px;
    color: #7cf0c2;
    font-size: 11px;
    font-weight: 600;
}
QLabel#pillWarn {
    background-color: #362914;
    border: 1px solid #a16f22;
    border-radius: 11px;
    padding: 3px 11px;
    color: #f7c979;
    font-size: 11px;
    font-weight: 600;
}
QLabel#modeBadge {
    background-color: #17273b;
    border: 1px solid #2e5685;
    border-radius: 6px;
    padding: 3px 9px;
    color: #8ec5ff;
    font-family: 'Consolas', monospace;
    font-size: 11px;
    font-weight: 600;
}
QLabel#sectionLabel {
    color: #7f91a6;
    font-size: 11px;
    font-weight: 700;
    letter-spacing: 0.6px;
}
QLineEdit {
    background-color: #0e141a;
    border: 1px solid #283645;
    border-radius: 7px;
    padding: 6px 10px;
    color: #e6edf3;
}
QLineEdit:focus {
    border-color: #39d094;
}
QTreeWidget {
    background-color: #0f151b;
    border: 1px solid #222e3a;
    border-radius: 8px;
    padding: 4px;
    outline: none;
}
QTreeWidget::item {
    padding: 5px 6px;
    border-radius: 5px;
}
QTreeWidget::item:hover {
    background-color: #1c2733;
}
QTreeWidget::item:selected {
    background-color: #174636;
    color: #d8ffef;
}
QPlainTextEdit#console {
    background-color: #0a0f14;
    border: 1px solid #202c38;
    border-radius: 8px;
    color: #c8d6e5;
    font-family: 'Consolas', 'Cascadia Mono', monospace;
    font-size: 11.5px;
    padding: 8px;
}
QPushButton {
    background-color: #1d2833;
    border: 1px solid #304152;
    border-radius: 7px;
    padding: 8px 14px;
    color: #e6edf3;
    font-weight: 600;
}
QPushButton:hover {
    background-color: #273645;
    border-color: #46607a;
}
QPushButton:pressed {
    background-color: #18212b;
}
QPushButton:disabled {
    background-color: #131920;
    border-color: #1f2832;
    color: #536475;
}
QPushButton#btnPrimary {
    background-color: #17825b;
    border: 1px solid #2ac28a;
    color: #ffffff;
    padding: 8px 18px;
}
QPushButton#btnPrimary:hover {
    background-color: #1ea171;
}
QPushButton#btnAccent {
    background-color: #1d3554;
    border: 1px solid #386ca8;
    color: #cce5ff;
}
QPushButton#btnAccent:hover {
    background-color: #25456d;
}
QProgressBar {
    background-color: #111820;
    border: 1px solid #24303c;
    border-radius: 4px;
    height: 7px;
    text-align: center;
}
QProgressBar::chunk {
    background-color: #32d296;
    border-radius: 3px;
}
QSplitter::handle {
    background-color: #1a242e;
    width: 3px;
    margin: 6px 2px;
    border-radius: 1px;
}
"""


def _find_pythonw() -> str:
    """Return pythonw.exe next to sys.executable on Windows for console-free child GUIs."""
    exe = Path(sys.executable)
    if os.name == "nt":
        pw = exe.with_name("pythonw.exe")
        if pw.is_file():
            return str(pw)
        found = shutil.which("pythonw")
        if found:
            return found
    return str(exe)


def _detect_vga_mode(proj: RvProject) -> str:
    ini = proj.path / "platformio.ini"
    try:
        txt = ini.read_text(encoding="utf-8", errors="ignore")
        if "RVPC_VGA_MODE_GFX" in txt:
            return "128×64 1-BIT GFX  @  60 Hz"
    except Exception:
        pass
    return "31×15 TEXT MODE  @  60 Hz"


def _find_firmware_bin(proj: RvProject) -> Optional[Path]:
    direct = proj.path / ".pio" / "build" / "RVPC" / "firmware.bin"
    if direct.is_file():
        return direct
    build_dir = proj.path / ".pio" / "build"
    if build_dir.is_dir():
        matches = list(build_dir.rglob("firmware.bin"))
        if matches:
            return matches[0]
    return None


def _launch_companion_detached(proj: RvProject) -> Optional[str]:
    """Launch project's PC companion GUI without a terminal window."""
    if proj.name == "04-media-player":
        script = proj.path / "pc_player" / "rvpc_player.py"
        if script.is_file():
            pyw = _find_pythonw()
            subprocess.Popen(
                [pyw, str(script), "--auto-connect"],
                cwd=str(script.parent),
                creationflags=CREATE_NO_WINDOW,
                close_fds=True,
            )
            return "RVPC Media Player GUI başlatıldı (otomatik WCH-LinkE bağlantısı)."
    for rel in ("pc_player/main.py", "run_pc.py"):
        cand = proj.path / rel
        if cand.is_file():
            pyw = _find_pythonw()
            subprocess.Popen(
                [pyw, str(cand)],
                cwd=str(cand.parent),
                creationflags=CREATE_NO_WINDOW,
                close_fds=True,
            )
            return f"PC uygulaması başlatıldı: {cand.name}"
    return None


class TaskWorker(QThread):
    """Runs build / flash / helper commands off the UI thread with live log streaming."""

    log_line = Signal(str)
    status = Signal(str)
    done = Signal(bool, str)

    def __init__(self, action: str, proj: RvProject, extra_arg: str = "", parent=None) -> None:
        super().__init__(parent)
        self.action = action  # "start", "quick_flash", "build", "capture", "pack_rom"
        self.proj = proj
        self.extra_arg = extra_arg

    def _run_cmd(self, cmd: list[str], cwd: Optional[Path] = None) -> int:
        self.log_line.emit(f"$ {' '.join(cmd)}")
        proc = subprocess.Popen(
            cmd,
            cwd=str(cwd) if cwd else None,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            encoding="utf-8",
            errors="replace",
            creationflags=CREATE_NO_WINDOW,
        )
        assert proc.stdout is not None
        for line in proc.stdout:
            self.log_line.emit(line.rstrip("\r\n"))
        return proc.wait()

    def _ensure_pio(self) -> str:
        pio = _find_pio()
        if not pio:
            self.status.emit("PlatformIO kuruluyor...")
            self.log_line.emit("[SETUP] PlatformIO bulunamadı, kuruluyor...")
            if self._run_cmd([sys.executable, "-m", "pip", "install", "platformio"]) != 0:
                raise RuntimeError("PlatformIO kurulumu başarısız oldu.")
            pio = _find_pio()
            if not pio:
                raise RuntimeError("PlatformIO kuruldu ancak pio.exe bulunamadı.")

        if not CH32V_PLATFORM_DIR.is_dir():
            self.status.emit("CH32V003 platformu kuruluyor...")
            self.log_line.emit("[SETUP] CH32V003 platformu kuruluyor (ilk seferde 1-2 dk sürebilir)...")
            url = CH32V_GIT_URL if shutil.which("git") else CH32V_ZIP_URL
            self._run_cmd([pio, "pkg", "install", "-g", "-p", url])
        return pio

    def _build(self, pio: str) -> Path:
        self.status.emit(f"Derleniyor: {self.proj.name}...")
        self.log_line.emit(f"\n=== [1/2] Derleme: {self.proj.rel_path} ===")
        if self._run_cmd([pio, "run", "-d", str(self.proj.path)]) != 0:
            raise RuntimeError(f"Derleme başarısız: {self.proj.rel_path}")
        fw = _find_firmware_bin(self.proj)
        if not fw:
            raise RuntimeError("Derleme bitti ancak firmware.bin bulunamadı.")
        return fw

    def _flash(self, pio: str, fw: Path) -> None:
        self.status.emit(f"Karta yükleniyor: {self.proj.name}...")
        self.log_line.emit(f"\n=== [2/2] Karta Yükleme (WCH-LinkE): {fw.stat().st_size} B ===")
        wlink = _find_wlink()
        if wlink:
            if self._run_cmd([wlink, "flash", "--erase", str(fw)]) != 0:
                raise RuntimeError(
                    "Karta yükleme başarısız! WCH-LinkE bağlı mı, RISC-V modunda mı "
                    "ve RVPC kartına 5V güç veriliyor mu kontrol edin."
                )
            self._run_cmd([wlink, "reset"])
        else:
            if self._run_cmd([pio, "run", "-d", str(self.proj.path), "-t", "upload"]) != 0:
                raise RuntimeError("Karta yükleme başarısız!")

    def run(self) -> None:
        try:
            if self.action == "capture":
                cap = REPO_ROOT / "tools" / "capture_framebuffer.py"
                out_png = REPO_ROOT / "docs" / "images" / "screen-hardware-test.png"
                self.status.emit("Canlı SRAM ekran görüntüsü alınıyor...")
                self.log_line.emit("\n=== Canlı SRAM Ekran Görüntüsü ===")
                rc = self._run_cmd([sys.executable, str(cap), "--project", str(self.proj.path), "--out", str(out_png)])
                if rc != 0:
                    raise RuntimeError("Ekran görüntüsü alınamadı.")
                self.done.emit(True, f"Kaydedildi: {out_png}")
                return

            if self.action == "pack_rom":
                packer = REPO_ROOT / "tools" / "pack_ch8_rom.py"
                rom_name = Path(self.extra_arg).stem.upper()[:12]
                self.status.emit(f"CHIP-8 ROM dönüştürülüyor: {rom_name}...")
                self.log_line.emit(f"\n=== CHIP-8 ROM Paketleyici: {self.extra_arg} ===")
                rc = self._run_cmd([sys.executable, str(packer), self.extra_arg, "--name", rom_name])
                if rc != 0:
                    raise RuntimeError("ROM dönüştürme başarısız.")
                self.done.emit(True, f"ROM C dizisi oluşturuldu ({rom_name}) — konsol çıktısını kopyalayabilirsiniz.")
                return

            pio = self._ensure_pio()
            if self.action == "build":
                fw = self._build(pio)
                self.done.emit(True, f"Derleme başarılı ({fw.stat().st_size} B).")
                return

            if self.action == "quick_flash":
                fw = _find_firmware_bin(self.proj)
                if fw is None:
                    self.log_line.emit("[INFO] Önceden derlenmiş firmware.bin yok, önce derleniyor...")
                    fw = self._build(pio)
                self._flash(pio, fw)
                self.done.emit(True, f"'{self.proj.name}' hızlı yüklendi ve başlatıldı.")
                return

            # Full "start": build -> flash -> launch companion flow
            fw = self._build(pio)
            self._flash(pio, fw)
            if self.proj.name == "04-media-player":
                time.sleep(0.6)
            msg = _launch_companion_detached(self.proj)
            if msg:
                self.log_line.emit(f"\n[OK] {msg}")
                self.done.emit(True, msg)
            else:
                self.done.emit(True, f"'{self.proj.name}' karta yüklendi ve TV üzerinde çalışıyor!")
        except Exception as exc:
            self.log_line.emit(f"\n[ERROR] {exc}")
            self.done.emit(False, str(exc))


class StarterWindow(QMainWindow):
    """Main desktop GUI window for RVPC-Projects."""

    def __init__(self, initial_target: str = "") -> None:
        super().__init__()
        self.setWindowTitle("RVPC-Projects Launcher — Derle, Yükle & Başlat")
        self.resize(980, 650)
        self.setMinimumSize(820, 540)
        self.setStyleSheet(DARK_QSS)

        self.projects = _discover_projects()
        self.selected_proj: Optional[RvProject] = None
        self.worker: Optional[TaskWorker] = None

        self._build_ui()
        self._populate_tree()
        self._update_tool_badge()

        # Select initial target (or first project)
        if initial_target:
            low = initial_target.lower()
            for p in self.projects:
                if p.name.lower() == low or p.rel_path.lower() == low or low in p.rel_path.lower():
                    self._select_project_in_tree(p)
                    break
        if self.selected_proj is None and self.projects:
            self._select_project_in_tree(self.projects[0])

    def _build_ui(self) -> None:
        root = QWidget()
        self.setCentralWidget(root)
        outer = QVBoxLayout(root)
        outer.setContentsMargins(16, 14, 16, 14)
        outer.setSpacing(12)

        # Header
        hdr = QFrame()
        hdr.setObjectName("headerBar")
        hl = QHBoxLayout(hdr)
        hl.setContentsMargins(16, 11, 16, 11)

        title_col = QVBoxLayout()
        title_col.setSpacing(2)
        lbl_title = QLabel("RVPC-Projects Launcher")
        lbl_title.setObjectName("appTitle")
        lbl_sub = QLabel("Olimex RVPC (CH32V003)  •  15 Proje  •  Otomatik Kurulum, Derleme, WCH-LinkE Yükleme ve Başlatma")
        lbl_sub.setObjectName("appSub")
        title_col.addWidget(lbl_title)
        title_col.addWidget(lbl_sub)
        hl.addLayout(title_col, 1)

        self.lbl_tools = QLabel("Kontrol ediliyor...")
        self.lbl_tools.setObjectName("pillOk")
        hl.addWidget(self.lbl_tools)
        outer.addWidget(hdr)

        # Main splitter
        split = QSplitter(Qt.Horizontal)
        outer.addWidget(split, 1)

        # Left panel: Search + Project Tree
        left_card = QFrame()
        left_card.setObjectName("card")
        ll = QVBoxLayout(left_card)
        ll.setContentsMargins(12, 12, 12, 12)
        ll.setSpacing(8)

        lbl_list = QLabel("PROJELER (ÇİFT TIKLA = BAŞLAT)")
        lbl_list.setObjectName("sectionLabel")
        ll.addWidget(lbl_list)

        self.edit_search = QLineEdit()
        self.edit_search.setPlaceholderText("Proje ara (ör. racer, media, tetris)...")
        self.edit_search.textChanged.connect(self._filter_tree)
        ll.addWidget(self.edit_search)

        self.tree = QTreeWidget()
        self.tree.setHeaderHidden(True)
        self.tree.setAnimated(True)
        self.tree.currentItemChanged.connect(self._on_tree_selection)
        self.tree.itemDoubleClicked.connect(self._on_tree_double_click)
        ll.addWidget(self.tree, 1)

        left_card.setMinimumWidth(265)
        split.addWidget(left_card)

        # Right panel: Details + Actions + Live Console
        right_card = QFrame()
        right_card.setObjectName("card")
        rl = QVBoxLayout(right_card)
        rl.setContentsMargins(16, 14, 16, 14)
        rl.setSpacing(10)

        top_info = QHBoxLayout()
        info_col = QVBoxLayout()
        info_col.setSpacing(3)
        self.lbl_proj_title = QLabel("—")
        self.lbl_proj_title.setObjectName("projTitle")
        self.lbl_proj_path = QLabel("")
        self.lbl_proj_path.setObjectName("projPath")
        info_col.addWidget(self.lbl_proj_title)
        info_col.addWidget(self.lbl_proj_path)
        top_info.addLayout(info_col, 1)

        self.lbl_mode = QLabel("")
        self.lbl_mode.setObjectName("modeBadge")
        top_info.addWidget(self.lbl_mode, alignment=Qt.AlignTop)
        rl.addLayout(top_info)

        self.lbl_desc = QLabel("")
        self.lbl_desc.setWordWrap(True)
        self.lbl_desc.setStyleSheet("color: #c9d6e3; font-size: 13.5px;")
        rl.addWidget(self.lbl_desc)

        ctrl_box = QFrame()
        ctrl_box.setStyleSheet("background-color: #0e141a; border: 1px solid #202c38; border-radius: 7px;")
        cb_lay = QHBoxLayout(ctrl_box)
        cb_lay.setContentsMargins(10, 8, 10, 8)
        lbl_ch = QLabel("KONTROLLER:")
        lbl_ch.setStyleSheet("color: #52e5a7; font-size: 11px; font-weight: 700;")
        self.lbl_controls = QLabel("")
        self.lbl_controls.setWordWrap(True)
        self.lbl_controls.setStyleSheet("color: #b7c8da; font-size: 12px;")
        cb_lay.addWidget(lbl_ch)
        cb_lay.addWidget(self.lbl_controls, 1)
        rl.addWidget(ctrl_box)

        # Action buttons
        btn_row = QHBoxLayout()
        btn_row.setSpacing(8)
        self.btn_start = QPushButton("Derle, Yükle && Başlat")
        self.btn_start.setObjectName("btnPrimary")
        self.btn_start.clicked.connect(lambda: self._run_action("start"))
        btn_row.addWidget(self.btn_start)

        self.btn_quick = QPushButton("Hızlı Yükle")
        self.btn_quick.setToolTip("Önceden derlenmiş firmware.bin varsa derlemeden ~2 sn içinde karta yükler.")
        self.btn_quick.clicked.connect(lambda: self._run_action("quick_flash"))
        btn_row.addWidget(self.btn_quick)

        self.btn_build = QPushButton("Sadece Derle")
        self.btn_build.clicked.connect(lambda: self._run_action("build"))
        btn_row.addWidget(self.btn_build)

        btn_row.addStretch(1)

        self.btn_extra = QPushButton("")
        self.btn_extra.setObjectName("btnAccent")
        self.btn_extra.setVisible(False)
        self.btn_extra.clicked.connect(self._on_extra_clicked)
        btn_row.addWidget(self.btn_extra)
        rl.addLayout(btn_row)

        # Console header + clear
        con_hdr = QHBoxLayout()
        lbl_con = QLabel("DERLEME / YÜKLEME ÇIKTISI")
        lbl_con.setObjectName("sectionLabel")
        con_hdr.addWidget(lbl_con)
        con_hdr.addStretch(1)
        self.btn_clear = QPushButton("Temizle")
        self.btn_clear.setStyleSheet("padding: 3px 10px; font-size: 11px;")
        self.btn_clear.clicked.connect(lambda: self.console.clear())
        con_hdr.addWidget(self.btn_clear)
        rl.addLayout(con_hdr)

        self.console = QPlainTextEdit()
        self.console.setObjectName("console")
        self.console.setReadOnly(True)
        self.console.setMaximumBlockCount(3000)
        self.console.setPlainText(
            "Hazır. Soldan bir proje seçip 'Derle, Yükle & Başlat' düğmesine tıklayın\n"
            "(veya proje üzerine çift tıklayın).\n"
        )
        rl.addWidget(self.console, 1)

        # Progress + status bar
        stat_row = QHBoxLayout()
        self.lbl_status = QLabel("Hazır")
        self.lbl_status.setStyleSheet("color: #93a7bc; font-size: 12px;")
        self.progress = QProgressBar()
        self.progress.setRange(0, 1)
        self.progress.setValue(0)
        self.progress.setTextVisible(False)
        self.progress.setFixedWidth(180)
        stat_row.addWidget(self.lbl_status, 1)
        stat_row.addWidget(self.progress)
        rl.addLayout(stat_row)

        split.addWidget(right_card)
        split.setStretchFactor(0, 0)
        split.setStretchFactor(1, 1)
        split.setSizes([305, 650])

    def _update_tool_badge(self) -> None:
        pio = _find_pio()
        wl = _find_wlink()
        ch32 = CH32V_PLATFORM_DIR.is_dir()
        if pio and wl and ch32:
            self.lbl_tools.setObjectName("pillOk")
            self.lbl_tools.setText("● PlatformIO + CH32V + wlink Hazır")
        else:
            missing = []
            if not pio:
                missing.append("PlatformIO")
            if not ch32:
                missing.append("CH32V")
            if not wl:
                missing.append("wlink")
            self.lbl_tools.setObjectName("pillWarn")
            self.lbl_tools.setText(f"● Otomatik kurulacak: {', '.join(missing)}")
        self.lbl_tools.style().unpolish(self.lbl_tools)
        self.lbl_tools.style().polish(self.lbl_tools)

    def _populate_tree(self) -> None:
        self.tree.clear()
        groups: dict[str, QTreeWidgetItem] = {}
        group_labels = {
            "03-native-games": "03-native-games (12)",
        }
        for p in self.projects:
            if p.group != "Projeler" and p.group != p.name:
                parent = groups.get(p.group)
                if parent is None:
                    parent = QTreeWidgetItem([group_labels.get(p.group, p.group)])
                    parent.setData(0, Qt.UserRole, None)
                    f = parent.font(0)
                    f.setBold(True)
                    parent.setFont(0, f)
                    self.tree.addTopLevelItem(parent)
                    groups[p.group] = parent
                item = QTreeWidgetItem([p.name])
                item.setData(0, Qt.UserRole, p)
                parent.addChild(item)
            else:
                item = QTreeWidgetItem([p.name])
                item.setData(0, Qt.UserRole, p)
                f = item.font(0)
                f.setBold(True)
                item.setFont(0, f)
                self.tree.addTopLevelItem(item)
        self.tree.expandAll()

    def _filter_tree(self, text: str) -> None:
        q = text.strip().lower()
        for i in range(self.tree.topLevelItemCount()):
            top = self.tree.topLevelItem(i)
            if top.childCount() == 0:
                p = top.data(0, Qt.UserRole)
                match = (not q) or (p and (q in p.name.lower() or q in p.description.lower()))
                top.setHidden(not match)
            else:
                any_vis = False
                for j in range(top.childCount()):
                    ch = top.child(j)
                    p = ch.data(0, Qt.UserRole)
                    match = (not q) or (p and (q in p.name.lower() or q in p.description.lower()))
                    ch.setHidden(not match)
                    if match:
                        any_vis = True
                top.setHidden(not any_vis)
                if any_vis:
                    top.setExpanded(True)

    def _select_project_in_tree(self, target: RvProject) -> None:
        for i in range(self.tree.topLevelItemCount()):
            top = self.tree.topLevelItem(i)
            if top.data(0, Qt.UserRole) is target:
                self.tree.setCurrentItem(top)
                return
            for j in range(top.childCount()):
                ch = top.child(j)
                if ch.data(0, Qt.UserRole) is target:
                    self.tree.setCurrentItem(ch)
                    return

    def _on_tree_selection(self, cur: Optional[QTreeWidgetItem], _prev) -> None:
        if cur is None:
            return
        proj = cur.data(0, Qt.UserRole)
        if not isinstance(proj, RvProject):
            return
        self.selected_proj = proj
        self.lbl_proj_title.setText(proj.name)
        self.lbl_proj_path.setText(f"projects/{proj.rel_path}")
        self.lbl_mode.setText(_detect_vga_mode(proj))
        self.lbl_desc.setText(proj.description)
        self.lbl_controls.setText(proj.controls)

        fw = _find_firmware_bin(proj)
        self.btn_quick.setText(f"Hızlı Yükle ({fw.stat().st_size // 1024} KB)" if fw else "Hızlı Yükle")

        # Contextual button
        if proj.name == "04-media-player":
            self.btn_extra.setText("Medya Oynatıcıyı Aç")
            self.btn_extra.setVisible(True)
        elif proj.name == "01-hardware-test":
            self.btn_extra.setText("Canlı Ekran Görüntüsü")
            self.btn_extra.setVisible(True)
        elif proj.name == "02-chip8-emulator":
            self.btn_extra.setText(".ch8 ROM Paketle...")
            self.btn_extra.setVisible(True)
        else:
            self.btn_extra.setVisible(False)

    def _on_tree_double_click(self, item: QTreeWidgetItem, _col: int) -> None:
        proj = item.data(0, Qt.UserRole)
        if isinstance(proj, RvProject) and not (self.worker and self.worker.isRunning()):
            self._run_action("start")

    def _set_busy(self, busy: bool) -> None:
        for b in (self.btn_start, self.btn_quick, self.btn_build, self.btn_extra):
            b.setEnabled(not busy)
        self.tree.setEnabled(not busy)
        if busy:
            self.progress.setRange(0, 0)  # indeterminate pulse
        else:
            self.progress.setRange(0, 1)
            self.progress.setValue(0)

    def _append_log(self, line: str) -> None:
        self.console.appendPlainText(line)
        sb = self.console.verticalScrollBar()
        sb.setValue(sb.maximum())

    def _run_action(self, action: str, extra_arg: str = "") -> None:
        if self.selected_proj is None:
            return
        if self.worker and self.worker.isRunning():
            return
        self._set_busy(True)
        w = TaskWorker(action, self.selected_proj, extra_arg=extra_arg, parent=self)
        w.log_line.connect(self._append_log)
        w.status.connect(self.lbl_status.setText)
        w.done.connect(self._on_task_done)
        self.worker = w
        w.start()

    def _on_task_done(self, ok: bool, msg: str) -> None:
        self._set_busy(False)
        self.progress.setValue(1 if ok else 0)
        self.lbl_status.setText(msg)
        self._update_tool_badge()
        if self.selected_proj is not None:
            fw = _find_firmware_bin(self.selected_proj)
            self.btn_quick.setText(f"Hızlı Yükle ({fw.stat().st_size // 1024} KB)" if fw else "Hızlı Yükle")
        if not ok:
            QMessageBox.warning(self, "RVPC-Projects Launcher", msg)

    def _on_extra_clicked(self) -> None:
        if self.selected_proj is None:
            return
        if self.selected_proj.name == "04-media-player":
            msg = _launch_companion_detached(self.selected_proj)
            if msg:
                self._append_log(f"[OK] {msg}")
                self.lbl_status.setText(msg)
        elif self.selected_proj.name == "01-hardware-test":
            self._run_action("capture")
        elif self.selected_proj.name == "02-chip8-emulator":
            path, _ = QFileDialog.getOpenFileName(
                self, "CHIP-8 ROM Seç", "", "CHIP-8 ROM (*.ch8 *.rom);;All Files (*)"
            )
            if path:
                self._run_action("pack_rom", extra_arg=path)


def main() -> int:
    args = sys.argv[1:]
    smoke_exit = "--smoke-exit" in args
    pos = [a for a in args if not a.startswith("--")]
    app = QApplication(sys.argv)
    win = StarterWindow(initial_target=pos[0] if pos else "")
    if smoke_exit:
        win.show()
        app.processEvents()
        win.close()
        return 0
    win.show()
    return app.exec()


if __name__ == "__main__":
    raise SystemExit(main())
