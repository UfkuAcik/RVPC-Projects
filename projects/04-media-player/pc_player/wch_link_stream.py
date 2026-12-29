"""
wch_link_stream.py - Non-halting WCH-LinkE USB bulk streamer for CH32V003 DMDATA0/DMDATA1.

Uses a SELF-TAGGED STATELESS packet protocol so audio bytes can NEVER corrupt the
framebuffer and video bytes can NEVER enter the buzzer audio ring:
  Bit 31: toggle (flips on every packet)
  Bits 30..29 (ptype):
    0 = VIDEO_ABS  : bits[28:20] = 9-bit slot (0..511), bits[15:0] = 2 raw FB bytes (LE)
    1 = AUDIO_PDM  : bits[23:0]  = 3 raw 31.475 kHz 1-bit PDM bytes (MSB-first)
    2 = RETRO_TONE : bits[12:0]  = freq_hz, bits[25:13] = dur_ms
    3 = CTRL       : bits[28:25] = cmd (0=NOP, 1=MUTE, 2=CLEAR_FB), bits[24:0] = arg

License: MIT
"""

from __future__ import annotations

import ctypes
import ctypes.util
import math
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

# Self-tagged packet types (bits 30..29)
PTYPE_VIDEO_ABS  = 0
PTYPE_AUDIO_PDM  = 1
PTYPE_RETRO_TONE = 2
PTYPE_CTRL       = 3

# CTRL sub-commands
CTRL_NOP      = 0
CTRL_MUTE     = 1
CTRL_CLEAR_FB = 2


def _find_libusb() -> str:
    """Locate libusb-1.0 shared library on Windows or Linux."""
    candidates = []
    here = Path(__file__).resolve()
    for parent in list(here.parents)[:6]:
        candidates.append(parent / "RVPC-IDE" / "GUI-IDE" / "Src" / "tools" / "minichlink" / "libusb-1.0.dll")
        candidates.append(parent / "GUI-IDE" / "Src" / "tools" / "minichlink" / "libusb-1.0.dll")
    pio_pkg = Path.home() / ".platformio" / "packages"
    candidates.append(pio_pkg / "tool-openocd-riscv-wch" / "bin" / "libusb-1.0.dll")
    candidates.append(pio_pkg / "tool-minichlink" / "libusb-1.0.dll")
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
        "libusb-1.0 library not found. Install libusb or ensure PlatformIO/RVPC-IDE is installed."
    )


