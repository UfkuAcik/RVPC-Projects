#!/usr/bin/env python3
"""
rvpc_player.py - Real-Time Audio & Video Media Player for Olimex RVPC (CH32V003)

Features:
  - Streams ANY video OR audio file (MP4, MKV, AVI, WEBM, GIF, MP3, WAV, FLAC, OGG...)
    over WCH-LinkE non-halting DMDATA0/DMDATA1 debug mailbox at 640x480@60Hz (128x64 1-bit).
  - Default HQ Audio: 15.738 kHz 1-bit Sigma-Delta PDM streamed to PC4 piezo buzzer.
  - Retro 8-Bit Audio Mode toggle: keeps 128x64 video quality UNCHANGED, switches buzzer
    to real-time pitch-extracted square-wave beep/boop chiptune synthesis!
  - Audio-only files automatically render a live oscilloscope + FFT spectrum visualizer.
  - Timeline seek slider, Play/Pause/Stop, Bayer/Floyd-Steinberg dithering toggle, live stats.

Requirements: pip install -r requirements.txt
License: MIT
"""

from __future__ import annotations

import math
import os
import sys
import threading
import time
from collections import deque
from pathlib import Path
from typing import Optional

import numpy as np
from PIL import Image, ImageDraw, ImageFont

from PySide6.QtCore import Qt, QThread, Signal, QTimer
from PySide6.QtGui import QFont, QImage, QPixmap
from PySide6.QtWidgets import (
    QApplication,
    QComboBox,
    QFileDialog,
    QFrame,
    QHBoxLayout,
    QLabel,
    QMainWindow,
    QMessageBox,
    QPushButton,
    QSlider,
    QVBoxLayout,
    QWidget,
)

from wch_link_stream import (
    AudioPcmEncoder,
    WchLinkStreamer,
    dither_frame_1bit,
    extract_retro_freq,
)

AUDIO_RATE_DIV = 4  # 31475 / 4 = 7869 Hz 6-bit PCM -> 31.475 kHz ultrasonic PWM
AUDIO_RATE = 7869
RVPC_W = 128
RVPC_H = 64

DARK_QSS = """
QMainWindow, QWidget {
    background-color: #0e1318;
    color: #e6edf3;
    font-family: 'Segoe UI', 'Inter', sans-serif;
    font-size: 13px;
}
QFrame#panel {
    background-color: #161d24;
    border: 1px solid #26313c;
    border-radius: 10px;
}
QLabel#title {
    font-size: 18px;
    font-weight: 700;
    color: #58e6a9;
}
QLabel#subtitle {
    color: #8b9bb0;
    font-size: 12px;
}
QLabel#screenFrame {
    background-color: #050709;
    border: 2px solid #2e3d4c;
    border-radius: 8px;
}
QLabel#statBadge {
    background-color: #111820;
    border: 1px solid #25323e;
    border-radius: 6px;
    padding: 4px 10px;
    color: #b8c7d9;
    font-family: 'Consolas', monospace;
    font-size: 12px;
}
QPushButton {
    background-color: #1f2a35;
    border: 1px solid #324252;
    border-radius: 7px;
    padding: 7px 14px;
    font-weight: 600;
    color: #e6edf3;
}
QPushButton:hover {
    background-color: #283645;
    border-color: #4a637a;
}
QPushButton:pressed {
    background-color: #1a232c;
}
QPushButton:disabled {
    color: #556677;
    background-color: #141a20;
    border-color: #202a33;
}
QPushButton#btnPrimary {
    background-color: #187a56;
    border-color: #28a878;
    color: #ffffff;
}
QPushButton#btnPrimary:hover {
    background-color: #1f966a;
}
QPushButton#btnRetro {
    background-color: #2a2138;
    border: 1px solid #59417d;
    color: #e1d4ff;
}
QPushButton#btnRetro:checked {
    background-color: #6b2fb5;
    border: 1px solid #b484ff;
    color: #ffffff;
}
QPushButton#btnConnect:checked {
    background-color: #145c43;
    border: 1px solid #35d093;
    color: #d6ffef;
}
QSlider::groove:horizontal {
    height: 6px;
    background: #25313d;
    border-radius: 3px;
}
QSlider::sub-page:horizontal {
    background: #38d399;
    border-radius: 3px;
}
QSlider::handle:horizontal {
    width: 14px;
    height: 14px;
    margin: -4px 0;
    border-radius: 7px;
    background: #e6edf3;
    border: 2px solid #38d399;
}
QComboBox {
    background-color: #1f2a35;
    border: 1px solid #324252;
    border-radius: 6px;
    padding: 5px 10px;
    color: #e6edf3;
}
"""


