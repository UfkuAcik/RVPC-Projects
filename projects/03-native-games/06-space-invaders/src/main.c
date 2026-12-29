/*
 * 06-space-invaders - 4x8 alien formation, destructible bunkers, wave bass march
 * Controls: Left/Right or A/D move, Space fire, Enter start/retry
 * Clean-room MIT, zero floating-point math.
 */

#include <stdint.h>
#include "rvpc_hal.h"

#define A_ROWS 4
#define A_COLS 8

static uint16_t rng_state = 0x91C7u;
static uint16_t rng_next(void) {
    uint16_t x = rng_state;
    x ^= (uint16_t)(x << 7);
    x ^= (uint16_t)(x >> 9);
    x ^= (uint16_t)(x << 8);
    rng_state = x ? x : 0x2468u;
    return rng_state;
}

static uint8_t  aliens[A_ROWS]; /* 8 bits per row */
static int8_t   ax, ay, adir;
static uint8_t  anim, alive, step_t, march_idx;
static uint8_t  bunker[3][4];   /* 3 bunkers, 8x4 px each */
static int8_t   px;
static int8_t   shot_x, shot_y;
static uint8_t  shot_on;
static int8_t   bomb_x[2], bomb_y[2];
static uint8_t  bomb_on[2];
static uint16_t score;
static uint8_t  lives, wave, state;
static uint8_t  in_left, in_right, cmd_fire, cmd_start;

static const uint16_t march_notes[4] = { 165, 147, 131, 110 };

static void pump_io(void) {
    rvpc_key_event_t e;
    rvpc_buzzer_update();
    while (rvpc_ps2_poll(&e)) {
        uint8_t k = e.key, p = e.pressed;
        if (k == RVPC_KEY_LEFT  || k == 'a' || k == 'A') in_left  = p;
        if (k == RVPC_KEY_RIGHT || k == 'd' || k == 'D') in_right = p;
        if (k == ' ' && p) cmd_fire = 1;
        if ((k == RVPC_KEY_ENTER || k == 'r' || k == 'R') && p) cmd_start = 1;
    }
}

static void wait_frames(uint8_t n) {
    uint32_t t = rvpc_gfx_frame_count() + n;
    while ((int32_t)(rvpc_gfx_frame_count() - t) < 0) pump_io();
}

static void reset_wave(void) {
    for (int r = 0; r < A_ROWS; r++) aliens[r] = 0xFFu;
    ax = 12; ay = (int8_t)(10 + (wave < 3 ? wave * 2 : 4)); adir = 1;
    alive = A_ROWS * A_COLS;
    step_t = 0;
    shot_on = 0;
    bomb_on[0] = bomb_on[1] = 0;
    for (int b = 0; b < 3; b++) {
        bunker[b][0] = 0x7Eu;
        bunker[b][1] = 0xFFu;
        bunker[b][2] = 0xFFu;
        bunker[b][3] = 0xC3u;
    }
}

static void reset_game(void) {
    px = 60;
    score = 0;
    lives = 3;
    wave = 0;
    reset_wave();
    state = 1;
    cmd_start = cmd_fire = 0;
}

static void hit_bunker(int x, int y, uint8_t *hit) {
    for (int b = 0; b < 3; b++) {
        int bx = 22 + b * 36;
        if (x >= bx && x < bx + 8 && y >= 48 && y < 52) {
            int row = y - 48;
            uint8_t bit = (uint8_t)(0x80u >> (x - bx));
            if (bunker[b][row] & bit) {
                bunker[b][row] &= (uint8_t)~bit;
                *hit = 1;
            }
        }
    }
}

static void render(void) {
    rvpc_gfx_clear(0x00);
    rvpc_gfx_puts(2, 1, "SCR", RVPC_GFX_WHITE);
    rvpc_gfx_put_int(20, 1, score, RVPC_GFX_WHITE);
    rvpc_gfx_puts(58, 1, "W", RVPC_GFX_WHITE);
    rvpc_gfx_put_int(66, 1, wave + 1, RVPC_GFX_WHITE);
    rvpc_gfx_puts(88, 1, "L", RVPC_GFX_WHITE);
    rvpc_gfx_put_int(96, 1, lives, RVPC_GFX_WHITE);

    /* Aliens */
    for (int r = 0; r < A_ROWS; r++) {
        for (int c = 0; c < A_COLS; c++) {
            if (!((aliens[r] >> c) & 1u)) continue;
            int x = ax + c * 11;
            int y = ay + r * 7;
            rvpc_gfx_hline(x + 1, y, 5, RVPC_GFX_WHITE);
            rvpc_gfx_hline(x, y + 1, 7, RVPC_GFX_WHITE);
            rvpc_gfx_pixel(x + 2, y + 1, RVPC_GFX_BLACK);
            rvpc_gfx_pixel(x + 4, y + 1, RVPC_GFX_BLACK);
            if (anim) {
                rvpc_gfx_pixel(x, y + 2, RVPC_GFX_WHITE);
                rvpc_gfx_pixel(x + 6, y + 2, RVPC_GFX_WHITE);
            } else {
                rvpc_gfx_pixel(x + 1, y + 2, RVPC_GFX_WHITE);
                rvpc_gfx_pixel(x + 5, y + 2, RVPC_GFX_WHITE);
            }
        }
    }

    /* Bunkers */
    for (int b = 0; b < 3; b++) {
        int bx = 22 + b * 36;
        for (int ry = 0; ry < 4; ry++) {
            for (int rx = 0; rx < 8; rx++) {
                if (bunker[b][ry] & (0x80u >> rx)) rvpc_gfx_pixel(bx + rx, 48 + ry, RVPC_GFX_WHITE);
            }
        }
    }

    /* Player cannon */
    rvpc_gfx_fill_rect(px, 57, 9, 3, RVPC_GFX_WHITE);
    rvpc_gfx_fill_rect(px + 3, 55, 3, 2, RVPC_GFX_WHITE);
    rvpc_gfx_hline(0, 62, 128, RVPC_GFX_WHITE);

    if (shot_on) rvpc_gfx_vline(shot_x, shot_y, 3, RVPC_GFX_WHITE);
    for (int i = 0; i < 2; i++) {
        if (bomb_on[i]) rvpc_gfx_vline(bomb_x[i], bomb_y[i], 3, RVPC_GFX_WHITE);
    }

    if (state == 0) {
        rvpc_gfx_fill_rect(14, 22, 100, 22, RVPC_GFX_BLACK);
        rvpc_gfx_rect(14, 22, 100, 22, RVPC_GFX_WHITE);
        rvpc_gfx_puts(24, 26, "SPACE INVADERS", RVPC_GFX_WHITE);
        rvpc_gfx_puts(30, 35, "PRESS ENTER", RVPC_GFX_WHITE);
    } else if (state == 2) {
        rvpc_gfx_fill_rect(22, 22, 84, 22, RVPC_GFX_BLACK);
        rvpc_gfx_rect(22, 22, 84, 22, RVPC_GFX_WHITE);
        rvpc_gfx_puts(38, 26, "GAME OVER", RVPC_GFX_WHITE);
        rvpc_gfx_puts(30, 35, "ENTER RETRY", RVPC_GFX_WHITE);
    }
}

