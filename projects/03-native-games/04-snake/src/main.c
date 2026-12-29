/*
 * 04-snake - Classic Snake on a 30x13 grid (4x4 px cells)
 * Controls: Arrows or WASD, Enter to start/retry
 * Clean-room MIT, zero floating-point math.
 */

#include <stdint.h>
#include "rvpc_hal.h"

#define GW   30
#define GH   13
#define CS   4
#define OX   4
#define OY   10
#define MAXL 128

static uint16_t rng_state = 0x39A5u;
static uint16_t rng_next(void) {
    uint16_t x = rng_state;
    x ^= (uint16_t)(x << 7);
    x ^= (uint16_t)(x >> 9);
    x ^= (uint16_t)(x << 8);
    rng_state = x ? x : 0x6789u;
    return rng_state;
}

/* Packed coordinate (x:5 bits | y:4 bits) fits cleanly in uint16_t -> 256 bytes */
/* Better: uint8_t packed? GH=13, GW=30 -> 390 cells; use 2 arrays of 100 bytes = 200 bytes RAM */
#define CAP 96
static uint8_t sx[CAP];
static uint8_t sy[CAP];
static uint8_t head, len;
static int8_t  dir_x, dir_y, next_dx, next_dy;
static uint8_t ax, ay;
static uint16_t score, best;
static uint8_t state, cmd_start, tick;

static void pump_io(void) {
    rvpc_key_event_t e;
    rvpc_buzzer_update();
    while (rvpc_ps2_poll(&e)) {
        if (!e.pressed) continue;
        uint8_t k = e.key;
        if ((k == RVPC_KEY_UP    || k == 'w' || k == 'W') && dir_y == 0) { next_dx = 0;  next_dy = -1; }
        if ((k == RVPC_KEY_DOWN  || k == 's' || k == 'S') && dir_y == 0) { next_dx = 0;  next_dy =  1; }
        if ((k == RVPC_KEY_LEFT  || k == 'a' || k == 'A') && dir_x == 0) { next_dx = -1; next_dy =  0; }
        if ((k == RVPC_KEY_RIGHT || k == 'd' || k == 'D') && dir_x == 0) { next_dx =  1; next_dy =  0; }
        if (k == RVPC_KEY_ENTER || k == ' ' || k == 'r' || k == 'R') cmd_start = 1;
    }
}

static void wait_frames(uint8_t n) {
    uint32_t t = rvpc_gfx_frame_count() + n;
    while ((int32_t)(rvpc_gfx_frame_count() - t) < 0) pump_io();
}

static uint8_t hits_snake(uint8_t x, uint8_t y, uint8_t skip_tail) {
    uint8_t lim = skip_tail ? (uint8_t)(len - 1) : len;
    for (uint8_t i = 0; i < lim; i++) {
        uint8_t idx = (uint8_t)((head + CAP - i) % CAP);
        if (sx[idx] == x && sy[idx] == y) return 1;
    }
    return 0;
}

static void spawn_apple(void) {
    for (uint8_t tries = 0; tries < 64; tries++) {
        uint8_t x = (uint8_t)(rng_next() % GW);
        uint8_t y = (uint8_t)(rng_next() % GH);
        if (!hits_snake(x, y, 0)) { ax = x; ay = y; return; }
    }
    ax = 5; ay = 5;
}

static void reset_game(void) {
    len = 4;
    head = 3;
    for (uint8_t i = 0; i < len; i++) { sx[i] = (uint8_t)(6 + i); sy[i] = 6; }
    dir_x = 1; dir_y = 0;
    next_dx = 1; next_dy = 0;
    score = 0;
    tick = 0;
    spawn_apple();
    state = 1;
    cmd_start = 0;
}

static void render(void) {
    rvpc_gfx_clear(0x00);
    rvpc_gfx_puts(4, 2, "SCORE", RVPC_GFX_WHITE);
    rvpc_gfx_put_int(34, 2, score, RVPC_GFX_WHITE);
    rvpc_gfx_puts(74, 2, "BEST", RVPC_GFX_WHITE);
    rvpc_gfx_put_int(100, 2, best, RVPC_GFX_WHITE);
    rvpc_gfx_rect(OX - 1, OY - 1, GW * CS + 2, GH * CS + 2, RVPC_GFX_WHITE);

    /* Apple */
    int fx = OX + ax * CS, fy = OY + ay * CS;
    rvpc_gfx_pixel(fx + 1, fy, RVPC_GFX_WHITE);
    rvpc_gfx_hline(fx, fy + 1, 3, RVPC_GFX_WHITE);
    rvpc_gfx_hline(fx, fy + 2, 3, RVPC_GFX_WHITE);
    rvpc_gfx_pixel(fx + 1, fy + 3, RVPC_GFX_WHITE);

    /* Snake */
    for (uint8_t i = 0; i < len; i++) {
        uint8_t idx = (uint8_t)((head + CAP - i) % CAP);
        int x = OX + sx[idx] * CS;
        int y = OY + sy[idx] * CS;
        if (i == 0) rvpc_gfx_fill_rect(x, y, CS, CS, RVPC_GFX_WHITE);
        else rvpc_gfx_fill_rect(x, y, CS - 1, CS - 1, RVPC_GFX_WHITE);
    }

    if (state == 0) {
        rvpc_gfx_fill_rect(22, 22, 84, 22, RVPC_GFX_BLACK);
        rvpc_gfx_rect(22, 22, 84, 22, RVPC_GFX_WHITE);
        rvpc_gfx_puts(48, 26, "SNAKE", RVPC_GFX_WHITE);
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
    rng_state = (uint16_t)(rvpc_ticks() ^ 0x39A5u);

    for (;;) {
        if (state == 1) {
            cmd_start = 0;
            uint8_t spd = (uint8_t)(score < 160 ? (7 - score / 40) : 3);
            if (++tick >= spd) {
                tick = 0;
                dir_x = next_dx; dir_y = next_dy;
                int nx = (int)sx[head] + dir_x;
                int ny = (int)sy[head] + dir_y;
                if (nx < 0 || nx >= GW || ny < 0 || ny >= GH || hits_snake((uint8_t)nx, (uint8_t)ny, 1)) {
                    state = 2;
                    rvpc_buzzer_tone(120, 260);
                } else {
                    head = (uint8_t)((head + 1) % CAP);
                    sx[head] = (uint8_t)nx;
                    sy[head] = (uint8_t)ny;
                    if (nx == ax && ny == ay) {
                        if (len < CAP) len++;
                        score += 10;
                        if (score > best) best = score;
                        rvpc_buzzer_tone((uint16_t)(520 + (score & 63) * 8), 55);
                        spawn_apple();
                    }
                }
            }
        } else {
            if (cmd_start) reset_game();
        }
        render();
        wait_frames(1);
    }
}