def _fmt_time(sec: float) -> str:
    sec = max(0, int(sec))
    m, s = divmod(sec, 60)
    h, m = divmod(m, 60)
    if h:
        return f"{h:d}:{m:02d}:{s:02d}"
    return f"{m:02d}:{s:02d}"


def _letterbox_gray(img: Image.Image) -> np.ndarray:
    """Resize preserving aspect ratio onto a 128x64 black canvas (uint8 grayscale)."""
    gray = img.convert("L")
    iw, ih = gray.size
    if iw == 0 or ih == 0:
        return np.zeros((RVPC_H, RVPC_W), dtype=np.uint8)
    scale = min(RVPC_W / iw, RVPC_H / ih)
    nw = max(1, min(RVPC_W, int(round(iw * scale))))
    nh = max(1, min(RVPC_H, int(round(ih * scale))))
    resized = gray.resize((nw, nh), Image.Resampling.BILINEAR)
    canvas = Image.new("L", (RVPC_W, RVPC_H), 0)
    canvas.paste(resized, ((RVPC_W - nw) // 2, (RVPC_H - nh) // 2))
    arr = np.asarray(canvas, dtype=np.uint8)
    # Gentle S-curve contrast boost makes 1-bit monochrome pop on CRT/LCD TVs
    f = arr.astype(np.float32) / 255.0
    f = np.clip((f - 0.5) * 1.18 + 0.5, 0.0, 1.0)
    return (f * 255.0).astype(np.uint8)


def _render_audio_visualizer(samples: np.ndarray, title: str, pos_s: float, dur_s: float, retro: bool, loud_sdm: bool = False) -> np.ndarray:
    """Render a sharp 128x64 monochrome oscilloscope + spectrum analyzer for audio-only files."""
    canvas = Image.new("L", (RVPC_W, RVPC_H), 0)
    draw = ImageDraw.Draw(canvas)

    # Header bar (clean tiny bitmap text — zero overlap with mode badge)
    label = (title[:13] if title else "AUDIO").upper().replace("_", " ")
    draw.text((2, 0), label, fill=255)
    # Clear right badge region before drawing mode tag
    draw.rectangle((96, 0, 127, 9), fill=255 if retro else 0)
    tag = "8BIT" if retro else ("SDM" if loud_sdm else "PWM")
    draw.text((99, 0), tag, fill=0 if retro else 255)
    draw.line((0, 10, 127, 10), fill=255)

    # Oscilloscope waveform (y = 12..34)
    if samples.size >= 16:
        idx = np.linspace(0, samples.size - 1, RVPC_W).astype(np.int32)
        wave = np.clip(samples[idx], -1.0, 1.0)
        pts = [(x, int(23 - wave[x] * 10.0)) for x in range(RVPC_W)]
        draw.line(pts, fill=255, width=1)

        # 16-band FFT spectrum (y = 36..57)
        win = samples * np.hanning(samples.size).astype(np.float32)
        spec = np.abs(np.fft.rfft(win))
        n_bins = spec.size
        for b in range(16):
            lo = max(1, int((b / 16.0) ** 1.5 * n_bins * 0.6))
            hi = max(lo + 1, int(((b + 1) / 16.0) ** 1.5 * n_bins * 0.6))
            mag = float(np.mean(spec[lo:min(hi, n_bins)]))
            bh = int(min(18.0, mag * 0.65))
            x0 = b * 8 + 1
            draw.rectangle((x0, 56 - bh, x0 + 5, 56), fill=255)
    else:
        draw.line((0, 23, 127, 23), fill=255)

    # Bottom progress bar
    draw.rectangle((2, 59, 125, 62), outline=255)
    if dur_s > 0.1:
        pw = int(121 * max(0.0, min(1.0, pos_s / dur_s)))
        if pw > 0:
            draw.rectangle((3, 60, 3 + pw, 61), fill=255)

    return np.asarray(canvas, dtype=np.uint8)


class MediaStreamWorker(QThread):
    """Background decoder & non-halting WCH-LinkE real-time streamer."""

    frame_ready = Signal(bytes)            # 1024-byte 1-bit framebuffer for preview
    position_changed = Signal(float, float)  # (pos_s, dur_s)
    stats_changed = Signal(str)
    status_changed = Signal(str)
    finished_playback = Signal()
    error_occurred = Signal(str)

    def __init__(self, streamer: WchLinkStreamer, parent=None) -> None:
        super().__init__(parent)
        self.streamer = streamer
        self._lock = threading.Lock()
        self._media_path: Optional[str] = None
        self._playing = False
        self._paused = False
        self._stop_flag = False
        self._pending_seek: Optional[float] = None
        self._retro_mode = False
        self._loud_sdm = False
        self._ordered_dither = True
        self._duration = 0.0

    def load_file(self, path: str) -> None:
        with self._lock:
            self._media_path = path
            self._pending_seek = 0.0

    def set_retro_mode(self, enabled: bool) -> None:
        with self._lock:
            self._retro_mode = bool(enabled)

    def set_loud_sdm(self, enabled: bool) -> None:
        with self._lock:
            self._loud_sdm = bool(enabled)

    def set_ordered_dither(self, ordered: bool) -> None:
        with self._lock:
            self._ordered_dither = bool(ordered)

    def request_seek(self, sec: float) -> None:
        with self._lock:
            self._pending_seek = max(0.0, float(sec))

    def set_paused(self, paused: bool) -> None:
        with self._lock:
            self._paused = bool(paused)

    def stop_playback(self) -> None:
        with self._lock:
            self._stop_flag = True
            self._playing = False

    def run(self) -> None:
        import av

        with self._lock:
            path = self._media_path
            self._stop_flag = False
            self._playing = True
            self._paused = False

        if not path:
            return

        try:
            container = av.open(path)
        except Exception as exc:
            self.error_occurred.emit(f"Cannot open media file:\n{exc}")
            return

        v_stream = next((s for s in container.streams if s.type == "video"), None)
        a_stream = next((s for s in container.streams if s.type == "audio"), None)
        if v_stream is None and a_stream is None:
            container.close()
            self.error_occurred.emit("Selected file contains no audio or video streams.")
            return

        if container.duration:
            self._duration = float(container.duration) / av.time_base
        elif v_stream and v_stream.duration and v_stream.time_base:
            self._duration = float(v_stream.duration * v_stream.time_base)
        elif a_stream and a_stream.duration and a_stream.time_base:
            self._duration = float(a_stream.duration * a_stream.time_base)
        else:
            self._duration = 0.0

        resampler = None
        if a_stream is not None:
            resampler = av.AudioResampler(format="fltp", layout="mono", rate=AUDIO_RATE)

        streams = [s for s in (v_stream, a_stream) if s is not None]
        audio_queue: deque[np.ndarray] = deque()
        audio_buf = np.zeros(0, dtype=np.float32)
        pcm_encoder = AudioPcmEncoder(sample_rate=AUDIO_RATE)
        recent_vis = np.zeros(512, dtype=np.float32)
        track_title = Path(path).stem

        # Start wall-clock sync
        cur_pts = 0.0
        wall_start = time.perf_counter()
        last_ui_time = 0.0
        last_audio_push = 0.0
        last_retro_send = 0.0
        last_telem_time = 0.0
        frames_sent = 0
        fps_window_t = time.perf_counter()
        fps_val = 0.0
        ring_used = 0
        bytes_window = 0
        kbps_val = 0.0
        prev_retro = self._retro_mode
        first_frame = True

        def _do_seek(target_sec: float) -> None:
            nonlocal cur_pts, wall_start, audio_buf, first_frame, ring_used
            target_ts = int(target_sec * av.time_base)
            container.seek(target_ts, any_frame=False, backward=True)
            audio_queue.clear()
            audio_buf = np.zeros(0, dtype=np.float32)
            pcm_encoder.reset()
            ring_used = 0
            cur_pts = target_sec
            wall_start = time.perf_counter() - target_sec
            first_frame = True
            if self.streamer.connected:
                try:
                    self.streamer.send_mute()
                except Exception:
                    pass

        def _service_audio(force: bool = False) -> None:
            nonlocal audio_buf, last_retro_send, last_telem_time, last_audio_push, ring_used, bytes_window
            if a_stream is None or audio_buf.size == 0:
                return
            with self._lock:
                retro_now = self._retro_mode
                loud_now = self._loud_sdm
            now_a = time.perf_counter()
            if retro_now:
                if force or (now_a - last_retro_send) >= 0.045:
                    last_retro_send = now_a
                    win_sz = min(audio_buf.size, int(AUDIO_RATE * 0.05))
                    seg = audio_buf[:win_sz]
                    audio_buf = audio_buf[win_sz:]
                    freq = extract_retro_freq(seg, AUDIO_RATE)
                    if self.streamer.connected:
                        self.streamer.send_retro_tone(freq, 55 if freq else 0)
            else:
                if self.streamer.connected and (force or (now_a - last_telem_time) >= 0.015):
                    last_telem_time = now_a
                    try:
                        ring_used, _, _ = self.streamer.read_telemetry()
                    except Exception:
                        pass
                if force or (now_a - last_audio_push) >= 0.010:
                    last_audio_push = now_a
                    free_est = max(0, 224 - ring_used) if self.streamer.connected else 64
                    want = (min(80, free_est) // 4) * 4
                    if want >= 4 and audio_buf.size >= want:
                        seg = audio_buf[:want]
                        audio_buf = audio_buf[want:]
                        if self.streamer.connected:
                            q6 = pcm_encoder.encode(seg)
                            pk = self.streamer.send_pcm6_samples(
                                q6, rate_div=AUDIO_RATE_DIV, loud_sdm=loud_now
                            )
                            bytes_window += pk * 3
                            ring_used = min(255, ring_used + want)

        with self._lock:
            ps = self._pending_seek
            self._pending_seek = None
        if ps and ps > 0.0:
            _do_seek(ps)

        self.status_changed.emit(
            f"Playing {'Video+Audio' if (v_stream and a_stream) else ('Video' if v_stream else 'Audio Visualizer')}"
        )

        try:
            demux_iter = container.demux(*streams)
            while True:
                with self._lock:
                    if self._stop_flag:
                        break
                    paused = self._paused
                    retro = self._retro_mode
                    ordered = self._ordered_dither
                    seek_req = self._pending_seek
                    self._pending_seek = None

                if seek_req is not None:
                    _do_seek(seek_req)
                    demux_iter = container.demux(*streams)
                    continue

                if paused:
                    pcm_encoder.reset()
                    if self.streamer.connected:
                        try:
                            self.streamer.send_mute()
                        except Exception:
                            pass
                    pause_t0 = time.perf_counter()
                    time.sleep(0.03)
                    wall_start += time.perf_counter() - pause_t0
                    continue

                if retro != prev_retro:
                    prev_retro = retro
                    pcm_encoder.reset()
                    ring_used = 0
                    if self.streamer.connected:
                        try:
                            self.streamer.send_mute()
                        except Exception:
                            pass

                try:
                    packet = next(demux_iter)
                except StopIteration:
                    break
                if packet.dts is None:
                    continue

                for frame in packet.decode():
                    with self._lock:
                        if self._stop_flag or self._paused or self._pending_seek is not None:
                            break
                        retro = self._retro_mode
                        ordered = self._ordered_dither

                    now = time.perf_counter()

                    if isinstance(frame, av.AudioFrame) and resampler is not None:
                        for rf in resampler.resample(frame):
                            arr = rf.to_ndarray()
                            if arr.ndim == 2:
                                mono = arr[0].astype(np.float32)
                            else:
                                mono = arr.astype(np.float32)
                            audio_queue.append(mono)
                            recent_vis = np.concatenate([recent_vis, mono])[-512:]
                        # Keep cur_pts updated for audio-only files
                        if v_stream is None and frame.time is not None:
                            cur_pts = float(frame.time)
                            # Pace audio-only playback cleanly
                            target_wall = wall_start + cur_pts
                            if target_wall > now:
                                time.sleep(min(0.05, target_wall - now))
                                now = time.perf_counter()

                    # Flatten queued audio samples
                    while audio_queue:
                        audio_buf = np.concatenate([audio_buf, audio_queue.popleft()])

                    # Service audio streaming (either HQ ultrasonic PWM or Retro 8-bit square wave)
                    try:
                        _service_audio(force=False)
                    except Exception as exc:
                        self.error_occurred.emit(f"USB error: {exc}")
                        break
                    # Trim audio backlog if previewing without hardware
                    if audio_buf.size > AUDIO_RATE:
                        audio_buf = audio_buf[-AUDIO_RATE // 4 :]

                    # Service video frame (or audio-only visualizer)
                    fb: Optional[bytes] = None
                    if isinstance(frame, av.VideoFrame):
                        if frame.time is not None:
                            cur_pts = float(frame.time)
                        target_wall = wall_start + cur_pts
                        lag = now - target_wall
                        if lag > 0.12 and not first_frame:
                            continue  # drop late video frame to stay synced with audio!
                        if lag < -0.004:
                            time.sleep(min(0.05, -lag))
                            now = time.perf_counter()
                        gray = _letterbox_gray(frame.to_image())
                        fb = dither_frame_1bit(gray, ordered=ordered)
                    elif v_stream is None and (now - last_ui_time) >= 0.05:
                        gray = _render_audio_visualizer(recent_vis, track_title, cur_pts, self._duration, retro, self._loud_sdm)
                        fb = dither_frame_1bit(gray, ordered=True)

                    if fb is not None:
                        if self.streamer.connected:
                            try:
                                pk = self.streamer.send_frame(
                                    fb,
                                    force_full=first_frame,
                                    interleave_cb=_service_audio,
                                    interleave_every=28,
                                )
                                bytes_window += pk * 3
                            except Exception as exc:
                                self.error_occurred.emit(f"USB stream error: {exc}")
                                break
                        first_frame = False
                        frames_sent += 1
                        self.frame_ready.emit(fb)

                    if (now - last_ui_time) >= 0.10:
                        last_ui_time = now
                        self.position_changed.emit(cur_pts, self._duration)

                    wdt = now - fps_window_t
                    if wdt >= 0.5:
                        fps_val = frames_sent / wdt
                        kbps_val = bytes_window / wdt / 1024.0
                        frames_sent = 0
                        bytes_window = 0
                        fps_window_t = now
                        mode_txt = "8-BIT RETRO" if retro else ("LOUD SDM" if self._loud_sdm else "HQ PWM")
                        self.stats_changed.emit(
                            f"{fps_val:4.1f} FPS  |  {kbps_val:4.1f} KB/s  |  BUF {int(ring_used*100/255):3d}%  |  {mode_txt}"
                        )
        except Exception as exc:
            self.error_occurred.emit(f"Playback error: {exc}")
        finally:
            if self.streamer.connected:
                try:
                    self.streamer.send_mute()
                except Exception:
                    pass
            container.close()
            self.finished_playback.emit()


class RvpcMediaPlayer(QMainWindow):
    """Main desktop GUI window for Olimex RVPC Media Player."""

    def __init__(self) -> None:
        super().__init__()
        self.setWindowTitle("RVPC Media Player — WCH-LinkE Real-Time A/V Streamer")
        self.resize(780, 620)
        self.setStyleSheet(DARK_QSS)

        self.streamer = WchLinkStreamer()
        self.worker: Optional[MediaStreamWorker] = None
        self._media_path: Optional[str] = None
        self._duration = 0.0
        self._seeking_drag = False
        self._retro_enabled = False
        self._loud_sdm = False

        self._build_ui()
        self._draw_idle_preview()

    def _build_ui(self) -> None:
        root = QWidget()
        self.setCentralWidget(root)
        main = QVBoxLayout(root)
        main.setContentsMargins(18, 16, 18, 16)
        main.setSpacing(12)

        # Header row
        hdr = QHBoxLayout()
        title_box = QVBoxLayout()
        lbl_title = QLabel("RVPC Media Player")
        lbl_title.setObjectName("title")
        lbl_sub = QLabel("128×64 VGA Real-Time Video  •  HQ 31.5 kHz Ultrasonic PWM / Retro 8-Bit Audio  •  WCH-LinkE")
        lbl_sub.setObjectName("subtitle")
        title_box.addWidget(lbl_title)
        title_box.addWidget(lbl_sub)
        hdr.addLayout(title_box, 1)

        self.btn_connect = QPushButton("Connect WCH-LinkE")
        self.btn_connect.setObjectName("btnConnect")
        self.btn_connect.setCheckable(True)
        self.btn_connect.clicked.connect(self._toggle_connect)
        hdr.addWidget(self.btn_connect)
        main.addLayout(hdr)

        # Preview card
        screen_panel = QFrame()
        screen_panel.setObjectName("panel")
        sp_lay = QVBoxLayout(screen_panel)
        sp_lay.setContentsMargins(16, 16, 16, 14)
        sp_lay.setAlignment(Qt.AlignCenter)

        self.lbl_screen = QLabel()
        self.lbl_screen.setObjectName("screenFrame")
        self.lbl_screen.setFixedSize(RVPC_W * 5, RVPC_H * 5)
        self.lbl_screen.setAlignment(Qt.AlignCenter)
        sp_lay.addWidget(self.lbl_screen, alignment=Qt.AlignCenter)

        self.lbl_file = QLabel("No media loaded — click Open Video / Audio")
        self.lbl_file.setObjectName("subtitle")
        self.lbl_file.setAlignment(Qt.AlignCenter)
        sp_lay.addWidget(self.lbl_file)
        main.addWidget(screen_panel, 1)

        # Timeline seek slider
        seek_row = QHBoxLayout()
        self.lbl_pos = QLabel("00:00")
        self.lbl_pos.setFont(QFont("Consolas", 10))
        self.slider_seek = QSlider(Qt.Horizontal)
        self.slider_seek.setRange(0, 1000)
        self.slider_seek.setEnabled(False)
        self.slider_seek.sliderPressed.connect(lambda: setattr(self, "_seeking_drag", True))
        self.slider_seek.sliderReleased.connect(self._on_seek_released)
        self.lbl_dur = QLabel("00:00")
        self.lbl_dur.setFont(QFont("Consolas", 10))
        seek_row.addWidget(self.lbl_pos)
        seek_row.addWidget(self.slider_seek, 1)
        seek_row.addWidget(self.lbl_dur)
        main.addLayout(seek_row)

        # Controls bar
        ctrl_panel = QFrame()
        ctrl_panel.setObjectName("panel")
        c_lay = QHBoxLayout(ctrl_panel)
        c_lay.setContentsMargins(12, 10, 12, 10)
        c_lay.setSpacing(8)

        self.btn_open = QPushButton("Open File...")
        self.btn_open.clicked.connect(self._open_file)
        c_lay.addWidget(self.btn_open)

        self.btn_play = QPushButton("Play")
        self.btn_play.setObjectName("btnPrimary")
        self.btn_play.setEnabled(False)
        self.btn_play.clicked.connect(self._toggle_play)
        c_lay.addWidget(self.btn_play)

        self.btn_stop = QPushButton("Stop")
        self.btn_stop.setEnabled(False)
        self.btn_stop.clicked.connect(self._stop)
        c_lay.addWidget(self.btn_stop)

        c_lay.addStretch(1)

        lbl_audio = QLabel("Audio:")
        lbl_audio.setObjectName("subtitle")
        c_lay.addWidget(lbl_audio)
        self.cmb_audio = QComboBox()
        self.cmb_audio.addItems(["Clean PWM", "Loud 31.5k SDM"])
        self.cmb_audio.setToolTip(
            "Clean PWM: ultra-clean ultrasonic hardware PWM. Loud 31.5k SDM: full 5Vpp continuous gated Sigma-Delta (louder!)."
        )
        self.cmb_audio.currentIndexChanged.connect(self._on_audio_mode_changed)
        c_lay.addWidget(self.cmb_audio)

        lbl_dith = QLabel("Dither:")
        lbl_dith.setObjectName("subtitle")
        c_lay.addWidget(lbl_dith)
        self.cmb_dither = QComboBox()
        self.cmb_dither.addItems(["Bayer 4×4 (Fast)", "Floyd-Steinberg (Detail)"])
        self.cmb_dither.currentIndexChanged.connect(self._on_dither_changed)
        c_lay.addWidget(self.cmb_dither)

        self.btn_retro = QPushButton("Retro 8-Bit Audio")
        self.btn_retro.setObjectName("btnRetro")
        self.btn_retro.setCheckable(True)
        self.btn_retro.setToolTip(
            "Keeps video quality identical while switching buzzer audio to retro 8-bit beep/boop chiptune!"
        )
        self.btn_retro.toggled.connect(self._on_retro_toggled)
        c_lay.addWidget(self.btn_retro)
        main.addWidget(ctrl_panel)

        # Telemetry / status bar
        stat_row = QHBoxLayout()
        self.lbl_status = QLabel("Disconnected (Preview Ready)")
        self.lbl_status.setObjectName("statBadge")
        self.lbl_stats = QLabel(" 0.0 FPS  |   0.0 KB/s  |  BUF   0%  |  HQ PWM")
        self.lbl_stats.setObjectName("statBadge")
        stat_row.addWidget(self.lbl_status)
        stat_row.addStretch(1)
        stat_row.addWidget(self.lbl_stats)
        main.addLayout(stat_row)

    def _draw_idle_preview(self) -> None:
        img = Image.new("L", (RVPC_W, RVPC_H), 0)
        d = ImageDraw.Draw(img)
        d.rectangle((2, 2, 125, 61), outline=255)
        d.rectangle((4, 4, 123, 59), outline=255)
        d.text((14, 14), "RVPC MEDIA PLAYER", fill=255)
        d.line((12, 26, 115, 26), fill=255)
        d.text((14, 32), "128x64 @ 60Hz VGA", fill=255)
        d.text((18, 44), "OPEN VIDEO/AUDIO", fill=255)
        fb = dither_frame_1bit(np.asarray(img, dtype=np.uint8), ordered=True)
        self._update_preview(fb)

    def _update_preview(self, fb1024: bytes) -> None:
        bits = np.unpackbits(np.frombuffer(fb1024, dtype=np.uint8), bitorder="big")
        img = (bits.reshape((RVPC_H, RVPC_W)) * 255).astype(np.uint8)
        # Subtle phosphor-white tint for authentic RVPC look
        qimg = QImage(img.data, RVPC_W, RVPC_H, RVPC_W, QImage.Format_Grayscale8).copy()
        pix = QPixmap.fromImage(qimg).scaled(
            RVPC_W * 5, RVPC_H * 5, Qt.KeepAspectRatio, Qt.FastTransformation
        )
        self.lbl_screen.setPixmap(pix)

    def _toggle_connect(self, checked: bool) -> None:
        if checked:
            try:
                ring, rx = self.streamer.connect()
                self.btn_connect.setText("Connected (WCH-LinkE)")
                self.lbl_status.setText(f"Connected  •  RX={rx}  BUF={ring}")
            except Exception as exc:
                self.btn_connect.setChecked(False)
                self.btn_connect.setText("Connect WCH-LinkE")
                self.lbl_status.setText("Connection failed")
                QMessageBox.warning(self, "WCH-LinkE Connection", str(exc))
        else:
            self.streamer.disconnect()
            self.btn_connect.setText("Connect WCH-LinkE")
            self.lbl_status.setText("Disconnected (Preview Ready)")

    def _open_file(self) -> None:
        path, _ = QFileDialog.getOpenFileName(
            self,
            "Open Video or Audio File",
            "",
            "Media Files (*.mp4 *.mkv *.avi *.mov *.webm *.gif *.mp3 *.wav *.flac *.ogg *.m4a *.aac);;All Files (*)",
        )
        if not path:
            return
        self._stop()
        self._media_path = path
        self.lbl_file.setText(Path(path).name)
        self.btn_play.setEnabled(True)
        self.btn_stop.setEnabled(True)
        self.slider_seek.setEnabled(True)
        self._start_worker()

    def _start_worker(self) -> None:
        if not self._media_path:
            return
        w = MediaStreamWorker(self.streamer, self)
        w.load_file(self._media_path)
        w.set_retro_mode(self._retro_enabled)
        w.set_loud_sdm(self._loud_sdm)
        w.set_ordered_dither(self.cmb_dither.currentIndex() == 0)
        w.frame_ready.connect(self._update_preview)
        w.position_changed.connect(self._on_pos_changed)
        w.stats_changed.connect(self.lbl_stats.setText)
        w.status_changed.connect(self.lbl_status.setText)
        w.error_occurred.connect(self._on_error)
        w.finished_playback.connect(self._on_finished)
        self.worker = w
        self.btn_play.setText("Pause")
        w.start()

    def _toggle_play(self) -> None:
        if self.worker is None or not self.worker.isRunning():
            self._start_worker()
            return
        paused = self.btn_play.text() == "Pause"
        self.worker.set_paused(paused)
        self.btn_play.setText("Resume" if paused else "Pause")

    def _stop(self) -> None:
        if self.worker is not None:
            self.worker.stop_playback()
            self.worker.wait(1000)
            self.worker = None
        self.btn_play.setText("Play")
        self.slider_seek.setValue(0)
        self.lbl_pos.setText("00:00")
        if self.streamer.connected:
            try:
                self.streamer.send_mute()
            except Exception:
                pass

    def _on_seek_released(self) -> None:
        self._seeking_drag = False
        if self._duration > 0.0 and self.worker is not None:
            sec = (self.slider_seek.value() / 1000.0) * self._duration
            self.worker.request_seek(sec)

    def _on_pos_changed(self, pos: float, dur: float) -> None:
        self._duration = dur
        self.lbl_pos.setText(_fmt_time(pos))
        self.lbl_dur.setText(_fmt_time(dur))
        if not self._seeking_drag and dur > 0.0:
            self.slider_seek.setValue(int(min(1000.0, (pos / dur) * 1000.0)))

    def _on_dither_changed(self, idx: int) -> None:
        if self.worker is not None:
            self.worker.set_ordered_dither(idx == 0)

    def _on_audio_mode_changed(self, idx: int) -> None:
        self._loud_sdm = (idx == 1)
        if self.worker is not None:
            self.worker.set_loud_sdm(self._loud_sdm)

    def _on_retro_toggled(self, checked: bool) -> None:
        self._retro_enabled = checked
        self.btn_retro.setText("Retro 8-Bit: ON" if checked else "Retro 8-Bit Audio")
        if self.worker is not None:
            self.worker.set_retro_mode(checked)

    def _on_error(self, msg: str) -> None:
        self.lbl_status.setText("Error")
        QMessageBox.warning(self, "RVPC Media Player", msg)

    def _on_finished(self) -> None:
        self.btn_play.setText("Play")
        self.lbl_status.setText("Finished" if self.streamer.connected else "Finished (Preview)")

    def closeEvent(self, event) -> None:
        self._stop()
        self.streamer.disconnect()
        super().closeEvent(event)


def main() -> int:
    auto_connect = "--auto-connect" in sys.argv[1:]
    app = QApplication(sys.argv)
    win = RvpcMediaPlayer()
    win.show()
    if auto_connect:
        def _do_auto_connect() -> None:
            win.btn_connect.setChecked(True)
            win._toggle_connect(True)
        QTimer.singleShot(300, _do_auto_connect)
    return app.exec()


if __name__ == "__main__":
    raise SystemExit(main())
