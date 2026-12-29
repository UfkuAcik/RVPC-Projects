/*
 * 02-chip8-emulator - Monochrome CHIP-8 Emulator for Olimex RVPC (CH32V003)
 *
 * Full 35-opcode CHIP-8 VM:
 *   - 64x32 display scaled 2x2 full-screen on 128x64 rvpc_gfx VGA
 *   - Flash ROM read + 64-entry SRAM write-overlay (supports ROMs up to 3.5 KB)
 *   - 60 Hz delay & sound timers (drives PC4 piezo buzzer)
 *   - PS/2 hex pad (1234/QWER/ASDF/ZXCV) + Arrows/WASD/Space aliases
 *   - Built-in ROM selector menu (UP/DOWN + ENTER, ESC returns to menu)
 *
 * License: MIT
 */

#include <rvpc_hal.h>
#include "chip8_roms.h"

#define C8_W          64u
#define C8_H          32u
#define C8_STACK_MAX  12u
#define C8_PATCH_MAX  32u
#define C8_INSNS_PER_FRAME 12u

/* Standard 80-byte CHIP-8 hexadecimal fontset (0..F, 4x5 pixels) */
static const uint8_t c8_font[80] = {
    0xF0, 0x90, 0x90, 0x90, 0xF0, /* 0 */
    0x20, 0x60, 0x20, 0x20, 0x70, /* 1 */
    0xF0, 0x10, 0xF0, 0x80, 0xF0, /* 2 */
    0xF0, 0x10, 0xF0, 0x10, 0xF0, /* 3 */
    0x90, 0x90, 0xF0, 0x10, 0x10, /* 4 */
    0xF0, 0x80, 0xF0, 0x10, 0xF0, /* 5 */
    0xF0, 0x80, 0xF0, 0x90, 0xF0, /* 6 */
    0xF0, 0x10, 0x20, 0x40, 0x40, /* 7 */
    0xF0, 0x90, 0xF0, 0x90, 0xF0, /* 8 */
    0xF0, 0x90, 0xF0, 0x10, 0xF0, /* 9 */
    0xF0, 0x90, 0xF0, 0x90, 0x90, /* A */
    0xE0, 0x90, 0xE0, 0x90, 0xE0, /* B */
    0xF0, 0x80, 0x80, 0x80, 0xF0, /* C */
    0xE0, 0x90, 0x90, 0x90, 0xE0, /* D */
    0xF0, 0x80, 0xF0, 0x80, 0xF0, /* E */
    0xF0, 0x80, 0xF0, 0x80, 0x80  /* F */
};

/* Compact RAM write-overlay (avoids needing 4 KB RAM on a 2 KB MCU) */
typedef struct __attribute__((packed)) {
    uint16_t addr;
    uint8_t  val;
} c8_patch_t;

static const uint8_t *cur_rom      = 0;
static uint16_t       cur_rom_size = 0u;
static uint8_t        V[16];
static uint16_t       I_reg        = 0u;
static uint16_t       pc_reg       = 0x200u;
static uint16_t       stack[C8_STACK_MAX];
static uint8_t        sp           = 0u;
static uint8_t        dt           = 0u;
static uint8_t        st           = 0u;
static uint16_t       keys         = 0u; /* bitmask for hex keys 0x0..0xF */
static uint8_t        c8_fb[C8_H][8];    /* 64x32 = 256 bytes */
static uint8_t        fb_dirty     = 1u;
static c8_patch_t     patches[C8_PATCH_MAX];
static uint8_t        patch_cnt    = 0u;
static uint32_t       rng_state    = 0x13579BDFu;
static uint8_t        wait_key_reg = 0xFFu;

/* Map each 4-bit nibble to its 8-bit 2x-horizontal-doubled byte */
static const uint8_t dbl_lut[16] = {
    0x00, 0x03, 0x0C, 0x0F, 0x30, 0x33, 0x3C, 0x3F,
    0xC0, 0xC3, 0xCC, 0xCF, 0xF0, 0xF3, 0xFC, 0xFF
};

static uint8_t c8_rand(void) {
    rng_state = rng_state * 1664525u + 1013904223u;
    return (uint8_t)(rng_state >> 24);
}

static uint8_t c8_read(uint16_t addr) {
    addr &= 0x0FFFu;
    for (int i = (int)patch_cnt - 1; i >= 0; i--) {
        if (patches[i].addr == addr) {
            return patches[i].val;
        }
    }
    if (addr < 80u) {
        return c8_font[addr];
    }
    if (addr >= 0x200u && (uint32_t)(addr - 0x200u) < cur_rom_size) {
        return cur_rom[addr - 0x200u];
    }
    return 0u;
}

