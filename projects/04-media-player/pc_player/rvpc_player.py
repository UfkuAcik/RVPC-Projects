#!/usr/bin/env python3
"""
rvpc_player.py - Real-Time Audio & Video Media Player for Olimex RVPC (CH32V003)

Features:
  - Streams ANY video OR audio file (MP4, MKV, AVI, WEBM, GIF, MP3, WAV, FLAC, OGG...)
    over WCH-LinkE using self-tagged stateless DMDATA0/DMDATA1 packets (zero screen scramble).
  - Decoupled dual-container decoding + 3 ms fine pacing prevents audio ring underruns!
  - Video Engine:
      * Bayer 4x4 (with Temporal Hysteresis anti-flicker -> cuts shimmer & boosts FPS!)
      * Floyd-Steinberg error diffusion
      * Temporal FRC (4-phase shifting Bayer for virtual grayscale at 60 Hz)
      * Live Brightness / Contrast sliders + Auto-CLAHE local contrast enhancement
  - Audio Engine:
      * Clear 1-Bit (No Hiss, Default): 280 Hz..3.4 kHz bandpass + hysteresis comparator
        + optional Vocal Pre-Emphasis (Voice Boost) for crisp dialogue!
      * 31.5k PDM (Soft): gentler continuous 1st-order Sigma-Delta PDM.
      * Retro 8-Bit Audio: median-smoothed 2-note C64/NES arpeggio chiptune synthesis!
      * Mute Buzzer (Max FPS): stops audio packets so 100% bandwidth goes to video!

Requirements: pip install -r requirements.txt
License: MIT
"""

from __future__ import annotations

import os
import sys
import threading
import time
from collections import deque
from pathlib import Path
from typing import Optional

import numpy as np
from PIL import Image, ImageDraw

from PySide6.QtCore import Qt, QThread, Signal, QTimer
from PySide6.QtGui import QFont, QImage, QPixmap
from PySide6.QtWidgets import (
    QApplication,
    QCheckBox,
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
    AudioPdmEncoder,
    RetroChiptuneExtractor,
    VideoDitherEngine,
    WchLinkStreamer,
    dither_frame_1bit,
)

AUDIO_RATE = 31475
AUDIO_BYTES_PER_SEC = AUDIO_RATE / 8.0
RVPC_W = 128
RVPC_H = 64

DARK_QSS = """
QMainWindow, QWidget {
    background-color: #0e1318;
    color: #e6edf3;
    font-family: 'Segoe UI', 'Inter', sans-serif;
    font-size: 13px;
}
QLabel {
    background-color: transparent;
    border: none;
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
    padding: 6px 12px;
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
QPushButton#btnMute:checked {
    background-color: #7c2d12;
    border: 1px solid #fb923c;
    color: #ffedd5;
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
QCheckBox {
    color: #c7d5e4;
    font-size: 12px;
    spacing: 5px;
    background-color: transparent;
}
QCheckBox::indicator {
    width: 14px;
    height: 14px;
    border-radius: 3px;
    border: 1px solid #3c4f63;
    background-color: #0e141a;
}
QCheckBox::indicator:checked {
    background-color: #1f966a;
    border-color: #38d399;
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
    width: 13px;
    height: 13px;
    margin: -4px 0;
    border-radius: 6px;
    background: #e6edf3;
    border: 2px solid #38d399;
}
QComboBox {
    background-color: #1f2a35;
    border: 1px solid #324252;
    border-radius: 6px;
    padding: 5px 8px;
    color: #e6edf3;
    font-size: 12px;
}
"""


def _fmt_time(sec: float) -> str:
    sec = max(0, int(sec))
    m, s = divmod(sec, 60)
    h, m = divmod(m, 60)
    if h:
        return f"{h:d}:{m:02d}:{s:02d}"
    return f"{m:02d}:{s:02d}"


