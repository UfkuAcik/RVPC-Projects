/*
 * 08-flappy-rvpc - Gravity & scrolling pipes arcade game
 * Controls: Space / Up / W flap, Enter retry
 * Clean-room MIT, zero floating-point math.
 */

#include <stdint.h>
#include "rvpc_hal.h"

static uint16_t rng_state = 0x2F8Au;
static uint16_t rng_next(void) {
    uint16_t x = rng_state;
    x ^= (uint16_t)(x << 7);
    x ^= (uint16_t)(x >> 9);
    x ^= (uint16_t)(x << 8);
    rng_state = x ? x : 0xABCDu;
    return rng_state;
}

typedef struct {
    int16_t x;
    uint8_t gap_y;
    uint8_t passed;
} pipe_t;

static int16_t  by, bvy; /* fixed-point x16 */
static pipe_t   pipes[3];
static uint16_t score, best;
static uint8_t  state, wing_anim, cmd_flap, cmd_start;

static void pump_io(void) {
    rvpc_key_event_t e;
    rvpc_buzzer_update();
    while (rvpc_ps2_poll(&e)) {
        if (!e.pressed) continue;
        uint8_t k = e.key;
        if (k == ' ' || k == RVPC_KEY_UP || k == 'w' || k == 'W') cmd_flap = 1;
        if (k == RVPC_KEY_ENTER || k == 'r' || k == 'R') cmd_start = 1;
    }
}

static void wait_frames(uint8_t n) {
    uint32_t t = rvpc_gfx_frame_count() + n;
    while ((int32_t)(rvpc_gfx_frame_count() - t) < 0) pump_io();
}

static void reset_game(void) {
    by = 28 << 4;
    bvy = -24;
    score = 0;
    for (int i = 0; i < 3; i++) {
        pipes[i].x = (int16_t)(128 + i * 48);
        pipes[i].gap_y = (uint8_t)(12 + (rng_next() % 26));
        pipes[i].passed = 0;
    }
    state = 1;
    cmd_flap = cmd_start = 0;
}

static void render(void) {
    rvpc_gfx_clear(0x00);
    /* Ground strip */
    rvpc_gfx_hline(0, 61, 128, RVPC_GFX_WHITE);
    rvpc_gfx_hline(0, 63, 128, RVPC_GFX_WHITE);

    /* Pipes */
    for (int i = 0; i < 3; i++) {
        int px = pipes[i].x;
        int gy = pipes[i].gap_y;
        int gh = 20;
        if (px > -12 && px < 128) {
            rvpc_gfx_fill_rect(px, 0, 10, gy, RVPC_GFX_WHITE);
            rvpc_gfx_fill_rect(px - 1, gy - 2, 12, 2, RVPC_GFX_WHITE);
            rvpc_gfx_fill_rect(px, gy + gh, 10, 61 - (gy + gh), RVPC_GFX_WHITE);
            rvpc_gfx_fill_rect(px - 1, gy + gh, 12, 2, RVPC_GFX_WHITE);
        }
    }

    /* Bird sprite at x=24 */
    int py = by >> 4;
    rvpc_gfx_fill_rect(22, py - 2, 6, 4, RVPC_GFX_WHITE);
    rvpc_gfx_pixel(26, py - 1, RVPC_GFX_BLACK); /* eye */
    rvpc_gfx_pixel(28, py, RVPC_GFX_WHITE);     /* beak */
    if (wing_anim) rvpc_gfx_hline(21, py - 3, 4, RVPC_GFX_WHITE);
    else           rvpc_gfx_hline(21, py + 2, 4, RVPC_GFX_WHITE);

    /* HUD */
    rvpc_gfx_fill_rect(2, 1, 56, 7, RVPC_GFX_BLACK);
    rvpc_gfx_puts(2, 1, "S", RVPC_GFX_WHITE);
    rvpc_gfx_put_int(10, 1, score, RVPC_GFX_WHITE);
    rvpc_gfx_puts(30, 1, "HI", RVPC_GFX_WHITE);
    rvpc_gfx_put_int(42, 1, best, RVPC_GFX_WHITE);

    if (state == 0) {
        rvpc_gfx_fill_rect(20, 20, 88, 22, RVPC_GFX_BLACK);
        rvpc_gfx_rect(20, 20, 88, 22, RVPC_GFX_WHITE);
        rvpc_gfx_puts(32, 24, "FLAPPY RVPC", RVPC_GFX_WHITE);
        rvpc_gfx_puts(30, 33, "SPACE FLAP", RVPC_GFX_WHITE);
    } else if (state == 2) {
        rvpc_gfx_fill_rect(22, 20, 84, 22, RVPC_GFX_BLACK);
        rvpc_gfx_rect(22, 20, 84, 22, RVPC_GFX_WHITE);
        rvpc_gfx_puts(38, 24, "GAME OVER", RVPC_GFX_WHITE);
        rvpc_gfx_puts(30, 33, "SPACE RETRY", RVPC_GFX_WHITE);
    }
}

int main(void) {
    rvpc_hal_init();
    rng_state = (uint16_t)(rvpc_ticks() ^ 0x2F8Au);

    for (;;) {
        if (state == 1) {
            wing_anim = (uint8_t)((rvpc_gfx_frame_count() >> 2) & 1u);
            if (cmd_flap) {
                bvy = -28;
                cmd_flap = 0;
                rvpc_buzzer_tone(580, 22);
            }
            cmd_start = 0;

            bvy += 3;
            if (bvy > 48) bvy = 48;
            by += bvy;
            int py = by >> 4;
            if (py < 2) { by = 2 << 4; bvy = 0; }
            if (py >= 59) { state = 2; rvpc_buzzer_tone(120, 240); }

            for (int i = 0; i < 3; i++) {
                pipes[i].x -= 1;
                if (pipes[i].x < -12) {
                    int16_t maxx = pipes[0].x;
                    if (pipes[1].x > maxx) maxx = pipes[1].x;
                    if (pipes[2].x > maxx) maxx = pipes[2].x;
                    pipes[i].x = (int16_t)(maxx + 48);
                    pipes[i].gap_y = (uint8_t)(12 + (rng_next() % 26));
                    pipes[i].passed = 0;
                }
                if (!pipes[i].passed && pipes[i].x + 10 < 22) {
                    pipes[i].passed = 1;
                    score++;
                    if (score > best) best = score;
                    rvpc_buzzer_tone(840, 35);
                }
                if (27 >= pipes[i].x && 22 <= pipes[i].x + 9) {
                    if (py - 2 < pipes[i].gap_y || py + 1 > pipes[i].gap_y + 20) {
                        state = 2;
                        rvpc_buzzer_tone(110, 240);
                    }
                }
            }
        } else {
            if (cmd_flap || cmd_start) reset_game();
        }
        render();
        wait_frames(2);
    }
}