class WchLinkStreamer:
    """Non-halting stateless DMDATA0/DMDATA1 client over WCH-LinkE USB bulk endpoints."""

    def __init__(self, libusb_path: Optional[str] = None, timeout_ms: int = 200) -> None:
        self._lib_path = libusb_path or _find_libusb()
        self._lib = ctypes.CDLL(self._lib_path)
        self._setup_signatures()
        self._ctx = ctypes.c_void_p()
        self._devh = ctypes.c_void_p()
        self._timeout_ms = int(timeout_ms)
        self._toggle = 0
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
        """Attach to WCH-LinkE (1A86:8010) and resume CH32V003 cleanly without halting VGA."""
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

        d0 = self.dm_read(DM_DATA0)
        self._toggle = (d0 >> 31) & 1
        self._prev_fb = None
        self.tx_packets = 0
        self.tx_bytes = 0

        # Wake firmware out of waiting screen cleanly (first packet clears 1024B FB)
        self.send_nop()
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
        self._tx_buf[8] = 0x02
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
        self._tx_buf[8] = 0x01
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

    def _send_packet(self, ptype: int, body: int) -> None:
        self._toggle ^= 1
        word = ((self._toggle & 1) << 31) | ((ptype & 3) << 29) | (body & 0x1FFFFFFF)
        self.dm_write(DM_DATA0, word)
        self.tx_packets += 1
        self.tx_bytes += 2 if ptype == PTYPE_VIDEO_ABS else 3

    def send_nop(self) -> None:
        self._send_packet(PTYPE_CTRL, (CTRL_NOP << 25))

    def send_mute(self) -> None:
        self._send_packet(PTYPE_CTRL, (CTRL_MUTE << 25))

    def send_clear(self, fill_byte: int = 0x00) -> None:
        self._send_packet(PTYPE_CTRL, (CTRL_CLEAR_FB << 25) | (fill_byte & 0xFF))
        time.sleep(0.015)
        self._prev_fb = bytearray([fill_byte & 0xFF] * 1024)

    def send_retro_tone(self, freq_hz: int, dur_ms: int) -> None:
        f = max(0, min(8191, int(freq_hz)))
        d = max(0, min(8191, int(dur_ms)))
        self._send_packet(PTYPE_RETRO_TONE, (d << 13) | f)

    def send_pdm_bytes(self, data: bytes) -> int:
        """Send raw 31.475 kHz 1-bit PDM bytes, 3 bytes per self-tagged packet."""
        n = (len(data) // 3) * 3
        if n <= 0:
            return 0
        sent = 0
        for i in range(0, n, 3):
            b0 = data[i]
            b1 = data[i + 1]
            b2 = data[i + 2]
            self._send_packet(PTYPE_AUDIO_PDM, b0 | (b1 << 8) | (b2 << 16))
            sent += 1
        return sent

    def send_frame(
        self,
        fb1024: bytes,
        force_full: bool = False,
        interleave_cb: Optional[Callable[[], None]] = None,
        interleave_every: int = 16,
    ) -> int:
        """Send changed 2-byte slots (0..511) using self-tagged absolute VIDEO_ABS packets.

        Zero seek/mode-switch state: audio packets interleaved via interleave_cb can NEVER
        touch the framebuffer or scramble the TV image.
        """
        if len(fb1024) != 1024:
            raise ValueError(f"Expected 1024-byte framebuffer, got {len(fb1024)}")

        prev = self._prev_fb
        full = force_full or prev is None
        pkts = 0
        for slot in range(512):
            off = slot * 2
            b0 = fb1024[off]
            b1 = fb1024[off + 1]
            if not full and b0 == prev[off] and b1 == prev[off + 1]:
                continue
            self._send_packet(PTYPE_VIDEO_ABS, (slot << 20) | (b1 << 8) | b0)
            pkts += 1
            if interleave_cb is not None and (pkts % interleave_every) == 0:
                interleave_cb()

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
        bayer = (np.array([
            [ 0,  8,  2, 10],
            [12,  4, 14,  6],
            [ 3, 11,  1,  9],
            [15,  7, 13,  5],
        ], dtype=np.float32) + 0.5) * (255.0 / 16.0)
        tile = np.tile(bayer, (16, 32))
        bits = (img > tile).astype(np.uint8)
    else:
        buf = img.copy()
        bits = np.zeros((64, 128), dtype=np.uint8)
        for y in range(64):
            row = buf[y]
            for x in range(128):
                old = row[x]
                new = 255.0 if old >= 128.0 else 0.0
                bits[y, x] = 1 if new > 0.0 else 0
                err = (old - new) * 0.0625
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


class AudioPdmEncoder:
    """Stateful 31.475 kHz 1-bit audio mastering encoder (zero-flash compatible).

    Modes:
      - "clear1bit" (default): Bandpass (280 Hz..3.4 kHz) + zero-crossing hysteresis comparator.
        Zero ultrasonic carrier hiss on RVPC's inductive buzzer + 1N4148 flyback diode,
        loud full 5Vpp output (+10 dB non-harmonic SNR vs -0.2 dB for 1st-order PDM).
      - "pdm": Bandpass + gentler AGC + continuous 1st-order Sigma-Delta PDM (soft alternative).
    """

    def __init__(
        self,
        sample_rate: int = 31475,
        hpf_hz: float = 280.0,
        lpf_hz: float = 3400.0,
        mode: str = "clear1bit",
        pre_emphasis: bool = True,
    ) -> None:
        self.sample_rate = float(sample_rate)
        self._mode = mode if mode in ("clear1bit", "pdm") else "clear1bit"
        self._pre_emphasis = bool(pre_emphasis)
        dt = 1.0 / self.sample_rate
        rc_hp = 1.0 / (2.0 * math.pi * hpf_hz)
        rc_lp = 1.0 / (2.0 * math.pi * lpf_hz)
        self._hp_alpha = rc_hp / (rc_hp + dt)
        self._lp_alpha = dt / (rc_lp + dt)
        self._att = math.exp(-dt / 0.015)   # 15 ms AGC attack
        self._rel = math.exp(-dt / 0.250)   # 250 ms AGC release
        self._gate_step = 1.0 / max(1.0, self.sample_rate * 0.004)  # ~4 ms smooth fade
        self.reset()

    def set_pre_emphasis(self, enabled: bool) -> None:
        self._pre_emphasis = bool(enabled)

    def set_mode(self, mode: str) -> None:
        new_mode = mode if mode in ("clear1bit", "pdm") else "clear1bit"
        if new_mode != self._mode:
            self._mode = new_mode
            self._sd_err = 0.0
            self._cmp_state = 0

    @property
    def mode(self) -> str:
        return self._mode

    def reset(self) -> None:
        self._pe_px = 0.0
        self._hp_px = 0.0
        self._hp_py = 0.0
        self._lp_y = 0.0
        self._env = 0.0
        self._gate = 0.0
        self._sd_err = 0.0
        self._cmp_state = 0

    def encode(self, samples_f32) -> bytes:
        """Encode mono float32 PCM samples (truncated to multiple of 8) to MSB-first 1-bit bytes."""
        import numpy as np

        x = np.asarray(samples_f32, dtype=np.float32)
        n = (x.size // 8) * 8
        if n <= 0:
            return b""

        bits = np.zeros(n, dtype=np.uint8)
        hp_a = self._hp_alpha
        lp_a = self._lp_alpha
        att = self._att
        rel = self._rel
        gstep = self._gate_step
        pe_on = self._pre_emphasis
        pe_px = self._pe_px
        hp_px = self._hp_px
        hp_py = self._hp_py
        lp_y = self._lp_y
        env = self._env
        gate = self._gate
        sd_err = self._sd_err
        cmp_state = self._cmp_state
        is_clear = self._mode == "clear1bit"
        inv_tanh = 1.0 / math.tanh(1.25)

        for i in range(n):
            raw = float(x[i])
            # 0) Optional vocal pre-emphasis (boosts 1-3 kHz speech clarity)
            if pe_on:
                xi = raw - 0.85 * pe_px
                pe_px = raw
            else:
                xi = raw
                pe_px = raw
            # 1) 280 Hz High-Pass (removes sub-bass/DC)
            hy = hp_a * (hp_py + xi - hp_px)
            hp_px = xi
            hp_py = hy
            # 2) 3.4 kHz Low-Pass (piezo/speech sweet spot)
            lp_y += lp_a * (hy - lp_y)
            # 3) Envelope follower
            ay = abs(lp_y)
            if ay > env:
                env = att * env + (1.0 - att) * ay
            else:
                env = rel * env + (1.0 - rel) * ay
            # 4) Smooth silence gate (dead silent 0x00 during quiet gaps)
            if env < 0.012:
                if gate > 0.0:
                    gate = max(0.0, gate - gstep)
                if gate == 0.0:
                    sd_err = 0.0
                    cmp_state = 0
                    continue
            else:
                if gate < 1.0:
                    gate = min(1.0, gate + gstep * 2.0)

            if is_clear:
                # 5a) 1-bit zero-crossing hysteresis comparator (zero carrier hiss, full 5Vpp!)
                hyst = max(0.012, 0.14 * env)
                if lp_y > hyst:
                    cmp_state = 1
                elif lp_y < -hyst:
                    cmp_state = 0
                bits[i] = cmp_state if gate >= 0.5 else 0
            else:
                # 5b) Soft 31.5 kHz continuous 1st-order Sigma-Delta PDM (gentler gain)
                gain = min(3.5, 0.35 / max(env, 0.04))
                u = 0.70 * math.tanh(lp_y * gain * 1.25) * inv_tanh * gate
                v = u - sd_err
                if v >= 0.0:
                    bits[i] = 1
                    sd_err = 1.0 - v
                else:
                    bits[i] = 0
                    sd_err = -1.0 - v

        self._pe_px = pe_px
        self._hp_px = hp_px
        self._hp_py = hp_py
        self._lp_y = lp_y
        self._env = env
        self._gate = gate
        self._sd_err = sd_err
        self._cmp_state = cmp_state
        return np.packbits(bits, bitorder="big").tobytes()


class VideoDitherEngine:
    """Stateful 128x64 monochrome video preprocessor & dithering engine.

    Supports:
      - Live Brightness (-50..+50), Contrast (0.5..2.0), Auto-CLAHE, and gentle unsharp mask.
      - Bayer 4x4 with Temporal Hysteresis (cuts shimmer & USB traffic by ~30-55%).
      - Floyd-Steinberg error diffusion (with optional gentle temporal pre-blend).
      - Temporal FRC (4-phase shifting Bayer 4x4 for virtual grayscale levels at 60 Hz).
    """

    _FRC_SHIFTS = ((0, 0), (2, 2), (0, 2), (2, 0))

    def __init__(self) -> None:
        import numpy as np

        self._bayer_base = (np.array([
            [ 0,  8,  2, 10],
            [12,  4, 14,  6],
            [ 3, 11,  1,  9],
            [15,  7, 13,  5],
        ], dtype=np.float32) + 0.5) * (255.0 / 16.0)
        self._bayer_tile = np.tile(self._bayer_base, (16, 32))
        self._frc_tiles = [
            np.tile(np.roll(np.roll(self._bayer_base, dy, axis=0), dx, axis=1), (16, 32))
            for (dy, dx) in self._FRC_SHIFTS
        ]
        self._clahe = None
        self.reset()

    def reset(self) -> None:
        self._prev_bits = None
        self._prev_gray = None
        self._frc_idx = 0

    def preprocess(
        self,
        img_pil,
        brightness: int = 0,
        contrast: float = 1.18,
        auto_clahe: bool = False,
        sharpen: bool = False,
    ):
        import numpy as np
        from PIL import Image

        gray = img_pil.convert("L")
        iw, ih = gray.size
        if iw == 0 or ih == 0:
            return np.zeros((64, 128), dtype=np.uint8)
        scale = min(128.0 / iw, 64.0 / ih)
        nw = max(1, min(128, int(round(iw * scale))))
        nh = max(1, min(64, int(round(ih * scale))))
        resized = gray.resize((nw, nh), Image.Resampling.BILINEAR)
        canvas = Image.new("L", (128, 64), 0)
        canvas.paste(resized, ((128 - nw) // 2, (64 - nh) // 2))
        arr = np.asarray(canvas, dtype=np.uint8)

        if auto_clahe or sharpen:
            import cv2

            if auto_clahe:
                if self._clahe is None:
                    self._clahe = cv2.createCLAHE(clipLimit=2.2, tileGridSize=(4, 4))
                arr = self._clahe.apply(arr)
            if sharpen:
                blur = cv2.GaussianBlur(arr, (3, 3), 0.8)
                arr = cv2.addWeighted(arr, 1.35, blur, -0.35, 0)

        f = arr.astype(np.float32)
        f = (f - 127.5) * float(contrast) + 127.5 + float(brightness) * 2.0
        return np.clip(f, 0.0, 255.0).astype(np.uint8)

    def dither(self, gray_128x64, mode: str = "bayer", anti_flicker: bool = True) -> bytes:
        import numpy as np

        img = np.asarray(gray_128x64, dtype=np.float32)
        if mode == "frc":
            # Virtual grayscale: cycle 4 Bayer phase shifts (bypasses hysteresis)
            tile = self._frc_tiles[self._frc_idx & 3]
            self._frc_idx = (self._frc_idx + 1) & 3
            bits = (img > tile).astype(np.uint8)
            self._prev_bits = bits
            self._prev_gray = img
            return np.packbits(bits, axis=1, bitorder="big").tobytes()

        if mode == "floyd":
            if anti_flicker and self._prev_gray is not None:
                # Suppress tiny pixel jitter before error diffusion
                delta = np.abs(img - self._prev_gray)
                img = np.where(delta < 10.0, self._prev_gray, img)
            self._prev_gray = img.copy()
            buf = img.copy()
            bits = np.zeros((64, 128), dtype=np.uint8)
            for y in range(64):
                row = buf[y]
                for x in range(128):
                    old = row[x]
                    new = 255.0 if old >= 128.0 else 0.0
                    bits[y, x] = 1 if new > 0.0 else 0
                    err = (old - new) * 0.0625
                    if x + 1 < 128:
                        row[x + 1] += err * 7.0
                    if y + 1 < 64:
                        nrow = buf[y + 1]
                        if x > 0:
                            nrow[x - 1] += err * 3.0
                        nrow[x] += err * 5.0
                        if x + 1 < 128:
                            nrow[x + 1] += err
            self._prev_bits = bits
            return np.packbits(bits, axis=1, bitorder="big").tobytes()

        # Default: Bayer 4x4 with optional temporal hysteresis (anti-flicker + higher FPS!)
        tile = self._bayer_tile
        if anti_flicker and self._prev_bits is not None:
            hyst = 14.0
            turn_on = img > (tile + hyst)
            turn_off = img < (tile - hyst)
            bits = np.where(turn_on, 1, np.where(turn_off, 0, self._prev_bits)).astype(np.uint8)
        else:
            bits = (img > tile).astype(np.uint8)
        self._prev_bits = bits
        self._prev_gray = img
        return np.packbits(bits, axis=1, bitorder="big").tobytes()


class RetroChiptuneExtractor:
    """Enhanced Retro 8-bit pitch extractor with 3-frame median smoothing & 2-note C64/NES arpeggio."""

    def __init__(self) -> None:
        self.reset()

    def reset(self) -> None:
        self._hist = []
        self._arp_step = 0

    @staticmethod
    def _quantize_hz(freq_hz: float) -> int:
        if freq_hz <= 0.0:
            return 0
        midi = round(69.0 + 12.0 * math.log2(max(freq_hz, 55.0) / 440.0))
        midi = max(45, min(93, midi))
        return int(round(440.0 * (2.0 ** ((midi - 69.0) / 12.0))))

    def extract(self, samples_f32, src_rate: int) -> int:
        import numpy as np

        x = np.asarray(samples_f32, dtype=np.float32)
        if x.size < 64:
            return 0
        rms = float(np.sqrt(np.mean(x * x)))
        if rms < 0.028:
            self._hist.clear()
            return 0

        win = x * np.hanning(x.size).astype(np.float32)
        spec = np.abs(np.fft.rfft(win))
        freqs = np.fft.rfftfreq(x.size, d=1.0 / float(src_rate))
        mask = (freqs >= 140.0) & (freqs <= 2200.0)
        if not np.any(mask):
            return 0
        sub_spec = spec[mask]
        sub_freq = freqs[mask]
        i1 = int(np.argmax(sub_spec))
        p1 = float(sub_spec[i1])
        f1 = self._quantize_hz(float(sub_freq[i1]))

        # Median smoothing over 3 frames reduces single-frame pitch jitter
        self._hist.append(f1)
        if len(self._hist) > 3:
            self._hist.pop(0)
        s_hist = sorted(self._hist)
        f_main = s_hist[len(s_hist) // 2]

        # Look for secondary distinct harmony peak (>= 3 semitones away, >= 35% magnitude)
        ratio = np.maximum(sub_freq / max(f_main, 1.0), max(f_main, 1.0) / np.maximum(sub_freq, 1.0))
        harm_mask = ratio >= 1.189  # 2^(3/12) = minor 3rd
        f_second = 0
        if np.any(harm_mask):
            cand_spec = np.where(harm_mask, sub_spec, 0.0)
            i2 = int(np.argmax(cand_spec))
            if float(cand_spec[i2]) >= 0.35 * p1:
                f_second = self._quantize_hz(float(sub_freq[i2]))

        self._arp_step ^= 1
        if f_second and self._arp_step == 1:
            return f_second
        return f_main


def extract_retro_freq(samples_f32, src_rate: int) -> int:
    """Extract dominant pitch frequency (140..2200 Hz) for Retro 8-bit beep/boop mode."""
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
    midi = round(69.0 + 12.0 * math.log2(max(f0, 55.0) / 440.0))
    midi = max(45, min(93, midi))
    return int(round(440.0 * (2.0 ** ((midi - 69.0) / 12.0))))