def _render_audio_visualizer(
    samples: np.ndarray,
    title: str,
    pos_s: float,
    dur_s: float,
    retro: bool,
    audio_mode: str = "clear1bit",
    muted: bool = False,
) -> np.ndarray:
    canvas = Image.new("L", (RVPC_W, RVPC_H), 0)
    draw = ImageDraw.Draw(canvas)

    label = (title[:13] if title else "AUDIO").upper().replace("_", " ")
    draw.text((2, 0), label, fill=255)
    draw.rectangle((96, 0, 127, 9), fill=255 if retro else 0)
    tag = "MUTE" if muted else ("8BIT" if retro else ("PDM" if audio_mode == "pdm" else "1BIT"))
    draw.text((99, 0), tag, fill=0 if retro else 255)
    draw.line((0, 10, 127, 10), fill=255)

    if samples.size >= 16:
        idx = np.linspace(0, samples.size - 1, RVPC_W).astype(np.int32)
        wave = np.clip(samples[idx], -1.0, 1.0)
        pts = [(x, int(23 - wave[x] * 10.0)) for x in range(RVPC_W)]
        draw.line(pts, fill=255, width=1)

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

    draw.rectangle((2, 59, 125, 62), outline=255)
    if dur_s > 0.1:
        pw = int(121 * max(0.0, min(1.0, pos_s / dur_s)))
        if pw > 0:
            draw.rectangle((3, 60, 3 + pw, 61), fill=255)

    return np.asarray(canvas, dtype=np.uint8)