int main(void) {
    rvpc_hal_init();
    rng_state = (uint16_t)(rvpc_ticks() ^ 0x91C7u);

    for (;;) {
        if (state == 1) {
            if (in_left  && px > 2)   px -= 2;
            if (in_right && px < 117) px += 2;
            if (cmd_fire && !shot_on) {
                shot_on = 1; shot_x = (int8_t)(px + 4); shot_y = 53;
                rvpc_buzzer_tone(880, 20);
            }
            cmd_fire = cmd_start = 0;

            /* Move player shot */
            if (shot_on) {
                shot_y -= 3;
                uint8_t hit = 0;
                hit_bunker(shot_x, shot_y, &hit);
                if (hit) shot_on = 0;
                else if (shot_y < 8) shot_on = 0;
                else {
                    for (int r = 0; r < A_ROWS && shot_on; r++) {
                        for (int c = 0; c < A_COLS && shot_on; c++) {
                            if (!((aliens[r] >> c) & 1u)) continue;
                            int x = ax + c * 11, y = ay + r * 7;
                            if (shot_x >= x && shot_x <= x + 6 && shot_y >= y && shot_y <= y + 3) {
                                aliens[r] &= (uint8_t)~(1u << c);
                                alive--;
                                shot_on = 0;
                                score += (uint16_t)((A_ROWS - r) * 10);
                                rvpc_buzzer_tone(300, 35);
                            }
                        }
                    }
                }
            }

            /* Step aliens */
            uint8_t delay = (uint8_t)(alive > 4 ? (2 + (alive >> 1)) : 2);
            if (++step_t >= delay) {
                step_t = 0;
                anim ^= 1u;
                rvpc_buzzer_tone(march_notes[march_idx++ & 3u], 24);
                uint8_t edge = 0;
                for (int r = 0; r < A_ROWS; r++) {
                    for (int c = 0; c < A_COLS; c++) {
                        if (!((aliens[r] >> c) & 1u)) continue;
                        int nx = ax + c * 11 + adir * 3;
                        if (nx < 2 || nx > 119) edge = 1;
                    }
                }
                if (edge) { adir = -adir; ay += 2; }
                else ax += (int8_t)(adir * 3);

                /* Random alien bomb */
                for (int i = 0; i < 2; i++) {
                    if (!bomb_on[i] && (rng_next() & 3u) == 0) {
                        int c = rng_next() % A_COLS;
                        for (int r = A_ROWS - 1; r >= 0; r--) {
                            if ((aliens[r] >> c) & 1u) {
                                bomb_on[i] = 1;
                                bomb_x[i] = (int8_t)(ax + c * 11 + 3);
                                bomb_y[i] = (int8_t)(ay + r * 7 + 4);
                                break;
                            }
                        }
                    }
                }
                /* Check invasion */
                for (int r = 0; r < A_ROWS; r++) {
                    if (aliens[r] && (ay + r * 7 + 3) >= 48) state = 2;
                }
            }

            /* Move bombs */
            for (int i = 0; i < 2; i++) {
                if (!bomb_on[i]) continue;
                bomb_y[i] += 2;
                uint8_t hit = 0;
                hit_bunker(bomb_x[i], bomb_y[i], &hit);
                if (hit || bomb_y[i] > 61) bomb_on[i] = 0;
                else if (bomb_y[i] >= 55 && bomb_x[i] >= px && bomb_x[i] <= px + 8) {
                    bomb_on[i] = 0;
                    lives--;
                    rvpc_buzzer_tone(110, 220);
                    if (lives == 0) state = 2;
                }
            }

            if (alive == 0) { wave++; reset_wave(); rvpc_buzzer_tone(880, 120); }
        } else {
            if (cmd_start || cmd_fire) reset_game();
        }
        render();
        wait_frames(2);
    }
}