static void c8_write(uint16_t addr, uint8_t val) {
    addr &= 0x0FFFu;
    for (uint8_t i = 0u; i < patch_cnt; i++) {
        if (patches[i].addr == addr) {
            patches[i].val = val;
            return;
        }
    }
    if (patch_cnt < C8_PATCH_MAX) {
        patches[patch_cnt].addr = addr;
        patches[patch_cnt].val  = val;
        patch_cnt++;
    } else {
        patches[0].addr = addr;
        patches[0].val  = val;
    }
}

static void c8_clear_fb(void) {
    for (uint8_t y = 0u; y < C8_H; y++) {
        for (uint8_t x = 0u; x < 8u; x++) {
            c8_fb[y][x] = 0u;
        }
    }
    fb_dirty = 1u;
}

static void c8_reset(uint8_t rom_idx) {
    cur_rom      = chip8_rom_list[rom_idx].data;
    cur_rom_size = chip8_rom_list[rom_idx].size;
    for (uint8_t i = 0u; i < 16u; i++) V[i] = 0u;
    I_reg        = 0u;
    pc_reg       = 0x200u;
    sp           = 0u;
    dt           = 0u;
    st           = 0u;
    patch_cnt    = 0u;
    wait_key_reg = 0xFFu;
    rng_state   ^= rvpc_ticks();
    c8_clear_fb();
    rvpc_buzzer_stop();
}

static void c8_blit_2x(void) {
    if (!fb_dirty) return;
    fb_dirty = 0u;
    for (uint8_t y = 0u; y < C8_H; y++) {
        uint8_t *dst0 = rvpc_gfx_fb[y * 2u];
        uint8_t *dst1 = rvpc_gfx_fb[y * 2u + 1u];
        const uint8_t *src = c8_fb[y];
        for (uint8_t b = 0u; b < 8u; b++) {
            uint8_t v = src[b];
            uint8_t hi = dbl_lut[v >> 4];
            uint8_t lo = dbl_lut[v & 0x0Fu];
            dst0[b * 2u]      = hi;
            dst0[b * 2u + 1u] = lo;
            dst1[b * 2u]      = hi;
            dst1[b * 2u + 1u] = lo;
        }
    }
}

