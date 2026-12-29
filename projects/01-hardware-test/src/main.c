/*
 * 01-hardware-test - Interactive RVPC hardware verification app
 * Tests VGA (640x480@60Hz), PS/2 Set-2 keyboard, and piezo buzzer via rvpc_hal.
 *
 * Pressing any key:
 *   - Plays a distinct musical note on the PC4 piezo buzzer
 *   - Blinks the matching letter/digit/symbol on screen (inverted video)
 *   - Special/unmapped keys blink the center crosshair
 *   - Updates Row 12 with key label, scancode, frequency, and live VGA HE tick
 *
 * License: MIT
 */

#include <rvpc_hal.h>

#define BLINK_FRAMES      36u   /* ~600 ms at 60 Hz */
#define BLINK_HALF_PERIOD 4u    /* toggle invert every 4 frames */

/* Blink timers for interactive rows 9 and 10 (cols 0..30) */
static uint8_t blink_rows[2][RVPC_VGA_COLS];
static uint8_t center_blink = 0u;

static void draw_static_pattern(void) {
    rvpc_vga_clear(' ');

    /* Outer border spanning full 31x15 grid */
    rvpc_vga_draw_box(0, 0, RVPC_VGA_ROWS, RVPC_VGA_COLS);

    /* Corner markers */
    rvpc_vga_puts(1, 1, "TL");
    rvpc_vga_puts(1, RVPC_VGA_COLS - 3, "TR");
    rvpc_vga_puts(RVPC_VGA_ROWS - 2, 1, "BL");
    rvpc_vga_puts(RVPC_VGA_ROWS - 2, RVPC_VGA_COLS - 3, "BR");

    /* Title */
    rvpc_vga_puts(1, 5, "RVPC HAL 640x480@60Hz");

    /* Column ruler (cols 1..29) */
    for (uint8_t c = 1u; c <= 29u; c++) {
        rvpc_vga_putc(2, c, (uint8_t)('0' + (c % 10u)));
    }

    /* Row 4: contrast blocks (alternating pairs of solid & blank) */
    for (uint8_t c = 2u; c <= 28u; c++) {
        rvpc_vga_putc(4, c, (((c - 2u) / 2u) % 2u == 0u) ? RVPC_GLYPH_SOLID : ' ');
    }

    /* Row 5: pixel sharpness patterns (VBARS, CHECKER, HBARS) */
    for (uint8_t c = 2u; c <= 9u; c++) {
        rvpc_vga_putc(5, c, RVPC_GLYPH_VBARS);
    }
    for (uint8_t c = 11u; c <= 19u; c++) {
        rvpc_vga_putc(5, c, RVPC_GLYPH_CHECKER);
    }
    for (uint8_t c = 21u; c <= 28u; c++) {
        rvpc_vga_putc(5, c, RVPC_GLYPH_HBARS);
    }

    /* Row 7: vertical center crosshair & arrows */
    rvpc_vga_puts(7, 4, "<<<");
    for (uint8_t c = 8u; c <= 14u; c++) {
        rvpc_vga_putc(7, c, '-');
    }
    rvpc_vga_putc(7, 15, RVPC_GLYPH_CROSS);
    for (uint8_t c = 16u; c <= 22u; c++) {
        rvpc_vga_putc(7, c, '-');
    }
    rvpc_vga_puts(7, 24, ">>>");

    /* Rows 9 & 10: interactive character grid */
    rvpc_vga_puts(9,  2, "ABCDEFGHIJKLMNOPQRSTUVWXYZ");
    rvpc_vga_puts(10, 2, "0123456789 !@#$%&*()-+=/?");

    /* Row 12: live timing readout until first keypress */
    rvpc_vga_puts(12, 2, "31x15 HE:----..---- PS2+BUZ");

    /* Row 13: instruction line between BL and BR */
    rvpc_vga_puts(13, 4, "PRESS PS/2 KEYS TO TEST");
}

static char upper_ascii(char ch) {
    if (ch >= 'a' && ch <= 'z') {
        return (char)(ch - ('a' - 'A'));
    }
    return ch;
}

static void trigger_key_blink(const rvpc_key_event_t *evt) {
    uint8_t matched = 0u;
    char target = upper_ascii(evt->ascii);

    if (target != 0 && target != ' ') {
        for (uint8_t r = 0u; r < 2u; r++) {
            uint8_t fb_row = (uint8_t)(9u + r);
            for (uint8_t c = 2u; c < RVPC_VGA_COLS - 1u; c++) {
                if ((char)rvpc_vga_get_char(fb_row, c) == target) {
                    blink_rows[r][c] = BLINK_FRAMES;
                    rvpc_vga_set_invert(fb_row, c, 1u);
                    matched = 1u;
                }
            }
        }
    }

    if (!matched) {
        center_blink = BLINK_FRAMES;
        rvpc_vga_set_invert(7, 15, 1u);
    }
}

