"""
wch_link_stream.py - Non-halting WCH-LinkE USB bulk streamer for CH32V003 DMDATA0/DMDATA1.

Streams 128x64 1-bit delta-compressed video frames and either:
  - HQ 1-bit Sigma-Delta PDM audio (15.738 kHz or 31.475 kHz), OR
  - Retro 8-bit square-wave tone commands (pitch-extracted beep/boop chiptune)
directly into a running Olimex RVPC without halting the CPU or disrupting VGA sync.

Uses libusb-1.0 via ctypes (auto-locates bundled DLL in RVPC-IDE or system library).
License: MIT
"""

from __future__ import annotations

import ctypes
import ctypes.util
import os
import shutil
import time
from pathlib import Path
from typing import Callable, Optional, Tuple

WCH_VID = 0x1A86
WCH_PID = 0x8010
EP_OUT = 0x01
EP_IN = 0x81

DM_DATA0 = 0x04
DM_DATA1 = 0x05

# Protocol commands (bit 30 = 1, bits 29..26 = cmd)
CMD_NOP        = 0
CMD_SEEK_FB    = 1
CMD_AUDIO_PCM  = 2
CMD_AUDIO_PDM  = 2  # alias for backwards compatibility
CMD_RETRO_TONE = 3
CMD_AUDIO_MUTE = 4
CMD_CLEAR_FB   = 5
CMD_SKIP_FB    = 6


def _find_libusb() -> str:
    """Locate libusb-1.0 shared library on Windows or Linux."""
    candidates = []
    # Check relative RVPC-IDE repo next to RVPC-Projects
    here = Path(__file__).resolve()
    for parent in list(here.parents)[:6]:
        candidates.append(parent / "RVPC-IDE" / "GUI-IDE" / "Src" / "tools" / "minichlink" / "libusb-1.0.dll")
        candidates.append(parent / "GUI-IDE" / "Src" / "tools" / "minichlink" / "libusb-1.0.dll")
    # PlatformIO bundled WCH / minichlink libusb-1.0.dll (works standalone without RVPC-IDE)
    pio_pkg = Path.home() / ".platformio" / "packages"
    candidates.append(pio_pkg / "tool-openocd-riscv-wch" / "bin" / "libusb-1.0.dll")
    candidates.append(pio_pkg / "tool-minichlink" / "libusb-1.0.dll")
    # Explicit common Windows path fallback
    candidates.append(Path(r"D:\01_Dosyalarim\Projeler\Diger\RVPC-IDE\GUI-IDE\Src\tools\minichlink\libusb-1.0.dll"))
    candidates.append(Path(r"C:\Windows\System32\libusb-1.0.dll"))

    for c in candidates:
        if c.is_file():
            return str(c)

    found = ctypes.util.find_library("usb-1.0")
    if found:
        return found
    for name in ("libusb-1.0.so.0", "libusb-1.0.so", "libusb-1.0.dylib", "libusb-1.0.dll"):
        p = shutil.which(name)
        if p:
            return p
    raise FileNotFoundError(
        "libusb-1.0 library not found. Install libusb or ensure RVPC-IDE's libusb-1.0.dll is available."
    )