class MediaStreamWorker(QThread):
    """Decoupled dual-container decoder & zero-underrun WCH-LinkE real-time streamer."""

    frame_ready = Signal(bytes)
    position_changed = Signal(float, float)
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
        self._mute_buzzer = False
        self._audio_mode = "clear1bit"
        self._voice_boost = True
        self._dither_mode = "bayer"
        self._anti_flicker = True
        self._brightness = 0
        self._contrast = 1.18
        self._auto_clahe = False
        self._duration = 0.0
        self.min_ring_observed: int = 255
        self.telemetry_samples: int = 0

    def load_file(self, path: str) -> None:
        with self._lock:
            self._media_path = path
            self._pending_seek = 0.0

    def set_retro_mode(self, enabled: bool) -> None:
        with self._lock:
            self._retro_mode = bool(enabled)

    def set_mute_buzzer(self, enabled: bool) -> None:
        with self._lock:
            self._mute_buzzer = bool(enabled)

    def set_audio_mode(self, mode: str) -> None:
        with self._lock:
            self._audio_mode = mode if mode in ("clear1bit", "pdm") else "clear1bit"

    def set_voice_boost(self, enabled: bool) -> None:
        with self._lock:
            self._voice_boost = bool(enabled)

    def set_dither_mode(self, mode: str) -> None:
        with self._lock:
            self._dither_mode = mode if mode in ("bayer", "floyd", "frc") else "bayer"

    def set_anti_flicker(self, enabled: bool) -> None:
        with self._lock:
            self._anti_flicker = bool(enabled)

    def set_brightness(self, val: int) -> None:
        with self._lock:
            self._brightness = max(-50, min(50, int(val)))

    def set_contrast(self, val: float) -> None:
        with self._lock:
            self._contrast = max(0.5, min(2.0, float(val)))

    def set_auto_clahe(self, enabled: bool) -> None:
        with self._lock:
            self._auto_clahe = bool(enabled)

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
            init_amode = self._audio_mode
            init_vb = self._voice_boost

        if not path:
            return

        try:
            probe = av.open(path)
        except Exception as exc:
            self.error_occurred.emit(f"Cannot open media file:\n{exc}")
            return

        has_video = any(s.type == "video" for s in probe.streams)
        has_audio = any(s.type == "audio" for s in probe.streams)
        if not has_video and not has_audio:
            probe.close()
            self.error_occurred.emit("Selected file contains no audio or video streams.")
            return

        if probe.duration:
            self._duration = float(probe.duration) / av.time_base
        else:
            self._duration = 0.0
            for s in probe.streams:
                if s.duration and s.time_base:
                    self._duration = max(self._duration, float(s.duration * s.time_base))
        probe.close()

        v_container = av.open(path) if has_video else None
        a_container = av.open(path) if has_audio else None
        v_stream = next((s for s in v_container.streams if s.type == "video"), None) if v_container else None
        a_stream = next((s for s in a_container.streams if s.type == "audio"), None) if a_container else None
        resampler = av.AudioResampler(format="fltp", layout="mono", rate=AUDIO_RATE) if a_stream else None

        v_iter = v_container.decode(v_stream) if v_stream else None
        a_iter = a_container.decode(a_stream) if a_stream else None
        a_eof = a_iter is None

        audio_chunks: deque[np.ndarray] = deque()
        audio_buf = np.zeros(0, dtype=np.float32)
        recent_vis = np.zeros(512, dtype=np.float32)
        encoder = AudioPdmEncoder(sample_rate=AUDIO_RATE, mode=init_amode, pre_emphasis=init_vb)
        retro_ext = RetroChiptuneExtractor()
        dither_eng = VideoDitherEngine()
        track_title = Path(path).stem

        cur_pts = 0.0
        wall_start = time.perf_counter()
        last_ui_time = 0.0
        last_retro_send = 0.0
        last_telem_time = 0.0
        last_ring_est_t = time.perf_counter()
        ring_used = 0.0
        self.min_ring_observed = 255
        self.telemetry_samples = 0
        frames_sent = 0
        fps_window_t = time.perf_counter()
        bytes_window = 0
        prev_retro = self._retro_mode
        prev_muted = self._mute_buzzer
        first_frame = True

        def _refill_audio_buf(min_samples: int = 16000) -> None:
            nonlocal a_eof, audio_buf
            if a_iter is None or a_eof:
                return
            while audio_buf.size < min_samples and not a_eof:
                try:
                    af = next(a_iter)
                except StopIteration:
                    a_eof = True
                    break
                except Exception:
                    a_eof = True
                    break
                if resampler is not None:
                    for rf in resampler.resample(af):
                        arr = rf.to_ndarray()
                        mono = arr[0].astype(np.float32) if arr.ndim == 2 else arr.astype(np.float32)
                        audio_chunks.append(mono)
                        recent_vis[:] = np.concatenate([recent_vis, mono])[-512:]
                if audio_chunks:
                    if audio_buf.size == 0:
                        audio_buf = np.concatenate(list(audio_chunks))
                    else:
                        audio_buf = np.concatenate([audio_buf, *audio_chunks])
                    audio_chunks.clear()

        def _service_audio(force: bool = False) -> None:
            nonlocal audio_buf, last_retro_send, last_telem_time, last_ring_est_t, ring_used, bytes_window
            if a_stream is None:
                return
            with self._lock:
                retro_now = self._retro_mode
                muted_now = self._mute_buzzer
                amode_now = self._audio_mode
                vb_now = self._voice_boost

            # Mute Buzzer (Max FPS): skip all audio encoding & USB packets!
            if muted_now:
                # Drain slowly to keep visualizer synced for audio-only files
                if v_stream is None:
                    _refill_audio_buf(min_samples=8000)
                    now_m = time.perf_counter()
                    dt_m = max(0.0, now_m - last_ring_est_t)
                    last_ring_est_t = now_m
                    drop_n = int(dt_m * AUDIO_RATE)
                    if drop_n > 0 and audio_buf.size > 0:
                        audio_buf = audio_buf[min(drop_n, audio_buf.size):]
                ring_used = 0.0
                return

            encoder.set_mode(amode_now)
            encoder.set_pre_emphasis(vb_now)
            _refill_audio_buf(min_samples=16000)
            if audio_buf.size == 0:
                return

            now_a = time.perf_counter()
            dt_drain = max(0.0, now_a - last_ring_est_t)
            last_ring_est_t = now_a
            ring_used = max(0.0, ring_used - dt_drain * AUDIO_BYTES_PER_SEC)

            if retro_now:
                # Snappy 32 ms 2-note C64/NES arpeggio updates
                if force or (now_a - last_retro_send) >= 0.032:
                    last_retro_send = now_a
                    win_sz = min(audio_buf.size, int(AUDIO_RATE * 0.035))
                    seg = audio_buf[:win_sz]
                    audio_buf = audio_buf[win_sz:]
                    freq = retro_ext.extract(seg, AUDIO_RATE)
                    if self.streamer.connected:
                        self.streamer.send_retro_tone(freq, 42 if freq else 0)
            else:
                if self.streamer.connected and (force or (now_a - last_telem_time) >= 0.020):
                    last_telem_time = now_a
                    try:
                        hw_ring, _, _ = self.streamer.read_telemetry()
                        ring_used = float(hw_ring)
                        self.telemetry_samples += 1
                        if hw_ring < self.min_ring_observed:
                            self.min_ring_observed = hw_ring
                    except Exception:
                        pass
                if force or ring_used < 195.0:
                    free_est = int(max(0.0, 222.0 - ring_used)) if self.streamer.connected else 72
                    want_bytes = (min(72, free_est) // 3) * 3
                    want_samples = want_bytes * 8
                    if want_bytes >= 3 and audio_buf.size >= want_samples:
                        seg = audio_buf[:want_samples]
                        audio_buf = audio_buf[want_samples:]
                        if self.streamer.connected:
                            pdm = encoder.encode(seg)
                            pk = self.streamer.send_pdm_bytes(pdm)
                            bytes_window += pk * 3
                            ring_used = min(255.0, ring_used + len(pdm))
                        else:
                            ring_used = min(255.0, ring_used + want_bytes)

        def _precharge_audio() -> None:
            if a_stream is None or not self.streamer.connected:
                return
            with self._lock:
                if self._mute_buzzer or self._retro_mode:
                    return
            _refill_audio_buf(min_samples=20000)
            for _ in range(4):
                _service_audio(force=True)
                if ring_used >= 180.0:
                    break

        def _wait_until(target_wall: float) -> None:
            while True:
                with self._lock:
                    if self._stop_flag or self._paused or self._pending_seek is not None:
                        return
                rem = target_wall - time.perf_counter()
                if rem <= 0.0:
                    return
                try:
                    _service_audio(force=False)
                except Exception:
                    return
                if rem > 0.003:
                    time.sleep(0.003)

        def _do_seek(target_sec: float) -> None:
            nonlocal v_iter, a_iter, a_eof, cur_pts, wall_start, audio_buf, first_frame, ring_used
            target_ts = int(target_sec * av.time_base)
            if v_container and v_stream:
                v_container.seek(target_ts, any_frame=False, backward=True)
                v_iter = v_container.decode(v_stream)
            if a_container and a_stream:
                a_container.seek(target_ts, any_frame=False, backward=True)
                a_iter = a_container.decode(a_stream)
                a_eof = False
            audio_chunks.clear()
            audio_buf = np.zeros(0, dtype=np.float32)
            encoder.reset()
            retro_ext.reset()
            dither_eng.reset()
            ring_used = 0.0
            cur_pts = target_sec
            wall_start = time.perf_counter() - target_sec
            first_frame = True
            if self.streamer.connected:
                try:
                    self.streamer.send_mute()
                except Exception:
                    pass
            _precharge_audio()

        with self._lock:
            ps = self._pending_seek
            self._pending_seek = None
        if ps and ps > 0.0:
            _do_seek(ps)
        else:
            _precharge_audio()

        self.status_changed.emit(
            f"Playing {'Video+Audio' if (v_stream and a_stream) else ('Video' if v_stream else 'Audio Visualizer')}"
        )

        try:
            wall_start = time.perf_counter() - cur_pts
            while True:
                with self._lock:
                    if self._stop_flag:
                        break
                    paused = self._paused
                    retro = self._retro_mode
                    muted = self._mute_buzzer
                    dmode = self._dither_mode
                    aflick = self._anti_flicker
                    bright = self._brightness
                    contr = self._contrast
                    clahe = self._auto_clahe
                    amode = self._audio_mode
                    seek_req = self._pending_seek
                    self._pending_seek = None

                if seek_req is not None:
                    _do_seek(seek_req)
                    continue

                if paused:
                    encoder.reset()
                    retro_ext.reset()
                    if self.streamer.connected:
                        try:
                            self.streamer.send_mute()
                        except Exception:
                            pass
                    pause_t0 = time.perf_counter()
                    time.sleep(0.03)
                    wall_start += time.perf_counter() - pause_t0
                    continue

                if muted != prev_muted:
                    prev_muted = muted
                    encoder.reset()
                    retro_ext.reset()
                    ring_used = 0.0
                    if self.streamer.connected:
                        try:
                            self.streamer.send_mute()
                        except Exception:
                            pass
                    if not muted:
                        _precharge_audio()

                if retro != prev_retro:
                    prev_retro = retro
                    encoder.reset()
                    retro_ext.reset()
                    ring_used = 0.0
                    if self.streamer.connected:
                        try:
                            self.streamer.send_mute()
                        except Exception:
                            pass
                    if not muted and not retro:
                        _precharge_audio()

                fb: Optional[bytes] = None
                if v_iter is not None:
                    try:
                        frame = next(v_iter)
                    except StopIteration:
                        break
                    if frame.time is not None:
                        cur_pts = float(frame.time)
                    target_wall = wall_start + cur_pts
                    now = time.perf_counter()
                    lag = now - target_wall
                    if lag > 0.12 and not first_frame:
                        _service_audio(force=False)
                        continue
                    if lag > -0.001:
                        _service_audio(force=False)
                    else:
                        _wait_until(target_wall)
                    gray = dither_eng.preprocess(
                        frame.to_image(),
                        brightness=bright,
                        contrast=contr,
                        auto_clahe=clahe,
                        sharpen=False,
                    )
                    fb = dither_eng.dither(gray, mode=dmode, anti_flicker=aflick)
                else:
                    _service_audio(force=False)
                    if a_eof and audio_buf.size < 24:
                        break
                    cur_pts = time.perf_counter() - wall_start
                    if (time.perf_counter() - last_ui_time) >= 0.05:
                        gray = _render_audio_visualizer(recent_vis, track_title, cur_pts, self._duration, retro, amode, muted)
                        fb = dither_frame_1bit(gray, ordered=True)
                    else:
                        time.sleep(0.003)

                if fb is not None:
                    if self.streamer.connected:
                        try:
                            pk = self.streamer.send_frame(
                                fb,
                                force_full=first_frame,
                                interleave_cb=(None if muted else _service_audio),
                                interleave_every=14,
                            )
                            bytes_window += pk * 3
                        except Exception as exc:
                            self.error_occurred.emit(f"USB stream error: {exc}")
                            break
                    first_frame = False
                    frames_sent += 1
                    self.frame_ready.emit(fb)

                now = time.perf_counter()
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
                    if muted:
                        mode_txt = "MUTED (MAX FPS)"
                    elif retro:
                        mode_txt = "8-BIT ARP"
                    elif amode == "pdm":
                        mode_txt = "31.5k PDM"
                    else:
                        mode_txt = "CLEAR 1-BIT"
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
            if v_container:
                v_container.close()
            if a_container:
                a_container.close()
            self.finished_playback.emit()


class RvpcMediaPlayer(QMainWindow):
    """Main desktop GUI window for Olimex RVPC Media Player."""

    def __init__(self) -> None:
        super().__init__()
        self.setWindowTitle("RVPC Media Player — WCH-LinkE Real-Time A/V Streamer")
        self.resize(900, 680)
        self.setStyleSheet(DARK_QSS)

        self.streamer = WchLinkStreamer()
        self.worker: Optional[MediaStreamWorker] = None
        self._media_path: Optional[str] = None
        self._duration = 0.0
        self._seeking_drag = False
        self._retro_enabled = False
        self._mute_buzzer = False
        self._audio_mode = "clear1bit"
        self._dither_mode = "bayer"

        self._build_ui()
        self._draw_idle_preview()

    def _build_ui(self) -> None:
        root = QWidget()
        self.setCentralWidget(root)
        main = QVBoxLayout(root)
        main.setContentsMargins(18, 14, 18, 14)
        main.setSpacing(10)

        hdr = QHBoxLayout()
        title_box = QVBoxLayout()
        lbl_title = QLabel("RVPC Media Player")
        lbl_title.setObjectName("title")
        lbl_sub = QLabel(
            "128×64 VGA  •  Temporal Hysteresis / FRC Gray  •  Clear 1-Bit + Voice Boost  •  2-Note Retro 8-Bit"
        )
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

        screen_panel = QFrame()
        screen_panel.setObjectName("panel")
        sp_lay = QVBoxLayout(screen_panel)
        sp_lay.setContentsMargins(16, 14, 16, 12)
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

        # Row 1: Primary Playback & Mode Controls
        ctrl_panel = QFrame()
        ctrl_panel.setObjectName("panel")
        cp_vbox = QVBoxLayout(ctrl_panel)
        cp_vbox.setContentsMargins(12, 9, 12, 9)
        cp_vbox.setSpacing(8)

        c_lay = QHBoxLayout()
        c_lay.setSpacing(7)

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
        self.cmb_audio.addItems(["Clear 1-Bit", "31.5k PDM"])
        self.cmb_audio.setToolTip(
            "Clear 1-Bit: zero carrier hiss on piezo buzzer (loudest & cleanest). "
            "31.5k PDM: softer continuous 1st-order Sigma-Delta."
        )
        self.cmb_audio.currentIndexChanged.connect(self._on_audio_mode_changed)
        c_lay.addWidget(self.cmb_audio)

        lbl_dith = QLabel("Dither:")
        lbl_dith.setObjectName("subtitle")
        c_lay.addWidget(lbl_dith)
        self.cmb_dither = QComboBox()
        self.cmb_dither.addItems(["Bayer 4×4", "Floyd-Steinberg", "Temporal FRC"])
        self.cmb_dither.setToolTip(
            "Bayer 4×4: sharpest + supports Anti-Flicker. "
            "Floyd-Steinberg: best photo detail. "
            "Temporal FRC: virtual grayscale via shifting phases."
        )
        self.cmb_dither.currentIndexChanged.connect(self._on_dither_changed)
        c_lay.addWidget(self.cmb_dither)

        self.btn_mute = QPushButton("Mute Buzzer")
        self.btn_mute.setObjectName("btnMute")
        self.btn_mute.setCheckable(True)
        self.btn_mute.setToolTip("Stops buzzer audio and dedicates 100% USB bandwidth to video (Max FPS).")
        self.btn_mute.toggled.connect(self._on_mute_toggled)
        c_lay.addWidget(self.btn_mute)

        self.btn_retro = QPushButton("Retro 8-Bit")
        self.btn_retro.setObjectName("btnRetro")
        self.btn_retro.setCheckable(True)
        self.btn_retro.setToolTip(
            "Keeps 128×64 video identical; plays median-smoothed 2-note C64/NES arpeggios!"
        )
        self.btn_retro.toggled.connect(self._on_retro_toggled)
        c_lay.addWidget(self.btn_retro)
        cp_vbox.addLayout(c_lay)

        # Row 2: Live Video/Audio Tuning Strip
        t_lay = QHBoxLayout()
        t_lay.setSpacing(10)

        lbl_b = QLabel("Bright:")
        lbl_b.setObjectName("subtitle")
        t_lay.addWidget(lbl_b)
        self.sld_bright = QSlider(Qt.Horizontal)
        self.sld_bright.setRange(-50, 50)
        self.sld_bright.setValue(0)
        self.sld_bright.setFixedWidth(100)
        self.sld_bright.valueChanged.connect(self._on_bright_changed)
        t_lay.addWidget(self.sld_bright)

        lbl_c = QLabel("Contrast:")
        lbl_c.setObjectName("subtitle")
        t_lay.addWidget(lbl_c)
        self.sld_contrast = QSlider(Qt.Horizontal)
        self.sld_contrast.setRange(50, 200)
        self.sld_contrast.setValue(118)
        self.sld_contrast.setFixedWidth(100)
        self.sld_contrast.valueChanged.connect(self._on_contrast_changed)
        t_lay.addWidget(self.sld_contrast)

        self.chk_clahe = QCheckBox("Auto-CLAHE")
        self.chk_clahe.setToolTip("Adaptive local contrast boost — makes dark videos pop in 1-bit monochrome.")
        self.chk_clahe.toggled.connect(self._on_clahe_toggled)
        t_lay.addWidget(self.chk_clahe)

        self.chk_antiflicker = QCheckBox("Anti-Flicker")
        self.chk_antiflicker.setChecked(True)
        self.chk_antiflicker.setToolTip("Temporal hysteresis stops pixel shimmer and boosts FPS by 30-50%.")
        self.chk_antiflicker.toggled.connect(self._on_antiflicker_toggled)
        t_lay.addWidget(self.chk_antiflicker)

        self.chk_voice = QCheckBox("Voice Boost")
        self.chk_voice.setChecked(True)
        self.chk_voice.setToolTip("Pre-emphasis boosts 1-3 kHz vocal band for clearer speech.")
        self.chk_voice.toggled.connect(self._on_voice_toggled)
        t_lay.addWidget(self.chk_voice)

        t_lay.addStretch(1)

        self.btn_reset_fx = QPushButton("Reset FX")
        self.btn_reset_fx.setStyleSheet("padding: 3px 10px; font-size: 11px;")
        self.btn_reset_fx.clicked.connect(self._reset_fx)
        t_lay.addWidget(self.btn_reset_fx)
        cp_vbox.addLayout(t_lay)

        main.addWidget(ctrl_panel)

        stat_row = QHBoxLayout()
        self.lbl_status = QLabel("Disconnected (Preview Ready)")
        self.lbl_status.setObjectName("statBadge")
        self.lbl_stats = QLabel(" 0.0 FPS  |   0.0 KB/s  |  BUF   0%  |  CLEAR 1-BIT")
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
        w.set_mute_buzzer(self._mute_buzzer)
        w.set_audio_mode(self._audio_mode)
        w.set_voice_boost(self.chk_voice.isChecked())
        w.set_dither_mode(self._dither_mode)
        w.set_anti_flicker(self.chk_antiflicker.isChecked())
        w.set_brightness(self.sld_bright.value())
        w.set_contrast(self.sld_contrast.value() / 100.0)
        w.set_auto_clahe(self.chk_clahe.isChecked())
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

    def _on_audio_mode_changed(self, idx: int) -> None:
        self._audio_mode = "pdm" if idx == 1 else "clear1bit"
        if self.worker is not None:
            self.worker.set_audio_mode(self._audio_mode)

    def _on_dither_changed(self, idx: int) -> None:
        self._dither_mode = ("bayer", "floyd", "frc")[min(2, max(0, idx))]
        if self.worker is not None:
            self.worker.set_dither_mode(self._dither_mode)

    def _on_mute_toggled(self, checked: bool) -> None:
        self._mute_buzzer = checked
        self.btn_mute.setText("Muted (Max FPS)" if checked else "Mute Buzzer")
        if self.worker is not None:
            self.worker.set_mute_buzzer(checked)

    def _on_retro_toggled(self, checked: bool) -> None:
        self._retro_enabled = checked
        self.btn_retro.setText("Retro 8-Bit: ON" if checked else "Retro 8-Bit")
        if self.worker is not None:
            self.worker.set_retro_mode(checked)

    def _on_bright_changed(self, val: int) -> None:
        if self.worker is not None:
            self.worker.set_brightness(val)

    def _on_contrast_changed(self, val: int) -> None:
        if self.worker is not None:
            self.worker.set_contrast(val / 100.0)

    def _on_clahe_toggled(self, checked: bool) -> None:
        if self.worker is not None:
            self.worker.set_auto_clahe(checked)

    def _on_antiflicker_toggled(self, checked: bool) -> None:
        if self.worker is not None:
            self.worker.set_anti_flicker(checked)

    def _on_voice_toggled(self, checked: bool) -> None:
        if self.worker is not None:
            self.worker.set_voice_boost(checked)

    def _reset_fx(self) -> None:
        self.sld_bright.setValue(0)
        self.sld_contrast.setValue(118)
        self.chk_clahe.setChecked(False)
        self.chk_antiflicker.setChecked(True)
        self.chk_voice.setChecked(True)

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