static void update_key_status(const rvpc_key_event_t *evt, uint16_t freq) {
    rvpc_vga_timing_t t;
    rvpc_vga_get_timing(&t);

    /* Clear row 12 inside border */
    for (uint8_t c = 1u; c < RVPC_VGA_COLS - 1u; c++) {
        rvpc_vga_putc(12, c, ' ');
    }

    const char *label = 0;
    switch (evt->key) {
        case ' ':                label = "SPC"; break;
        case RVPC_KEY_ENTER:     label = "ENT"; break;
        case RVPC_KEY_BACKSPACE: label = "BS "; break;
        case RVPC_KEY_TAB:       label = "TAB"; break;
        case RVPC_KEY_ESC:       label = "ESC"; break;
        case RVPC_KEY_UP:        label = "UP "; break;
        case RVPC_KEY_DOWN:      label = "DN "; break;
        case RVPC_KEY_LEFT:      label = "LT "; break;
        case RVPC_KEY_RIGHT:     label = "RT "; break;
        case RVPC_KEY_DELETE:    label = "DEL"; break;
        case RVPC_KEY_HOME:      label = "HOM"; break;
        case RVPC_KEY_END:       label = "END"; break;
        default: break;
    }

    if (label) {
        rvpc_vga_printf(12, 1, "K:%s S:%02X %4uHz H:%4u",
                        label, (uint32_t)evt->scancode, (uint32_t)freq, (uint32_t)t.last_he);
    } else if (evt->ascii >= 0x21 && evt->ascii <= 0x7E) {
        rvpc_vga_printf(12, 1, "K:[%c] S:%02X %4uHz H:%4u",
                        (int)evt->ascii, (uint32_t)evt->scancode, (uint32_t)freq, (uint32_t)t.last_he);
    } else {
        rvpc_vga_printf(12, 1, "K:--- S:%02X %4uHz H:%4u",
                        (uint32_t)evt->scancode, (uint32_t)freq, (uint32_t)t.last_he);
    }
}

static void tick_blinks(void) {
    for (uint8_t r = 0u; r < 2u; r++) {
        uint8_t fb_row = (uint8_t)(9u + r);
        for (uint8_t c = 2u; c < RVPC_VGA_COLS - 1u; c++) {
            if (blink_rows[r][c] > 0u) {
                blink_rows[r][c]--;
                if (blink_rows[r][c] == 0u) {
                    rvpc_vga_set_invert(fb_row, c, 0u);
                } else {
                    uint8_t on = (uint8_t)(((blink_rows[r][c] / BLINK_HALF_PERIOD) & 1u) != 0u);
                    rvpc_vga_set_invert(fb_row, c, on);
                }
            }
        }
    }

    if (center_blink > 0u) {
        center_blink--;
        if (center_blink == 0u) {
            rvpc_vga_set_invert(7, 15, 0u);
        } else {
            uint8_t on = (uint8_t)(((center_blink / BLINK_HALF_PERIOD) & 1u) != 0u);
            rvpc_vga_set_invert(7, 15, on);
        }
    }
}

int main(void) {
    rvpc_hal_init();
    draw_static_pattern();

    uint32_t last_frame = rvpc_vga_frame_count();
    uint8_t  key_seen   = 0u;
    uint16_t last_min   = 0u;
    uint16_t last_max   = 0u;

    while (1) {
        /* Keep buzzer square-wave timing tight (non-blocking) */
        rvpc_buzzer_update();

        /* Process PS/2 keyboard events */
        rvpc_key_event_t evt;
        while (rvpc_ps2_poll(&evt)) {
            if (evt.pressed) {
                uint16_t freq = rvpc_buzzer_key_freq(evt.scancode, evt.ascii);
                rvpc_buzzer_tone(freq, 70u);
                trigger_key_blink(&evt);
                update_key_status(&evt, freq);
                key_seen = 1u;
            }
        }

        /* Run animations & timing readout once per 60 Hz frame */
        uint32_t frame = rvpc_vga_frame_count();
        if (frame != last_frame) {
            last_frame = frame;
            tick_blinks();

            if (!key_seen) {
                rvpc_vga_timing_t t;
                rvpc_vga_get_timing(&t);
                if (t.max_he != 0u && (t.min_he != last_min || t.max_he != last_max)) {
                    last_min = t.min_he;
                    last_max = t.max_he;
                    rvpc_vga_printf(12, 2, "31x15 HE:%4u..%4u PS2+BUZ",
                                    (uint32_t)t.min_he, (uint32_t)t.max_he);
                }
            }
        }
    }
}
