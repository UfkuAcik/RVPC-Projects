<div align="center">

# RVPC Projects — Clean-Room HAL & Firmware Suite for Olimex RVPC (CH32V003)

<p>
  <img src="https://img.shields.io/badge/MCU-CH32V003J4M6%20(48%20MHz)-0ea5e9?style=flat-square" alt="MCU" />
  <img src="https://img.shields.io/badge/VGA-640%C3%97480%20%40%2060%20Hz-10b981?style=flat-square" alt="VGA" />
  <img src="https://img.shields.io/badge/Projects-15%20Firmware%20Apps-6366f1?style=flat-square" alt="Projects" />
  <img src="https://img.shields.io/badge/License-MIT%20(Clean--Room)-f59e0b?style=flat-square" alt="License" />
</p>

A collection of **15 standalone RISC-V firmware projects** — including a **monochrome CHIP-8 emulator**, **12 native arcade & 3D games**, a **real-time WCH-LinkE audio/video media player** with a desktop GUI, and an **interactive hardware test suite** — all powered by a shared, MIT-licensed, **Olimex-free Hardware Abstraction Layer (`rvpc_hal`)** for the **Olimex RVPC** (`CH32V003J4M6`, 48 MHz, 16 KB Flash, 2 KB SRAM).

Designed to work seamlessly with **[RVPC IDE](https://github.com/UfkuAcik/RVPC-IDE)** and standard PlatformIO (`wlink`).

</div>

---

## Why a Custom Clean-Room HAL?

The original Olimex RVPC demos depend on GPL-licensed helper files and non-standard `800×600 @ 56 Hz / 75 Hz` VGA timings that many modern LCD TVs reject with *"VGA not supported"*.

**`rvpc_hal`** replaces those dependencies with a compact, reusable MIT library written from scratch directly on top of the WCH `noneos-sdk` headers:

- **Standard IBM `640×480 @ 60.0 Hz` (`-H/-V`) VGA output:** Supports both **`31×15` text mode** (`rvpc_vga.h`) and **`128×64` 1-bit full-screen bitmap graphics mode** (`rvpc_gfx.h`, enabled via `-D RVPC_VGA_MODE_GFX`), accepted natively by modern TVs and monitors.
- **Zero-jitter `.highcode` SRAM phase lock:** Runs `TIM2` at full **48 MHz** (`ARR = 1524`, `CCR4 = 183` → `31.475 kHz / 59.953 Hz`) with highest NVIC priority (`0`) and locks every scanline using a 1-cycle-resolution `c.nop` slide in zero-wait-state SRAM — measured **±1 CPU cycle (±20.8 ns)** across active scanlines.
- **`31.475 kHz` real-time audio hook:** Optional `-D RVPC_GFX_AUDIO_CALLBACK` calls `rvpc_gfx_audio_tick()` every scanline before phase lock, enabling glitch-free **real-time 1-bit audio** (`Clear 1-Bit` & `31.5k PDM`) with zero horizontal jitter.
- **Interrupt-driven PS/2 Set-2 keyboard driver:** Handles `0xF0` break, `0xE0` extended keys, Shift/Caps Lock, numpad operators, odd-parity checking, and 3 ms auto-resync.
- **Non-blocking musical buzzer driver:** Uses a single shared free-running 48 MHz `SysTick` counter (no busy-waiting, silent at idle).

---

## Table of Contents

- [Live Previews](#-live-previews)
- [Hardware & Wiring](#-hardware--wiring)
- [Hardware Modification (Safe White RGB Output)](#-hardware-modification-safe-white-rgb-output)
- [Shared `rvpc_hal` Library](#-shared-rvpc_hal-library)
- [Projects Overview](#-projects-overview)
  - [01 — Hardware Test](#01--hardware-test)
  - [02 — CHIP-8 Monochrome Emulator](#02--chip-8-monochrome-emulator)
  - [03 — 12 Native Games (incl. 2 Pseudo-3D Racers)](#03--12-native-games-incl-2-pseudo-3d-racers)
  - [04 — Real-Time Media Player & PC GUI](#04--real-time-media-player--pc-gui)
- [Building & Flashing](#-building--flashing)
- [License](#-license)
- [Support / Donate](#-support--donate)

---

## Live Previews

<div align="center">

<table>
  <tr>
    <th align="center"><code>01-hardware-test</code> — Live CH32V003 SRAM Capture</th>
    <th align="center"><code>02-chip8-emulator</code> — Live CH32V003 SRAM Capture</th>
  </tr>
  <tr>
    <td align="center">
      <img src="./docs/images/screen-hardware-test.png" width="440" alt="01-hardware-test Live VGA Framebuffer Capture" /><br/>
      <sub><i>Live <code>31×15</code> text framebuffer dumped straight from SRAM (<code>HE:1406..1407</code>, ±1 cycle).</i></sub>
    </td>
    <td align="center">
      <img src="./docs/images/screen-chip8-emulator.png" width="440" alt="02-chip8-emulator Live VGA Framebuffer Capture" /><br/>
      <sub><i>Live <code>128×64</code> bitmap framebuffer showing the built-in 5-game ROM selector menu.</i></sub>
    </td>
  </tr>
</table>

</div>

You can capture the live screen of **any** `rvpc_hal` project (both **`31×15` text** and **`128×64` bitmap** modes are auto-detected from `firmware.elf`) directly from SRAM — no capture card needed:

```bash
python tools/capture_framebuffer.py --project projects/01-hardware-test --out docs/images/screen-hardware-test.png
python tools/capture_framebuffer.py --project projects/03-native-games/01-3d-turbo-racer --out docs/images/screen-3d-turbo-racer.png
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

<br/>

### CH32V003J4M6 Pinout Map (Rev B)

<table>
  <thead>
    <tr>
      <th align="center">Physical Pin</th>
      <th align="center">MCU Port</th>
      <th align="center">RVPC Function</th>
      <th align="center">HAL Macro</th>
    </tr>
  </thead>
  <tbody>
    <tr><td align="center">1</td><td align="center"><code>PA1</code> / <code>PD6</code></td><td align="center">VGA VSync (DB-15 Pin 14)</td><td align="center"><code>RVPC_VSYNC_PIN</code></td></tr>
    <tr><td align="center">2</td><td align="center"><code>VSS</code></td><td align="center">Ground</td><td align="center">—</td></tr>
    <tr><td align="center">3</td><td align="center"><code>PA2</code></td><td align="center">PS/2 Data (<code>KBD_DAT</code>)</td><td align="center"><code>RVPC_PS2_DAT_PIN</code></td></tr>
    <tr><td align="center">4</td><td align="center"><code>VDD</code></td><td align="center">+5V Supply</td><td align="center">—</td></tr>
    <tr><td align="center">5</td><td align="center"><code>PC1</code></td><td align="center">VGA HSync (DB-15 Pin 13)</td><td align="center"><code>RVPC_HSYNC_PIN</code></td></tr>
    <tr><td align="center">6</td><td align="center"><code>PC2</code></td><td align="center">VGA Video Out (<code>R2</code>/<code>R3</code>/<code>R4</code>)</td><td align="center"><code>RVPC_VIDEO_PIN</code></td></tr>
    <tr><td align="center">7</td><td align="center"><code>PC4</code></td><td align="center">Piezo Buzzer (<code>T1</code> 2N3904)</td><td align="center"><code>RVPC_BUZZER_PIN</code></td></tr>
    <tr><td align="center">8</td><td align="center"><code>PD1</code></td><td align="center">PS/2 Clock (<code>KBD_CLK</code>) / <code>SWIO</code></td><td align="center"><code>RVPC_PS2_CLK_PIN</code></td></tr>
  </tbody>
</table>

</div>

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
    <td align="center"><img src="./docs/images/hw-mod-front-original.jpg" width="230" alt="RVPC Front Original" /></td>
    <td align="center"><img src="./docs/images/hw-mod-back-original.jpg" width="230" alt="RVPC Back Original" /></td>
    <td align="center"><img src="./docs/images/hw-mod-back-smd-825r.jpg" width="320" alt="RVPC Back Modified 825 Ohm SMD" /></td>
  </tr>
</table>

<br/>

### Electrical Safety Verification (<code>VDD = 5.11 V</code> measured)

<table>
  <thead>
    <tr>
      <th align="center">Parameter</th>
      <th align="center">Stock <code>3 × 470 Ω</code> (Unsafe)</th>
      <th align="center">Modified <code>3 × 825 Ω</code> (<code>89A</code>)</th>
      <th align="center">Limit</th>
      <th align="center">Status</th>
    </tr>
  </thead>
  <tbody>
    <tr><td align="center">Channel resistance (<code>R + 75 Ω</code> TV load)</td><td align="center">545 Ω</td><td align="center"><b>900 Ω</b></td><td align="center">—</td><td align="center">—</td></tr>
    <tr><td align="center">Parallel load on <code>PC2</code> (3 channels)</td><td align="center">181.7 Ω</td><td align="center"><b>300.0 Ω</b></td><td align="center">—</td><td align="center">—</td></tr>
    <tr><td align="center">Realistic <code>PC2</code> current (<code>R_out ≈ 55 Ω</code>)</td><td align="center">~21.6 mA</td><td align="center"><b>14.4 mA</b></td><td align="center">20 mA max</td><td align="center"><b>Safe</b></td></tr>
    <tr><td align="center">Short-circuit current (all 3 RGB → GND)</td><td align="center">32.6 mA</td><td align="center"><b>18.6 mA</b></td><td align="center">20 mA max</td><td align="center"><b>Safe even on short</b></td></tr>
    <tr><td align="center">Power per SMD resistor (normal / short)</td><td align="center">—</td><td align="center"><b>19.0 mW / 31.6 mW</b></td><td align="center">100 mW (<code>1/10 W</code>)</td><td align="center"><b>&gt;3× headroom</b></td></tr>
    <tr><td align="center">Analog VGA level per channel (R = G = B)</td><td align="center">0.52 V</td><td align="center"><b>0.36 V</b></td><td align="center">0.70 V max</td><td align="center"><b>Safe, neutral white</b></td></tr>
  </tbody>
</table>

</div>

> **Tip:** If you keep the stock `470 Ω` resistors, bridge **only one** jumper (e.g. `GRN1` for green, ~8.4 mA, 0.63 V) to stay safely within CH32V003 specifications.

---

## Shared `rvpc_hal` Library

Located in [`hal/rvpc_hal/`](./hal/rvpc_hal) and shared by every project in this repository via `lib_extra_dirs = ../../hal` (or `../../../hal` for nested native games) and **`lib_archive = no`**.

<div align="center">

<table>
  <thead>
    <tr>
      <th align="center">Module</th>
      <th align="center">Header</th>
      <th align="center">Key Functions</th>
    </tr>
  </thead>
  <tbody>
    <tr>
      <td align="center"><b>System</b></td>
      <td align="center"><code>rvpc_sys.h</code></td>
      <td align="center"><code>rvpc_sys_init()</code>, <code>rvpc_gpio_config()</code>, <code>rvpc_ticks()</code>, <code>rvpc_millis()</code>, <code>rvpc_delay_us()</code>, <code>rvpc_delay_ms()</code></td>
    </tr>
    <tr>
      <td align="center"><b>Font</b></td>
      <td align="center"><code>rvpc_font.h</code></td>
      <td align="center">Clean-room 8×8 bitmap font (<code>0x00..0x7F</code>), box borders, calibration patterns, arrows, full printable ASCII</td>
    </tr>
    <tr>
      <td align="center"><b>VGA Text</b></td>
      <td align="center"><code>rvpc_vga.h</code></td>
      <td align="center">Default <code>31×15</code> text engine with <code>0x80</code> invert flag, <code>rvpc_vga_printf()</code>, <code>rvpc_vga_wait_vblank()</code></td>
    </tr>
    <tr>
      <td align="center"><b>VGA Bitmap</b></td>
      <td align="center"><code>rvpc_gfx.h</code></td>
      <td align="center">Enable with <code>-D RVPC_VGA_MODE_GFX</code>: <code>128×64</code> 1-bit framebuffer (1024 B), primitives, 3×5 HUD font, optional <code>RVPC_GFX_AUDIO_CALLBACK</code> (31.475 kHz)</td>
    </tr>
    <tr>
      <td align="center"><b>PS/2</b></td>
      <td align="center"><code>rvpc_ps2.h</code></td>
      <td align="center"><code>rvpc_ps2_init()</code>, <code>rvpc_ps2_poll(&amp;evt)</code>, <code>rvpc_ps2_flush()</code>, <code>rvpc_ps2_modifiers()</code></td>
    </tr>
    <tr>
      <td align="center"><b>Buzzer</b></td>
      <td align="center"><code>rvpc_buzzer.h</code></td>
      <td align="center"><code>rvpc_buzzer_init()</code>, <code>rvpc_buzzer_tone(freq, ms)</code>, <code>rvpc_buzzer_stop()</code>, <code>rvpc_buzzer_update()</code>, <code>rvpc_buzzer_key_freq()</code></td>
    </tr>
  </tbody>
</table>

</div>

> **Important for new projects:** Always include **`lib_archive = no`** in `platformio.ini` so the linker overrides the weak startup stubs with `TIM2_IRQHandler`, `TIM1_UP_IRQHandler`, and `EXTI7_0_IRQHandler` from `rvpc_hal`.

---

## Projects Overview

All **15 projects** are automatically discovered by **[RVPC IDE](https://github.com/UfkuAcik/RVPC-IDE)** (`discover_projects(..., max_depth=3)`) when opening the `RVPC-Projects` workspace.

<div align="center">

<table>
  <thead>
    <tr>
      <th align="center">Project Group</th>
      <th align="center">VGA Mode</th>
      <th align="center">Description</th>
      <th align="center">RAM</th>
      <th align="center">Flash</th>
    </tr>
  </thead>
  <tbody>
    <tr>
      <td align="center"><a href="./projects/01-hardware-test"><code>01-hardware-test</code></a></td>
      <td align="center"><code>31×15</code> Text</td>
      <td align="center">VGA calibration grid, live <code>HE</code> jitter meter, PS/2 blink test, 48-note buzzer</td>
      <td align="center"><code>1232 / 2048 B</code></td>
      <td align="center"><code>14104 / 16384 B</code></td>
    </tr>
    <tr>
      <td align="center"><a href="./projects/02-chip8-emulator"><code>02-chip8-emulator</code></a></td>
      <td align="center"><code>128×64</code> GFX</td>
      <td align="center">Monochrome CHIP-8 VM with 5 built-in games &amp; external <code>.ch8</code> ROM packer</td>
      <td align="center"><code>1916 / 2048 B</code></td>
      <td align="center"><code>12564 / 16384 B</code></td>
    </tr>
    <tr>
      <td align="center"><a href="./projects/03-native-games"><code>03-native-games</code></a></td>
      <td align="center"><code>128×64</code> GFX</td>
      <td align="center"><b>12 native integer-only games</b> including 2 pseudo-3D racers</td>
      <td align="center"><code>1508–1700 B</code></td>
      <td align="center"><code>10168–11436 B</code></td>
    </tr>
    <tr>
      <td align="center"><a href="./projects/04-media-player"><code>04-media-player</code></a></td>
      <td align="center"><code>128×64</code> GFX</td>
      <td align="center">Real-time WCH-LinkE A/V streamer (Clear 1-Bit / PDM + PySide6 GUI)</td>
      <td align="center"><code>1740 / 2048 B</code></td>
      <td align="center"><code>8348 / 16384 B</code></td>
    </tr>
  </tbody>
</table>

</div>

---

### 01 — Hardware Test

Interactive VGA calibration grid (`31×15`), live `HE` scanline jitter readout (`1406..1407` = ±1 CPU cycle), PS/2 keyboard tester that blinks matching characters/digits/symbols directly on screen, and 48-note musical buzzer feedback.

---

### 02 — CHIP-8 Monochrome Emulator

Full **35-opcode CHIP-8 virtual machine** scaled `2×2` onto the `128×64` `rvpc_gfx` VGA display, verified live on hardware at **`HE: 1414..1415` (1 CPU cycle jitter)**.

- **5 Built-in Clean-Room ROMs:** `PONG` (266 B), `BREAKOUT` (160 B), `UFO SHOT` (171 B), `DODGE` (162 B), `MAZE 77` (54 B).
- **Controls:** Hex keypad mapped naturally onto PS/2 + **Arrows / WASD / Space**, **`ESC`** opens the built-in ROM selector menu.
- **Pack Custom `.ch8` ROMs** (up to 3584 B) using [`tools/pack_ch8_rom.py`](./tools/pack_ch8_rom.py):

```bash
python tools/pack_ch8_rom.py path/to/game.ch8 --name MY_GAME
```

---

### 03 — 12 Native Games (incl. 2 Pseudo-3D Racers)

All 12 games are written from scratch in pure **integer / fixed-point C** (zero floating-point math), use **`rvpc_gfx` `128×64`**, remain completely silent at boot, and compile cleanly with zero warnings inside RVPC IDE or PlatformIO CLI.

<div align="center">

<table>
  <tr>
    <th align="center"><code>01-3d-turbo-racer</code></th>
    <th align="center"><code>02-3d-tunnel-racer</code></th>
    <th align="center"><code>03-tetris</code></th>
  </tr>
  <tr>
    <td align="center"><img src="./docs/images/screen-3d-turbo-racer.png" width="275" alt="3D Turbo Racer Live VGA Capture" /></td>
    <td align="center"><img src="./docs/images/screen-3d-tunnel-racer.png" width="275" alt="3D Tunnel Racer Live VGA Capture" /></td>
    <td align="center"><img src="./docs/images/screen-tetris.png" width="275" alt="Tetris Live VGA Capture" /></td>
  </tr>
  <tr>
    <th align="center"><code>06-space-invaders</code></th>
    <th align="center"><code>10-asteroids</code></th>
    <th align="center"><code>12-minesweeper</code></th>
  </tr>
  <tr>
    <td align="center"><img src="./docs/images/screen-space-invaders.png" width="275" alt="Space Invaders Live VGA Capture" /></td>
    <td align="center"><img src="./docs/images/screen-asteroids.png" width="275" alt="Asteroids Live VGA Capture" /></td>
    <td align="center"><img src="./docs/images/screen-minesweeper.png" width="275" alt="Minesweeper Live VGA Capture" /></td>
  </tr>
</table>

<sub><i>All 6 screenshots above were dumped directly from live CH32V003 SRAM (<code>rvpc_gfx_fb</code>, 128×64 1-bit @ 60 Hz).</i></sub>

<br/><br/>

<table>
  <thead>
    <tr>
      <th align="center">#</th>
      <th align="center">Game</th>
      <th align="center">Genre / Highlights</th>
      <th align="center">Controls</th>
      <th align="center">RAM</th>
      <th align="center">Flash</th>
    </tr>
  </thead>
  <tbody>
    <tr><td align="center">01</td><td align="center"><a href="./projects/03-native-games/01-3d-turbo-racer"><code>01-3d-turbo-racer</code></a></td><td align="center"><b>Pseudo-3D</b> OutRun-style curving highway, mountains, poles &amp; traffic</td><td align="center"><code>A/D</code> steer, <code>W/Space</code> turbo, <code>S</code> brake</td><td align="center"><code>1532 B</code></td><td align="center"><code>11436 B</code></td></tr>
    <tr><td align="center">02</td><td align="center"><a href="./projects/03-native-games/02-3d-tunnel-racer"><code>02-3d-tunnel-racer</code></a></td><td align="center"><b>Pseudo-3D</b> first-person wireframe zooming corridor &amp; gates</td><td align="center"><code>WASD/Arrows</code>, <code>Space</code> hyper-boost</td><td align="center"><code>1512 B</code></td><td align="center"><code>10976 B</code></td></tr>
    <tr><td align="center">03</td><td align="center"><a href="./projects/03-native-games/03-tetris"><code>03-tetris</code></a></td><td align="center">10×20 well, 7 tetrominoes, wall-kick, hard drop, NEXT preview</td><td align="center"><code>A/D</code> move, <code>W</code> rotate, <code>S</code>/<code>Space</code> drop</td><td align="center"><code>1552 B</code></td><td align="center"><code>11112 B</code></td></tr>
    <tr><td align="center">04</td><td align="center"><a href="./projects/03-native-games/04-snake"><code>04-snake</code></a></td><td align="center">30×13 grid, ring buffer, apple spawn, progressive speed-up</td><td align="center"><code>WASD / Arrows</code></td><td align="center"><code>1700 B</code></td><td align="center"><code>10504 B</code></td></tr>
    <tr><td align="center">05</td><td align="center"><a href="./projects/03-native-games/05-breakout"><code>05-breakout</code></a></td><td align="center">5×10 bricks, fixed-point ×16 ball physics &amp; paddle angle</td><td align="center"><code>A/D</code> paddle, <code>Space</code> launch</td><td align="center"><code>1520 B</code></td><td align="center"><code>10372 B</code></td></tr>
    <tr><td align="center">06</td><td align="center"><a href="./projects/03-native-games/06-space-invaders"><code>06-space-invaders</code></a></td><td align="center">4×8 animated aliens, 3 destructible bunkers, 4-note bass march</td><td align="center"><code>A/D</code> move, <code>Space</code> fire</td><td align="center"><code>1544 B</code></td><td align="center"><code>11168 B</code></td></tr>
    <tr><td align="center">07</td><td align="center"><a href="./projects/03-native-games/07-pong"><code>07-pong</code></a></td><td align="center">Classic Pong — 1P vs AI or 2P local, first to 7</td><td align="center"><code>1</code> AI / <code>2</code> 2P (<code>W/S</code> vs <code>↑/↓</code>)</td><td align="center"><code>1508 B</code></td><td align="center"><code>10500 B</code></td></tr>
    <tr><td align="center">08</td><td align="center"><a href="./projects/03-native-games/08-flappy-rvpc"><code>08-flappy-rvpc</code></a></td><td align="center">Fixed-point gravity, flapping sprite &amp; scrolling pipes</td><td align="center"><code>Space / Up / W</code> flap</td><td align="center"><code>1516 B</code></td><td align="center"><code>10168 B</code></td></tr>
    <tr><td align="center">09</td><td align="center"><a href="./projects/03-native-games/09-dino-runner"><code>09-dino-runner</code></a></td><td align="center">Endless desert runner, jump/duck, cacti &amp; pterodactyls</td><td align="center"><code>Space/W</code> jump, <code>S/Down</code> duck</td><td align="center"><code>1516 B</code></td><td align="center"><code>10508 B</code></td></tr>
    <tr><td align="center">10</td><td align="center"><a href="./projects/03-native-games/10-asteroids"><code>10-asteroids</code></a></td><td align="center">16-angle <code>int8_t</code> LUT, inertia/wrap, splitting asteroids</td><td align="center"><code>A/D</code> rot, <code>W</code> thrust, <code>Space</code> fire</td><td align="center"><code>1612 B</code></td><td align="center"><code>11284 B</code></td></tr>
    <tr><td align="center">11</td><td align="center"><a href="./projects/03-native-games/11-meteor-dodge"><code>11-meteor-dodge</code></a></td><td align="center">4-way starfighter, 8 accelerating meteors &amp; bonus crystals</td><td align="center"><code>WASD / Arrows</code></td><td align="center"><code>1540 B</code></td><td align="center"><code>10516 B</code></td></tr>
    <tr><td align="center">12</td><td align="center"><a href="./projects/03-native-games/12-minesweeper"><code>12-minesweeper</code></a></td><td align="center">12×8 grid, iterative BFS flood-fill (zero recursion)</td><td align="center"><code>WASD</code>, <code>Space</code> reveal, <code>F</code> flag, <code>R</code> new</td><td align="center"><code>1696 B</code></td><td align="center"><code>10604 B</code></td></tr>
  </tbody>
</table>

</div>

---

### 04 — Real-Time Media Player & PC GUI

Stream **any video OR audio file** (`MP4`, `MKV`, `AVI`, `MOV`, `WEBM`, `GIF`, `MP3`, `WAV`, `FLAC`, `OGG`, `M4A`, `AAC`) in real time from your PC directly through the **WCH-LinkE programmer** to the running RVPC — **without halting the CH32V003 CPU or dropping VGA sync**.

<div align="center">

<table>
  <tr>
    <th align="center">Big Buck Bunny (4K AV1 Video) — PC Media Player GUI</th>
    <th align="center">Big Buck Bunny — Live CH32V003 SRAM VGA Capture</th>
  </tr>
  <tr>
    <td align="center"><img src="./docs/images/screen-media-bbb-gui.png" width="440" alt="Big Buck Bunny playing in RVPC Media Player GUI" /></td>
    <td align="center"><img src="./docs/images/screen-media-bbb-vga.png" width="440" alt="Big Buck Bunny live RVPC VGA SRAM capture" /></td>
  </tr>
  <tr>
    <th align="center">Beat It (<code>.m4a</code> Audio Visualizer) — PC Media Player GUI</th>
    <th align="center">Beat It — Live CH32V003 SRAM VGA Capture</th>
  </tr>
  <tr>
    <td align="center"><img src="./docs/images/screen-media-song-gui.png" width="440" alt="Beat It playing in RVPC Media Player GUI" /></td>
    <td align="center"><img src="./docs/images/screen-media-song-vga.png" width="440" alt="Beat It audio visualizer live RVPC VGA SRAM capture" /></td>
  </tr>
</table>

<sub><i>Left: native PySide6 streamer GUI with live telemetry. Right: exact 128×64 framebuffer dumped from running RVPC SRAM.</i></sub>

</div>

<br/>

- **Self-Tagged Stateless `DMDATA0` / `DMDATA1` Mailbox (`0xE00000F4` / `0xE00000F8`):** Every 32-bit packet carries its own type tag (`VIDEO_ABS`, `AUDIO_PDM`, `CTRL`), making audio/video cross-corruption or scrambled screens mathematically impossible. Measured live on hardware: **`3,468 / 3,468` (100.00% zero-loss)** interleaved video + audio at **`21.5 FPS`**, **exact 16/16 byte framebuffer match**, and **`max_he = last_he = 1415`**.
- **Selectable Audio Modes (Zero Firmware Reflash):**
  - **`Clear 1-Bit` (Default):** Bandpass (`280 Hz–3.4 kHz`) + **Voice Boost** pre-emphasis (`1–3 kHz` vocal clarity) + zero-crossing hysteresis comparator with smooth silence gate (`+13.7 dB` non-harmonic SNR, `2.7×` louder, zero carrier hiss).
  - **`31.5k PDM`:** Gentler continuous `31.475 kHz` 1st-order Sigma-Delta modulator.
  - **`Mute Buzzer` (Max FPS):** Stops all audio packets and dedicates **100% of WCH-LinkE USB bandwidth to video**.
- **Video Processing & Dithering:**
  - **Bayer 4×4 + Temporal Hysteresis (`Anti-Flicker`):** Stops pixel shimmer and cuts redundant USB traffic by **30–50%** for higher FPS.
  - **Floyd-Steinberg** error diffusion and **Temporal FRC** (4-phase shifting Bayer for virtual grayscale levels at 60 Hz).
  - Live **Brightness**, **Contrast**, and **Auto-CLAHE** local contrast enhancement sliders/toggles.
- **Zero-Underrun Dual-Container Streaming:** Decodes video and audio from independent container handles with fine `3 ms` pacing and mid-frame interleaving (`0` underruns verified live).
- **Audio-Only Visualizer:** Opening an MP3/WAV/FLAC/M4A file automatically renders a live **128×64 oscilloscope + 16-band FFT spectrum + progress bar** on the TV.
- **Full Desktop Controls:** Timeline **Seek Slider**, **Play / Pause / Stop**, **Bayer 4×4 / Floyd-Steinberg / Temporal FRC** dithering selector, live FPS / KB/s / buffer telemetry, and Preview-only mode without hardware attached.

#### Launching the PC Media Player

1. Flash `projects/04-media-player` onto your RVPC once.
2. Install Python dependencies (requires Python 3.9+ and `libusb-1.0` — auto-uses the DLL bundled with `RVPC-IDE` on Windows):

```bash
pip install -r projects/04-media-player/pc_player/requirements.txt
python projects/04-media-player/pc_player/rvpc_player.py
```

3. Click **Connect WCH-LinkE**, then **Open File...** to start streaming!

---

## Building & Flashing

### One-Click Desktop Launcher (`launcher.bat` — Windows GUI)
Double-click **`launcher.bat`** at the repository root:
1. Checks and automatically installs any missing PC packages (`PlatformIO`, `CH32V` platform, `PySide6`, `numpy`, `Pillow`, `PyAV`, `OpenCV`) into `.venv` on first run.
2. Launches the modern **RVPC-Projects Launcher GUI** silently via `pythonw.exe` and **automatically closes the terminal window**.
3. Lets you search, **Build**, **Quick Flash (~2 s)**, or **Build, Flash & Start** any of the **15 projects** — with live output logs and contextual tools (Media Player GUI auto-connect, live SRAM screenshot capture, and `.ch8` ROM packer).

<div align="center">

<img src="./docs/images/screen-launcher-gui.png" width="760" alt="RVPC-Projects Launcher GUI" /><br/>
<sub><i>Graphical desktop launcher opened via <code>launcher.bat</code> (no lingering terminal window).</i></sub>

</div>

Optional CLI mode is also supported:
```bat
launcher.bat --list
launcher.bat --cli 04-media-player
```

### With RVPC IDE (Recommended for Coding)
1. Open the **`RVPC-Projects`** folder via **File → Open Workspace** in **[RVPC IDE](https://github.com/UfkuAcik/RVPC-IDE)**.
2. Select any of the **15 projects** from the Project dropdown and click **Build (`F7`)** or **Flash (`F5`)**.

### With PlatformIO + `wlink` CLI
```bash
# Example: 3D Turbo Racer
pio run -d projects/03-native-games/01-3d-turbo-racer
wlink flash --erase projects/03-native-games/01-3d-turbo-racer/.pio/build/RVPC/firmware.bin

# Example: Media Player firmware
pio run -d projects/04-media-player
wlink flash --erase projects/04-media-player/.pio/build/RVPC/firmware.bin
```

---

## License

This repository and the `rvpc_hal` library are released under the **MIT License**. See [LICENSE](./LICENSE) for details.

- Official board photo (`docs/images/olimex-rvpc-board.jpg`): Olimex Ltd (CC BY-SA 4.0).
- Underlying silicon headers (`ch32v00x.h`): WCH `noneos-sdk` via `platform-ch32v`.

---

<div align="center">

## Support / Donate

Enjoying this project? Instead of buying me a coffee, please consider supporting **LÖSEV** (Foundation for Children with Leukemia) with a donation.

[Donate to LÖSEV (English)](https://www.losev.org.tr/en) &nbsp;•&nbsp; [Donate to LÖSEV (Direct Page — TR)](https://www.losev.org.tr/bagis)

</div>