static void c8_step(void) {
    if (wait_key_reg != 0xFFu) {
        for (uint8_t k = 0u; k < 16u; k++) {
            if ((keys >> k) & 1u) {
                V[wait_key_reg] = k;
                wait_key_reg = 0xFFu;
                break;
            }
        }
        return;
    }

    uint16_t op = (uint16_t)(((uint16_t)c8_read(pc_reg) << 8) | c8_read((uint16_t)(pc_reg + 1u)));
    pc_reg = (uint16_t)((pc_reg + 2u) & 0x0FFFu);

    uint16_t nnn = op & 0x0FFFu;
    uint8_t  nn  = (uint8_t)(op & 0xFFu);
    uint8_t  n   = (uint8_t)(op & 0x0Fu);
    uint8_t  x   = (uint8_t)((op >> 8) & 0x0Fu);
    uint8_t  y   = (uint8_t)((op >> 4) & 0x0Fu);

    switch (op >> 12) {
        case 0x0:
            if (op == 0x00E0u) {
                c8_clear_fb();
            } else if (op == 0x00EEu && sp > 0u) {
                pc_reg = stack[--sp];
            }
            break;
        case 0x1:
            pc_reg = nnn;
            break;
        case 0x2:
            if (sp < C8_STACK_MAX) {
                stack[sp++] = pc_reg;
            }
            pc_reg = nnn;
            break;
        case 0x3:
            if (V[x] == nn) pc_reg = (uint16_t)((pc_reg + 2u) & 0x0FFFu);
            break;
        case 0x4:
            if (V[x] != nn) pc_reg = (uint16_t)((pc_reg + 2u) & 0x0FFFu);
            break;
        case 0x5:
            if (n == 0u && V[x] == V[y]) pc_reg = (uint16_t)((pc_reg + 2u) & 0x0FFFu);
            break;
        case 0x6:
            V[x] = nn;
            break;
        case 0x7:
            V[x] = (uint8_t)(V[x] + nn);
            break;
        case 0x8:
            switch (n) {
                case 0x0: V[x] = V[y]; break;
                case 0x1: V[x] |= V[y]; break;
                case 0x2: V[x] &= V[y]; break;
                case 0x3: V[x] ^= V[y]; break;
                case 0x4: {
                    uint16_t sum = (uint16_t)V[x] + V[y];
                    V[x] = (uint8_t)sum;
                    V[0xF] = (sum > 0xFFu) ? 1u : 0u;
                    break;
                }
                case 0x5: {
                    uint8_t nb = (V[x] >= V[y]) ? 1u : 0u;
                    V[x] = (uint8_t)(V[x] - V[y]);
                    V[0xF] = nb;
                    break;
                }
                case 0x6: {
                    uint8_t lsb = (uint8_t)(V[x] & 1u);
                    V[x] >>= 1;
                    V[0xF] = lsb;
                    break;
                }
                case 0x7: {
                    uint8_t nb = (V[y] >= V[x]) ? 1u : 0u;
                    V[x] = (uint8_t)(V[y] - V[x]);
                    V[0xF] = nb;
                    break;
                }
                case 0xE: {
                    uint8_t msb = (uint8_t)((V[x] >> 7) & 1u);
                    V[x] <<= 1;
                    V[0xF] = msb;
                    break;
                }
                default: break;
            }
            break;
        case 0x9:
            if (n == 0u && V[x] != V[y]) pc_reg = (uint16_t)((pc_reg + 2u) & 0x0FFFu);
            break;
        case 0xA:
            I_reg = nnn;
            break;
        case 0xB:
            pc_reg = (uint16_t)((nnn + V[0]) & 0x0FFFu);
            break;
        case 0xC:
            V[x] = (uint8_t)(c8_rand() & nn);
            break;
        case 0xD: {
            uint8_t vx = (uint8_t)(V[x] & 63u);
            uint8_t vy = (uint8_t)(V[y] & 31u);
            V[0xF] = 0u;
            for (uint8_t row = 0u; row < n; row++) {
                uint8_t py = (uint8_t)(vy + row);
                if (py >= C8_H) break;
                uint8_t spr = c8_read((uint16_t)(I_reg + row));
                for (uint8_t col = 0u; col < 8u; col++) {
                    if ((spr >> (7u - col)) & 1u) {
                        uint8_t px = (uint8_t)(vx + col);
                        if (px >= C8_W) continue;
                        uint8_t *cell = &c8_fb[py][px >> 3];
                        uint8_t mask = (uint8_t)(0x80u >> (px & 7u));
                        if (*cell & mask) V[0xF] = 1u;
                        *cell ^= mask;
                    }
                }
            }
            fb_dirty = 1u;
            break;
        }
        case 0xE:
            if (nn == 0x9Eu) {
                if ((keys >> (V[x] & 0x0Fu)) & 1u) pc_reg = (uint16_t)((pc_reg + 2u) & 0x0FFFu);
            } else if (nn == 0xA1u) {
                if (((keys >> (V[x] & 0x0Fu)) & 1u) == 0u) pc_reg = (uint16_t)((pc_reg + 2u) & 0x0FFFu);
            }
            break;
        case 0xF:
            switch (nn) {
                case 0x07: V[x] = dt; break;
                case 0x0A: wait_key_reg = x; break;
                case 0x15: dt = V[x]; break;
                case 0x18: st = V[x]; break;
                case 0x1E: I_reg = (uint16_t)((I_reg + V[x]) & 0x0FFFu); break;
                case 0x29: I_reg = (uint16_t)((V[x] & 0x0Fu) * 5u); break;
                case 0x33:
                    c8_write(I_reg, (uint8_t)(V[x] / 100u));
                    c8_write((uint16_t)(I_reg + 1u), (uint8_t)((V[x] / 10u) % 10u));
                    c8_write((uint16_t)(I_reg + 2u), (uint8_t)(V[x] % 10u));
                    break;
                case 0x55:
                    for (uint8_t i = 0u; i <= x; i++) c8_write((uint16_t)(I_reg + i), V[i]);
                    break;
                case 0x65:
                    for (uint8_t i = 0u; i <= x; i++) V[i] = c8_read((uint16_t)(I_reg + i));
                    break;
                default: break;
            }
            break;
        default: break;
    }
}