class WchLinkStreamer:
    """Non-halting DMDATA0/DMDATA1 mailbox client over WCH-LinkE USB bulk endpoints."""

    def __init__(self, libusb_path: Optional[str] = None, timeout_ms: int = 200) -> None:
        self._lib_path = libusb_path or _find_libusb()
        self._lib = ctypes.CDLL(self._lib_path)
        self._setup_signatures()
        self._ctx = ctypes.c_void_p()
        self._devh = ctypes.c_void_p()
        self._timeout_ms = int(timeout_ms)
        self._toggle = 0
        self._target_mode: Optional[str] = None  # "video" or "audio"
        self._audio_submode: Optional[int] = None
        self._tx_buf = (ctypes.c_ubyte * 16)()
        self._rx_buf = (ctypes.c_ubyte * 64)()
        self._xfer = ctypes.c_int(0)
        self.tx_packets = 0
        self.tx_bytes = 0
        self._prev_fb: Optional[bytearray] = None

    def _setup_signatures(self) -> None:
        L = self._lib
        L.libusb_init.argtypes = [ctypes.POINTER(ctypes.c_void_p)]
        L.libusb_init.restype = ctypes.c_int
        L.libusb_exit.argtypes = [ctypes.c_void_p]
        L.libusb_exit.restype = None
        L.libusb_open_device_with_vid_pid.argtypes = [
            ctypes.c_void_p, ctypes.c_uint16, ctypes.c_uint16
        ]
        L.libusb_open_device_with_vid_pid.restype = ctypes.c_void_p
        L.libusb_close.argtypes = [ctypes.c_void_p]
        L.libusb_close.restype = None
        L.libusb_claim_interface.argtypes = [ctypes.c_void_p, ctypes.c_int]
        L.libusb_claim_interface.restype = ctypes.c_int
        L.libusb_release_interface.argtypes = [ctypes.c_void_p, ctypes.c_int]
        L.libusb_release_interface.restype = ctypes.c_int
        L.libusb_bulk_transfer.argtypes = [
            ctypes.c_void_p,
            ctypes.c_ubyte,
            ctypes.POINTER(ctypes.c_ubyte),
            ctypes.c_int,
            ctypes.POINTER(ctypes.c_int),
            ctypes.c_uint,
        ]
        L.libusb_bulk_transfer.restype = ctypes.c_int

    @property
    def connected(self) -> bool:
        return bool(self._devh.value)

    def connect(self) -> Tuple[int, int]:
        """Open WCH-LinkE (1A86:8010) and attach NON-HALTINGLY so VGA keeps running.

        Returns initial DMDATA1 telemetry tuple (ring_used, rx_count).
        """
        if self.connected:
            self.disconnect()

        rc = self._lib.libusb_init(ctypes.byref(self._ctx))
        if rc != 0:
            raise RuntimeError(f"libusb_init failed (code {rc})")

        devh = self._lib.libusb_open_device_with_vid_pid(self._ctx, WCH_VID, WCH_PID)
        if not devh:
            self._lib.libusb_exit(self._ctx)
            self._ctx = ctypes.c_void_p()
            raise RuntimeError(
                "WCH-LinkE (1A86:8010) not found. Make sure it is plugged in, "
                "in RISC-V mode, and not busy with another tool."
            )
        self._devh = ctypes.c_void_p(devh)

        rc = self._lib.libusb_claim_interface(self._devh, 0)
        if rc != 0:
            self.disconnect()
            raise RuntimeError(f"Cannot claim WCH-LinkE USB interface 0 (code {rc}). Close wlink/RVPC-IDE.")

        # Attach to WCH-LinkE (SWIO) & resume CH32V003 cleanly without halting VGA
        self._usb_cmd(b"\x81\x0d\x01\x01")
        self._usb_cmd(b"\x81\x0c\x02\x09\x01")
        resp = self._usb_cmd(b"\x81\x0d\x01\x02")
        if len(resp) >= 4 and resp[0] == 0x81 and resp[1] == 0x55:
            self.disconnect()
            raise RuntimeError("WCH-LinkE connected, but no CH32V003 RVPC target responded on SWIO/PGM.")

        # Enable debug module & ensure core is running (resumereq=1, dmactive=1)
        self.dm_write(0x10, 0x00000001)
        self.dm_write(0x10, 0x40000001)
        time.sleep(0.03)

        # Read DMDATA0 once to synchronize our toggle bit with firmware's current state
        d0 = self.dm_read(DM_DATA0)
        self._toggle = (d0 >> 31) & 1
        self._target_mode = None
        self._audio_submode = None
        self._prev_fb = None
        self.tx_packets = 0
        self.tx_bytes = 0

        # Wake firmware out of waiting screen cleanly (first packet triggers 1024B clear)
        self.send_cmd(CMD_NOP, 0)
        time.sleep(0.03)
        d1 = self.dm_read(DM_DATA1)
        return (d1 >> 24) & 0xFF, d1 & 0xFFFF

    def disconnect(self) -> None:
        if self._devh.value:
            try:
                self.send_mute()
            except Exception:
                pass
            try:
                self._lib.libusb_release_interface(self._devh, 0)
            except Exception:
                pass
            try:
                self._lib.libusb_close(self._devh)
            except Exception:
                pass
            self._devh = ctypes.c_void_p()
        if self._ctx.value:
            try:
                self._lib.libusb_exit(self._ctx)
            except Exception:
                pass
            self._ctx = ctypes.c_void_p()
        self._target_mode = None
        self._audio_submode = None

    def _usb_cmd(self, payload: bytes) -> bytes:
        n = len(payload)
        for i in range(n):
            self._tx_buf[i] = payload[i]
        rc = self._lib.libusb_bulk_transfer(
            self._devh, EP_OUT, self._tx_buf, n, ctypes.byref(self._xfer), self._timeout_ms
        )
        if rc != 0:
            raise IOError(f"WCH-LinkE USB OUT failed ({rc})")
        rc = self._lib.libusb_bulk_transfer(
            self._devh, EP_IN, self._rx_buf, 64, ctypes.byref(self._xfer), self._timeout_ms
        )
        if rc != 0:
            raise IOError(f"WCH-LinkE USB IN failed ({rc})")
        return bytes(self._rx_buf[: self._xfer.value])

    def dm_write(self, reg: int, val: int) -> None:
        val &= 0xFFFFFFFF
        self._tx_buf[0] = 0x81
        self._tx_buf[1] = 0x08
        self._tx_buf[2] = 0x06
        self._tx_buf[3] = reg & 0x7F
        self._tx_buf[4] = (val >> 24) & 0xFF
        self._tx_buf[5] = (val >> 16) & 0xFF
        self._tx_buf[6] = (val >> 8) & 0xFF
        self._tx_buf[7] = val & 0xFF
        self._tx_buf[8] = 0x02  # op 2 = write
        rc = self._lib.libusb_bulk_transfer(
            self._devh, EP_OUT, self._tx_buf, 9, ctypes.byref(self._xfer), self._timeout_ms
        )
        if rc != 0:
            raise IOError(f"DM write OUT failed ({rc})")
        rc = self._lib.libusb_bulk_transfer(
            self._devh, EP_IN, self._rx_buf, 64, ctypes.byref(self._xfer), self._timeout_ms
        )
        if rc != 0:
            raise IOError(f"DM write IN failed ({rc})")

    def dm_read(self, reg: int) -> int:
        self._tx_buf[0] = 0x81
        self._tx_buf[1] = 0x08
        self._tx_buf[2] = 0x06
        self._tx_buf[3] = reg & 0x7F
        self._tx_buf[4] = 0
        self._tx_buf[5] = 0
        self._tx_buf[6] = 0
        self._tx_buf[7] = 0
        self._tx_buf[8] = 0x01  # op 1 = read
        rc = self._lib.libusb_bulk_transfer(
            self._devh, EP_OUT, self._tx_buf, 9, ctypes.byref(self._xfer), self._timeout_ms
        )
        if rc != 0:
            raise IOError(f"DM read OUT failed ({rc})")
        rc = self._lib.libusb_bulk_transfer(
            self._devh, EP_IN, self._rx_buf, 64, ctypes.byref(self._xfer), self._timeout_ms
        )
        if rc != 0 or self._xfer.value < 8:
            raise IOError(f"DM read IN failed (rc={rc}, len={self._xfer.value})")
        r = self._rx_buf
        return (r[4] << 24) | (r[5] << 16) | (r[6] << 8) | r[7]

    def _send_word(self, word_no_toggle: int) -> None:
        self._toggle ^= 1
        word = ((self._toggle & 1) << 31) | (word_no_toggle & 0x7FFFFFFF)
        self.dm_write(DM_DATA0, word)
        self.tx_packets += 1
        self.tx_bytes += 3

    def send_cmd(self, cmd: int, arg: int = 0) -> None:
        self._send_word(0x40000000 | ((cmd & 0x0F) << 26) | (arg & 0x03FFFFFF))

    def send_mute(self) -> None:
        self._audio_submode = None
        self.send_cmd(CMD_AUDIO_MUTE, 0)

    def send_clear(self, fill_byte: int = 0x00) -> None:
        self.send_cmd(CMD_CLEAR_FB, fill_byte & 0xFF)
        time.sleep(0.015)  # allow CH32V003 to complete 1024-byte clear loop
        self._target_mode = "video"
        self._prev_fb = bytearray([fill_byte & 0xFF] * 1024)

    def send_retro_tone(self, freq_hz: int, dur_ms: int) -> None:
        f = max(0, min(8191, int(freq_hz)))
        d = max(0, min(8191, int(dur_ms)))
        self.send_cmd(CMD_RETRO_TONE, (d << 13) | f)

    def send_pcm6_samples(self, samples_u8, rate_div: int = 4, loud_sdm: bool = False) -> int:
        """Send 6-bit unsigned PCM samples (0..63), 4 samples per 24-bit USB packet.

        loud_sdm=False -> Clean 31.475 kHz ultrasonic hardware PWM
        loud_sdm=True  -> Loud 31.475 kHz continuous gated Sigma-Delta (full 5Vpp)
        Returns number of USB packets sent.
        """
        n = (len(samples_u8) // 4) * 4
        if n <= 0:
            return 0
        arg = max(1, min(15, int(rate_div))) | (0x10 if loud_sdm else 0)
        if self._target_mode != "audio" or self._audio_submode != arg:
            self.send_cmd(CMD_AUDIO_PCM, arg)
            self._target_mode = "audio"
            self._audio_submode = arg
        sent = 0
        for i in range(0, n, 4):
            s0 = int(samples_u8[i]) & 0x3F
            s1 = int(samples_u8[i + 1]) & 0x3F
            s2 = int(samples_u8[i + 2]) & 0x3F
            s3 = int(samples_u8[i + 3]) & 0x3F
            self._send_word(s0 | (s1 << 6) | (s2 << 12) | (s3 << 18))
            sent += 1
        return sent

    def send_pdm_bytes(self, data: bytes, rate_div: int = 2) -> int:
        """Legacy helper: sends raw bytes packed 3/pkt under CMD_AUDIO_PCM."""
        if not data:
            return 0
        if self._target_mode != "audio":
            self.send_cmd(CMD_AUDIO_PCM, rate_div & 0x0F)
            self._target_mode = "audio"
        n = len(data)
        sent = 0
        i = 0
        while i < n:
            b0 = data[i]
            b1 = data[i + 1] if i + 1 < n else 0
            b2 = data[i + 2] if i + 2 < n else 0
            self._send_word(b0 | (b1 << 8) | (b2 << 16))
            i += 3
            sent += 1
        return sent

    def send_frame(
        self,
        fb1024: bytes,
        force_full: bool = False,
        interleave_cb: Optional[Callable[[], None]] = None,
        interleave_every: int = 28,
    ) -> int:
        """Send a 1024-byte 128x64 1-bit framebuffer using sparse delta + 6-bit skip packing.

        If interleave_cb is supplied, invokes it every interleave_every USB packets
        and automatically re-seeks back into VIDEO mode if the callback sent audio.
        Returns number of USB packets sent.
        """
        if len(fb1024) != 1024:
            raise ValueError(f"Expected 1024-byte framebuffer, got {len(fb1024)}")

        def _maybe_interleave(pkt_count: int, next_idx: int) -> int:
            if interleave_cb is None or pkt_count == 0 or (pkt_count % interleave_every) != 0:
                return 0
            interleave_cb()
            if self._target_mode != "video":
                self.send_cmd(CMD_SEEK_FB, next_idx & 0x3FF)
                self._target_mode = "video"
                return 1
            return 0

        prev = self._prev_fb
        if force_full or prev is None:
            self.send_cmd(CMD_SEEK_FB, 0)
            self._target_mode = "video"
            pkts = 1
            for i in range(0, 1024, 3):
                b0 = fb1024[i]
                b1 = fb1024[i + 1] if i + 1 < 1024 else fb1024[0]
                b2 = fb1024[i + 2] if i + 2 < 1024 else fb1024[1]
                self._send_word(b0 | (b1 << 8) | (b2 << 16))
                pkts += 1
                pkts += _maybe_interleave(pkts, i + 3)
            self._prev_fb = bytearray(fb1024)
            return pkts

        self.send_cmd(CMD_SEEK_FB, 0)
        self._target_mode = "video"
        cur = 0
        pkts = 1

        i = 0
        while i < 1024:
            if fb1024[i] == prev[i]:
                i += 1
                continue
            gap = i - cur
            while gap > 63:
                self.send_cmd(CMD_SKIP_FB, gap)
                pkts += 1
                cur = i
                gap = 0
            b0 = fb1024[i]
            b1 = fb1024[i + 1] if i + 1 < 1024 else fb1024[(i + 1) & 1023]
            b2 = fb1024[i + 2] if i + 2 < 1024 else fb1024[(i + 2) & 1023]
            self._send_word(((gap & 0x3F) << 24) | b0 | (b1 << 8) | (b2 << 16))
            pkts += 1
            i += 3
            cur = i
            pkts += _maybe_interleave(pkts, cur)

        self._prev_fb = bytearray(fb1024)
        return pkts

    def read_telemetry(self) -> Tuple[int, int, int]:
        """Read DMDATA1 -> (audio_ring_used_bytes, audio_mode, rx_packet_count)."""
        d1 = self.dm_read(DM_DATA1)
        return (d1 >> 24) & 0xFF, (d1 >> 16) & 0xFF, d1 & 0xFFFF


def dither_frame_1bit(gray_128x64, ordered: bool = False) -> bytes:
    """Convert a 64x128 uint8 grayscale numpy array to 1024-byte 1-bit MSB-first framebuffer."""
    import numpy as np

    img = np.asarray(gray_128x64, dtype=np.float32)
    if ordered:
        # 4x4 Bayer ordered dithering (crisp, fast, zero temporal flicker)
        bayer = (np.array([
            [ 0,  8,  2, 10],
            [12,  4, 14,  6],
            [ 3, 11,  1,  9],
            [15,  7, 13,  5],
        ], dtype=np.float32) + 0.5) * (255.0 / 16.0)
        tile = np.tile(bayer, (16, 32))
        bits = (img > tile).astype(np.uint8)
    else:
        # Fast Floyd-Steinberg error diffusion (best static/photo detail)
        buf = img.copy()
        bits = np.zeros((64, 128), dtype=np.uint8)
        for y in range(64):
            row = buf[y]
            for x in range(128):
                old = row[x]
                new = 255.0 if old >= 128.0 else 0.0
                bits[y, x] = 1 if new > 0.0 else 0
                err = (old - new) * 0.0625  # /16
                if x + 1 < 128:
                    row[x + 1] += err * 7.0
                if y + 1 < 64:
                    nrow = buf[y + 1]
                    if x > 0:
                        nrow[x - 1] += err * 3.0
                    nrow[x] += err * 5.0
                    if x + 1 < 128:
                        nrow[x + 1] += err
    return np.packbits(bits, axis=1, bitorder="big").tobytes()


class AudioPcmEncoder:
    """Stateful 6-bit ultrasonic-PWM audio encoder (220 Hz HPF + AGC + noise gate).

    Outputs unsigned 6-bit integers (0..63) where 0 = gated silence (PC4 LOW, zero hiss)
    and 1..63 = active audio waveform centered at 32 for 31.475 kHz hardware-timed PWM.
    """

    def __init__(self, sample_rate: int = 7869, hpf_hz: float = 220.0) -> None:
        import math

        self.sample_rate = float(sample_rate)
        dt = 1.0 / self.sample_rate
        rc = 1.0 / (2.0 * math.pi * hpf_hz)
        self._hp_alpha = rc / (rc + dt)
        self._att = math.exp(-dt / 0.015)   # 15 ms attack
        self._rel = math.exp(-dt / 0.250)   # 250 ms release
        self.reset()

    def reset(self) -> None:
        self._prev_x = 0.0
        self._prev_y = 0.0
        self._env = 0.0

    def encode(self, samples_f32):
        """Process mono float32 PCM chunk -> list/array of uint8 values in 0..63."""
        import math
        import numpy as np

        x = np.asarray(samples_f32, dtype=np.float32)
        n = x.size
        if n == 0:
            return np.zeros(0, dtype=np.uint8)

        out = np.empty(n, dtype=np.uint8)
        alpha = self._hp_alpha
        att = self._att
        rel = self._rel
        px = self._prev_x
        py = self._prev_y
        env = self._env
        inv_tanh = 1.0 / math.tanh(1.35)

        for i in range(n):
            xi = float(x[i])
            # 1st-order ~220 Hz high-pass filter removes piezo-wasting sub-bass & DC
            yi = alpha * (py + xi - px)
            px = xi
            py = yi

            # Smooth RMS-like envelope follower
            ay = abs(yi)
            if ay > env:
                env = att * env + (1.0 - att) * ay
            else:
                env = rel * env + (1.0 - rel) * ay

            # Dead-silent noise gate (no carrier hiss during quiet gaps)
            if env < 0.006:
                out[i] = 0
                continue

            # Soft-knee AGC boosts faint voice/music up to 8x with tanh limiter
            gain = min(8.0, 0.42 / max(env, 0.02))
            shaped = math.tanh(yi * gain * 1.35) * inv_tanh
            v = int(round(32.0 + 31.0 * shaped))
            if v < 1:
                v = 1
            elif v > 63:
                v = 63
            out[i] = v

        self._prev_x = px
        self._prev_y = py
        self._env = env
        return out


def pcm_to_pdm_bytes(samples_f32, src_rate: int, pdm_rate: int = 15738) -> bytes:
    """Legacy helper kept for reference."""
    import numpy as np

    pcm = np.asarray(samples_f32, dtype=np.float32)
    if pcm.size == 0:
        return b""
    peak = float(np.max(np.abs(pcm)))
    if peak > 1e-4:
        pcm = np.clip(pcm / max(peak, 0.35), -0.95, 0.95)
    target_len = max(1, int(round(pcm.size * (pdm_rate / float(src_rate)))))
    if target_len != pcm.size:
        xs = np.linspace(0.0, float(pcm.size - 1), target_len, dtype=np.float32)
        pcm = np.interp(xs, np.arange(pcm.size, dtype=np.float32), pcm)

    # First-order Sigma-Delta modulator -> 1-bit stream in [0, 1]
    u = 0.5 * (pcm + 1.0)
    out = np.empty(target_len, dtype=np.uint8)
    acc = 0.0
    for i in range(target_len):
        acc += float(u[i])
        if acc >= 0.5:
            out[i] = 1
            acc -= 1.0
        else:
            out[i] = 0
    pad = (-target_len) % 8
    if pad:
        out = np.concatenate([out, np.zeros(pad, dtype=np.uint8)])
    return np.packbits(out, bitorder="big").tobytes()


def extract_retro_freq(samples_f32, src_rate: int) -> int:
    """Extract dominant pitch frequency (80..2200 Hz) for Retro 8-bit beep/boop mode."""
    import numpy as np

    x = np.asarray(samples_f32, dtype=np.float32)
    if x.size < 64:
        return 0
    rms = float(np.sqrt(np.mean(x * x)))
    if rms < 0.032:
        return 0
    win = x * np.hanning(x.size).astype(np.float32)
    spec = np.abs(np.fft.rfft(win))
    freqs = np.fft.rfftfreq(x.size, d=1.0 / float(src_rate))
    mask = (freqs >= 140.0) & (freqs <= 2200.0)
    if not np.any(mask):
        return 0
    sub_spec = spec[mask]
    sub_freq = freqs[mask]
    f0 = float(sub_freq[int(np.argmax(sub_spec))])
    # Quantize to classic chiptune semitone grid for authentic 8-bit beep/boop feel
    import math
    midi = round(69.0 + 12.0 * math.log2(max(f0, 55.0) / 440.0))
    midi = max(45, min(93, midi))
    return int(round(440.0 * (2.0 ** ((midi - 69.0) / 12.0))))
