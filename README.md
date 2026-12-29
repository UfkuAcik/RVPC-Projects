# RVPC Projects — Clean-Room HAL & Firmware Suite for Olimex RVPC (CH32V003)

A collection of standalone **RISC-V** firmware projects and a shared, MIT-licensed, **Olimex-free Hardware Abstraction Layer (`rvpc_hal`)** built for the **Olimex RVPC** (`CH32V003J4M6`, 48 MHz, 16 KB Flash, 2 KB SRAM).

Designed to work seamlessly with **[RVPC IDE](https://github.com/UfkuAcik/RVPC-IDE)** and standard PlatformIO (`wlink` / `minichlink`).

## Why a Custom Clean-Room HAL?

The original Olimex RVPC demos depend on GPL-licensed helper files and non-standard `800×600 @ 56 Hz / 75 Hz` VGA timings that many modern LCD TVs reject with *"VGA not supported"*.

**`rvpc_hal`** replaces those dependencies with a compact, reusable MIT library written from scratch directly on top of the WCH `noneos-sdk` headers:

- **Standard IBM `640×480 @ 60.0 Hz` (`-H/-V`) VGA output:** `31×15` text grid (quad-scan = 480 active lines), accepted natively by modern TVs and monitors.
- **Zero-jitter `.highcode` SRAM phase lock:** Runs `TIM2` at full **48 MHz** (`ARR = 1524`, `CCR4 = 183` → `31.475 kHz / 59.953 Hz`) with highest NVIC priority (`0`) and locks every scanline using a 1-cycle-resolution `c.nop` slide in zero-wait-state SRAM — measured **±1 CPU cycle (±20.8 ns)** across all 480 active lines.
- **Per-cell hardware-speed invert attribute (`0x80`):** Branchless XOR mask flips any glyph instantly for blinking highlights, cursors, and UI menus.
- **Interrupt-driven PS/2 Set-2 keyboard driver:** Handles `0xF0` break, `0xE0` extended keys, Shift/Caps Lock, numpad operators, odd-parity checking, and 3 ms auto-resync.
- **Non-blocking musical buzzer driver:** Uses a single shared free-running 48 MHz `SysTick` counter (no busy-waiting, silent at idle).

## Table of Contents
- [Live VGA Output Screenshot](#-live-vga-output-screenshot)
- [Hardware & Wiring](#-hardware--wiring)
- [Hardware Modification (Safe White RGB Output)](#-hardware-modification-safe-white-rgb-output)
- [Shared `rvpc_hal` Library](#-shared-rvpc_hal-library)
- [Projects](#-projects)
- [Building & Flashing](#-building--flashing)
- [License](#-license)

---

## Live VGA Output Screenshot

<div align="center">

<img src="./docs/images/screen-hardware-test.png" width="760" alt="01-hardware-test Live VGA Framebuffer Capture" /><br/>
<sub><i>Live 31×15 framebuffer captured directly from CH32V003 SRAM via <code>tools/capture_framebuffer.py</code> (<code>HE:1406..1407</code> = 1 CPU cycle spread across all 480 active scanlines).</i></sub>

</div>

You can capture the live screen of any `rvpc_hal` project directly from SRAM (no capture card needed):

```bash
python tools/capture_framebuffer.py --project projects/01-hardware-test --out docs/images/screen-hardware-test.png
```

---

## Hardware & Wiring

<div align="center">

<table>
  <tr>
    <td width="270" align="center">
      <img src="./docs/images/olimex-rvpc-board.jpg" width="240" alt="Official Olimex RVPC Board" /><br/>
      <sub><b>Olimex RVPC (CH32V003)</b><br/>Photo: Olimex Ltd (CC BY-SA 4.0)</sub>
    </td>
    <td align="left">
      <b>Board Specifications</b>
      <ul>
        <li><b>MCU:</b> WCH CH32V003J4M6 (SOP-8, 32-bit RISC-V, 48 MHz HSI+PLL)</li>
        <li><b>Memory:</b> 16 KB Flash • 2 KB SRAM</li>
        <li><b>Video:</b> VGA DB-15 (<code>640×480 @ 60 Hz</code> via <code>rvpc_hal</code>)</li>
        <li><b>Audio:</b> Piezo Buzzer via 2N3904 NPN transistor (<code>PC4</code>)</li>
        <li><b>Input:</b> PS/2 Mini-DIN Keyboard (<code>PA2</code>, <code>PD1</code>)</li>
        <li><b>Power:</b> 5V DC Barrel Jack (<code>PWR_JACK1</code>, measured <b>5.11 V</b>)</li>
        <li><b>Programmer:</b> WCH-LinkE in <b>RISC-V mode</b> (<code>1A86:8010</code>)</li>
      </ul>
    </td>
  </tr>
</table>

<br/>

<img src="./docs/images/wch-linke-rvpc-wiring.svg" width="880" alt="WCH-LinkE to Olimex RVPC Wiring Diagram" />

<br/><br/>

<table>
  <thead>
    <tr>
      <th align="center">Source</th>
      <th align="center">Olimex RVPC Pin</th>
      <th align="center">Notes</th>
    </tr>
  </thead>
  <tbody>
    <tr>
      <td align="center"><b>WCH-LinkE <code>SWDIO</code></b></td>
      <td align="center"><b><code>PGM</code> (<code>PD1</code>)</b></td>
      <td align="center">Single-wire debug/programming (SDI)</td>
    </tr>
    <tr>
      <td align="center"><b>WCH-LinkE <code>GND</code></b></td>
      <td align="center"><b><code>GND</code></b></td>
      <td align="center">Common ground reference</td>
    </tr>
    <tr>
      <td align="center"><b>5V DC Barrel Adapter</b></td>
      <td align="center"><b><code>PWR_JACK1</code> (<code>5V DC</code>)</b></td>
      <td align="center">Externally connected (do not double-power)</td>
    </tr>
  </tbody>
</table>

</div>

### CH32V003J4M6 Pinout Map (Rev B)

| Physical Pin | MCU Port | RVPC Function | HAL Macro |
|---:|---|---|---|
| 1 | `PA1` / `PD6` | VGA VSync (DB-15 Pin 14) | `RVPC_VSYNC_PIN` |
| 2 | `VSS` | Ground | — |
| 3 | `PA2` | PS/2 Data (`KBD_DAT`) | `RVPC_PS2_DAT_PIN` |
| 4 | `VDD` | +5V Supply | — |
| 5 | `PC1` | VGA HSync (DB-15 Pin 13) | `RVPC_HSYNC_PIN` |
| 6 | `PC2` | VGA Video Out (`R2`/`R3`/`R4`) | `RVPC_VIDEO_PIN` |
| 7 | `PC4` | Piezo Buzzer (`T1` 2N3904) | `RVPC_BUZZER_PIN` |
| 8 | `PD1` | PS/2 Clock (`KBD_CLK`) / `SWIO` | `RVPC_PS2_CLK_PIN` |

---

## Hardware Modification (Safe White RGB Output)

By default, the Olimex RVPC Rev B kit uses **`470 Ω` through-hole resistors** on `R2`, `R3`, `R4` with only the **`GRN1`** solder jumper bridged (retro green monochrome). Bridging all three jumpers (`RED1` + `GRN1` + `BLU1`) with the stock `470 Ω` resistors would drive **~21–27 mA** from `PC2`, **exceeding the CH32V003's 20 mA absolute maximum per-pin rating**.

To achieve a **safe, neutral monochrome white** image across all three VGA channels:
1. Removed the stock `470 Ω` through-hole resistors (`R2`, `R3`, `R4`) from the top side.
2. Installed **`3 × 825 Ω ±1%` (`89A` EIA-96, `1/10 W`) SMD resistors** on the bottom side.
3. Bridged all three solder jumpers: **`RED1`**, **`GRN1`**, and **`BLU1`**.

<div align="center">

<table>
  <tr>
    <th align="center">Original Front (Assembled Kit)</th>
    <th align="center">Original Back (Jumpers Open)</th>
    <th align="center">Modified Back (3 × <code>89A</code> 825 Ω SMD + Bridges)</th>
  </tr>
  <tr>
    <td align="center"><img src="./docs/images/hw-mod-front-original.jpg" width="260" alt="RVPC Front Original" /></td>
    <td align="center"><img src="./docs/images/hw-mod-back-original.jpg" width="260" alt="RVPC Back Original" /></td>
    <td align="center"><img src="./docs/images/hw-mod-back-smd-825r.jpg" width="320" alt="RVPC Back Modified 825 Ohm SMD" /></td>
  </tr>
</table>

</div>

### Electrical Safety Verification (`VDD = 5.11 V` measured)

| Parameter | Stock `3 × 470 Ω` (Unsafe) | Modified `3 × 825 Ω` (`89A`) | Limit | Status |
|---|---:|---:|---:|---|
| Channel resistance (`R + 75 Ω` TV load) | 545 Ω | **900 Ω** | — | — |
| Parallel load on `PC2` (3 channels) | 181.7 Ω | **300.0 Ω** | — | — |
| Realistic `PC2` current (`R_out ≈ 55 Ω`) | ~21.6 mA | **14.4 mA** | 20 mA max | **Safe** |
| Short-circuit current (all 3 RGB → GND) | 32.6 mA | **18.6 mA** | 20 mA max | **Safe even on short** |
| Power per SMD resistor (normal / short) | — | **19.0 mW / 31.6 mW** | 100 mW (`1/10 W`) | **>3× headroom** |
| Analog VGA level per channel (R = G = B) | 0.52 V | **0.36 V** | 0.70 V max | **Safe, neutral white** |

> **Tip:** If you keep the stock `470 Ω` resistors, bridge **only one** jumper (e.g. `GRN1` for green, ~8.4 mA, 0.63 V) to stay safely within CH32V003 specifications.

---

## Shared `rvpc_hal` Library

Located in [`hal/rvpc_hal/`](./hal/rvpc_hal) and shared by every project in this repository via `lib_extra_dirs = ../../hal` and `lib_archive = no`.

| Module | Header | Key Functions |
|---|---|---|
| **System** | `rvpc_sys.h` | `rvpc_sys_init()`, `rvpc_gpio_config()`, `rvpc_ticks()`, `rvpc_millis()`, `rvpc_delay_us()`, `rvpc_delay_ms()` |
| **Font** | `rvpc_font.h` | Clean-room 8×8 bitmap font (`0x00..0x7F`), box borders, calibration patterns, arrows, full printable ASCII |
| **VGA** | `rvpc_vga.h` | `rvpc_vga_init()`, `rvpc_vga_clear()`, `rvpc_vga_draw_box()`, `rvpc_vga_putc()`, `rvpc_vga_puts()`, `rvpc_vga_printf()`, `rvpc_vga_set_invert()`, `rvpc_vga_wait_vblank()`, `rvpc_vga_get_timing()` |
| **PS/2** | `rvpc_ps2.h` | `rvpc_ps2_init()`, `rvpc_ps2_poll(&evt)`, `rvpc_ps2_flush()`, `rvpc_ps2_modifiers()` |
| **Buzzer** | `rvpc_buzzer.h` | `rvpc_buzzer_init()`, `rvpc_buzzer_tone(freq, ms)`, `rvpc_buzzer_stop()`, `rvpc_buzzer_update()`, `rvpc_buzzer_key_freq(sc, ascii)` |

> **Important for new projects:** Always include **`lib_archive = no`** in `platformio.ini` so the linker pulls `TIM2_IRQHandler`, `TIM1_UP_IRQHandler`, and `EXTI7_0_IRQHandler` from `rvpc_hal` over the weak startup stubs.

---

## Projects

| Project | Description | RAM | Flash |
|---|---|---|---|
| [`projects/01-hardware-test`](./projects/01-hardware-test) | Interactive VGA calibration grid (`31×15`), live `HE` jitter meter, PS/2 key blink test (inverts matching letter/number/symbol), and 48-note musical buzzer feedback. | `1232 / 2048 B` | `14104 / 16384 B` |

### Creating a New Project Using `rvpc_hal`

1. In **[RVPC IDE](https://github.com/UfkuAcik/RVPC-IDE)**: choose **File → New RVPC Project**, set **Location** to `RVPC-Projects/projects/`, and pick the **`RVPC HAL App (VGA 640x480 + PS/2 + Buzzer)`** template — `lib_extra_dirs`, `lib_deps = rvpc_hal`, and `lib_archive = no` are configured automatically.
2. Or manually copy `projects/01-hardware-test/platformio.ini` into `projects/<your-app>/platformio.ini` and `#include <rvpc_hal.h>` in `src/main.c`.

---

## Building & Flashing

### With RVPC IDE (Recommended)
1. Open the **`RVPC-Projects`** folder via **File → Open Workspace** in **[RVPC IDE](https://github.com/UfkuAcik/RVPC-IDE)**.
2. Select **`01-hardware-test`** from the Project dropdown and click **Build (`F7`)** or **Flash (`F5`)**.

### With PlatformIO + `wlink` CLI
```bash
pio run -d projects/01-hardware-test
wlink flash --erase projects/01-hardware-test/.pio/build/RVPC/firmware.bin
```

---

## License

This repository and the `rvpc_hal` library are released under the **MIT License**. See [LICENSE](./LICENSE) for details.

- Official board photo (`docs/images/olimex-rvpc-board.jpg`): Olimex Ltd (CC BY-SA 4.0).
- Underlying silicon headers (`ch32v00x.h`): WCH `noneos-sdk` via `platform-ch32v`.
