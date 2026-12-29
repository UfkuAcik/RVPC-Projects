/*
 * 11-meteor-dodge - 4-way starfighter dodging meteors & collecting crystals
 * Controls: Arrows or WASD, Enter retry
 * Clean-room MIT, zero floating-point math.
 */

#include <stdint.h>
#include "rvpc_hal.h"

static uint16_t rng_state = 0x8F23u;
static uint16_t rng_next(void) {
    uint16_t x = rng_state;
    x ^= (uint16_t)(x << 7);
    x ^= (uint16_t)(x >> 9);
    x ^= (uint16_t)(x << 8);
    rng_state = x ? x : 0x9966u;
    return rng_state;
}

typedef struct { int8_t x, y; uint8_t spd, sz; } meteor_t;

static int8_t   px, py;
static int8_t   cx, cy; /* bonus crystal */
static meteor_t ms[8];
static uint16_t score, best;
static uint8_t  combo, state;
static uint8_t  in_l, in_r, in_u, in_d, cmd_start;

static void pump_io(void) {
    rvpc_key_event_t e;
    rvpc_buzzer_update();
    while (rvpc_ps2_poll(&e)) {
        uint8_t k = e.key, p = e.pressed;
        if (k == RVPC_KEY_LEFT  || k == 'a' || k == 'A') in_l = p;
        if (k == RVPC_KEY_RIGHT || k == 'd' || k == 'D') in_r = p;
        if (k == RVPC_KEY_UP    || k == 'w' || k == 'W') in_u = p;
        if (k == RVPC_KEY_DOWN  || k == 's' || k == 'S') in_d = p;
        if ((k == RVPC_KEY_ENTER || k == ' ' || k == 'r' || k == 'R') && p) cmd_start = 1;
    }
}

static void wait_frames(uint8_t n) {
    uint32_t t = rvpc_gfx_frame_count() + n;
    while ((int32_t)(rvpc_gfx_frame_count() - t) < 0) pump_io();
}

static void spawn_crystal(void) {
    cx = (int8_t)(10 + (rng_next() % 108));
    cy = (int8_t)(12 + (rng_next() % 44));
}

static void spawn_meteor(int i, int8_t y) {
    ms[i].x = (int8_t)(4 + (rng_next() % 120));
    ms[i].y = y;
    ms[i].spd = (uint8_t)(1 + (rng_next() & 1u) + (score > 150 ? 1 : 0));
    ms[i].sz = (uint8_t)(2 + (rng_next() & 1u));
}

static void reset_game(void) {
    px = 64; py = 50;
    score = 0; combo = 0;
    for (int i = 0; i < 8; i++) spawn_meteor(i, (int8_t)(-(i * 9)));
    spawn_crystal();
    state = 1;
    cmd_start = 0;
}

static void render(void) {
    rvpc_gfx_clear(0x00);
    rvpc_gfx_puts(2, 1, "SCR", RVPC_GFX_WHITE);
    rvpc_gfx_put_int(20, 1, score, RVPC_GFX_WHITE);
    rvpc_gfx_puts(82, 1, "HI", RVPC_GFX_WHITE);
    rvpc_gfx_put_int(94, 1, best, RVPC_GFX_WHITE);
    rvpc_gfx_hline(0, 8, 128, RVPC_GFX_WHITE);

    /* Meteors */
    for (int i = 0; i < 8; i++) {
        if (ms[i].y >= 9 && ms[i].y < 63) {
            rvpc_gfx_fill_rect(ms[i].x, ms[i].y, ms[i].sz + 1, ms[i].sz + 1, RVPC_GFX_WHITE);
            rvpc_gfx_pixel(ms[i].x + 1, ms[i].y - 1, RVPC_GFX_WHITE);
        }
    }

    /* Blinking crystal diamond */
    if ((rvpc_gfx_frame_count() & 4u) == 0) {
        rvpc_gfx_pixel(cx, cy - 2, RVPC_GFX_WHITE);
        rvpc_gfx_hline(cx - 2, cy, 5, RVPC_GFX_WHITE);
        rvpc_gfx_pixel(cx, cy + 2, RVPC_GFX_WHITE);
        rvpc_gfx_vline(cx, cy - 1, 3, RVPC_GFX_WHITE);
    }

    /* Starfighter */
    rvpc_gfx_line(px, py - 3, px - 4, py + 3, RVPC_GFX_WHITE);
    rvpc_gfx_line(px, py - 3, px + 4, py + 3, RVPC_GFX_WHITE);
    rvpc_gfx_hline(px - 3, py + 2, 7, RVPC_GFX_WHITE);

    if (state == 0) {
        rvpc_gfx_fill_rect(14, 22, 100, 22, RVPC_GFX_BLACK);
        rvpc_gfx_rect(14, 22, 100, 22, RVPC_GFX_WHITE);
        rvpc_gfx_puts(24, 26, "METEOR DODGE", RVPC_GFX_WHITE);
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
    rng_state = (uint16_t)(rvpc_ticks() ^ 0x8F23u);

    for (;;) {
        if (state == 1) {
            cmd_start = 0;
            if (in_l && px > 5)   px -= 2;
            if (in_r && px < 122) px += 2;
            if (in_u && py > 13)  py -= 2;
            if (in_d && py < 59)  py += 2;

            score++;
            if (score > best) best = score;

            /* Crystal pickup */
            int cdx = px - cx, cdy = py - cy;
            if (cdx >= -5 && cdx <= 5 && cdy >= -5 && cdy <= 5) {
                combo++;
                score += 25;
                if (score > best) best = score;
                rvpc_buzzer_tone((uint16_t)(520 + (combo & 7u) * 90), 50);
                spawn_crystal();
            }

            /* Move & collide meteors */
            for (int i = 0; i < 8; i++) {
                ms[i].y += (int8_t)ms[i].spd;
                if (ms[i].y > 64) spawn_meteor(i, 8);
                int mx = ms[i].x, my = ms[i].y, sz = ms[i].sz;
                if (px + 2 >= mx && px - 2 <= mx + sz && py + 2 >= my && py - 2 <= my + sz) {
                    state = 2;
                    rvpc_buzzer_tone(105, 280);
                }
            }
        } else {
            if (cmd_start) reset_game();
        }
        render();
        wait_frames(2);
    }
}