/* Map PS/2 key event to CHIP-8 hex keypad bit (returns 0xFF if unmapped) */
static uint8_t map_ps2_to_c8(const rvpc_key_event_t *evt) {
    switch (evt->key) {
        case '1': return 0x1u;
        case '2': case RVPC_KEY_UP:    return 0x2u;
        case '3': return 0x3u;
        case '4': return 0xCu;
        case 'q': case 'Q': return 0x4u;
        case 'w': case 'W': return 0x2u;
        case 'e': case 'E': return 0x6u;
        case 'r': case 'R': return 0xDu;
        case 'a': case 'A': case RVPC_KEY_LEFT:  return 0x4u;
        case 's': case 'S': case RVPC_KEY_DOWN:  return 0x8u;
        case 'd': case 'D': case RVPC_KEY_RIGHT: return 0x6u;
        case 'f': case 'F': return 0xEu;
        case 'z': case 'Z': return 0xAu;
        case 'x': case 'X': return 0x0u;
        case 'c': case 'C': return 0xBu;
        case 'v': case 'V': return 0xFu;
        case ' ': return 0x5u;
        default:  return 0xFFu;
    }
}

static void draw_menu(uint8_t sel) {
    rvpc_gfx_clear(0x00u);
    rvpc_gfx_rect(0, 0, 128, 64, RVPC_GFX_WHITE);
    rvpc_gfx_fill_rect(1, 1, 126, 9, RVPC_GFX_WHITE);
    rvpc_gfx_puts(18, 3, "RVPC CHIP-8 EMULATOR", RVPC_GFX_BLACK);

    for (uint8_t i = 0u; i < CHIP8_ROM_COUNT; i++) {
        int y = 14 + i * 8;
        if (i == sel) {
            rvpc_gfx_fill_rect(8, y - 1, 112, 7, RVPC_GFX_WHITE);
            rvpc_gfx_puts(12, y, ">", RVPC_GFX_BLACK);
            rvpc_gfx_puts(20, y, chip8_rom_list[i].name, RVPC_GFX_BLACK);
        } else {
            rvpc_gfx_puts(20, y, chip8_rom_list[i].name, RVPC_GFX_WHITE);
        }
    }
    rvpc_gfx_puts(8, 56, "ARROWS+ENTER  ESC:MENU", RVPC_GFX_WHITE);
}

int main(void) {
    rvpc_hal_init();

    uint8_t mode = 0u; /* 0 = menu, 1 = running ROM */
    uint8_t sel  = 0u;
    draw_menu(sel);

    uint32_t last_frame = rvpc_gfx_frame_count();
    uint8_t  buzz_on    = 0u;

    while (1) {
        rvpc_buzzer_update();

        rvpc_key_event_t evt;
        while (rvpc_ps2_poll(&evt)) {
            if (mode == 0u) {
                if (!evt.pressed) continue;
                if (evt.key == RVPC_KEY_UP || evt.key == 'w' || evt.key == 'W') {
                    sel = (sel == 0u) ? (uint8_t)(CHIP8_ROM_COUNT - 1u) : (uint8_t)(sel - 1u);
                    rvpc_buzzer_tone(660u, 25u);
                    draw_menu(sel);
                } else if (evt.key == RVPC_KEY_DOWN || evt.key == 's' || evt.key == 'S') {
                    sel = (uint8_t)((sel + 1u) % CHIP8_ROM_COUNT);
                    rvpc_buzzer_tone(520u, 25u);
                    draw_menu(sel);
                } else if (evt.key == RVPC_KEY_ENTER || evt.key == ' ') {
                    rvpc_buzzer_tone(880u, 45u);
                    c8_reset(sel);
                    keys = 0u;
                    mode = 1u;
                }
            } else {
                if (evt.pressed && evt.key == RVPC_KEY_ESC) {
                    rvpc_buzzer_stop();
                    buzz_on = 0u;
                    keys = 0u;
                    mode = 0u;
                    draw_menu(sel);
                    continue;
                }
                uint8_t ck = map_ps2_to_c8(&evt);
                if (ck != 0xFFu) {
                    if (evt.pressed) keys |= (uint16_t)(1u << ck);
                    else             keys &= (uint16_t)(~(1u << ck));
                }
            }
        }

        uint32_t frame = rvpc_gfx_frame_count();
        if (frame != last_frame) {
            last_frame = frame;
            if (mode == 1u) {
                for (uint8_t i = 0u; i < C8_INSNS_PER_FRAME; i++) {
                    c8_step();
                }
                if (dt > 0u) dt--;
                if (st > 0u) {
                    st--;
                    if (!buzz_on) {
                        rvpc_buzzer_tone(440u, 40u);
                        buzz_on = 1u;
                    } else if (!rvpc_buzzer_is_playing()) {
                        rvpc_buzzer_tone(440u, 40u);
                    }
                } else if (buzz_on) {
                    rvpc_buzzer_stop();
                    buzz_on = 0u;
                }
                c8_blit_2x();
            }
        }
    }
}
