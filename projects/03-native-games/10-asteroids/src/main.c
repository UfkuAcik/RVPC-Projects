/*
 * 10-asteroids - Vector Asteroids with 16-angle integer LUT & splitting rocks
 * Controls: Left/Right or A/D rotate, Up/W thrust, Space fire, Enter retry
 * Clean-room MIT, zero floating-point math.
 */

#include <stdint.h>
#include "rvpc_hal.h"

/* 16-angle sin/cos LUT scaled by 16 */
static const int8_t sin16[16] = {
      0,   6,  11,  15,  16,  15,  11,   6,
      0,  -6, -11, -15, -16, -15, -11,  -6
};
static const int8_t cos16[16] = {
     16,  15,  11,   6,   0,  -6, -11, -15,
    -16, -15, -11,  -6,   0,   6,  11,  15
};

static uint16_t rng_state = 0x62E9u;
static uint16_t rng_next(void) {
    uint16_t x = rng_state;
    x ^= (uint16_t)(x << 7);
    x ^= (uint16_t)(x >> 9);
    x ^= (uint16_t)(x << 8);
    rng_state = x ? x : 0xBEEFu;
    return rng_state;
}

typedef struct { int16_t x, y; int8_t vx, vy; uint8_t size; } rock_t;
typedef struct { int16_t x, y; int8_t vx, vy; uint8_t life; } bullet_t;

static int16_t  sx, sy, svx, svy; /* fixed x16 */
static uint8_t  sang, lives, state, invuln;
static uint16_t score;
static rock_t   rocks[8];
static bullet_t bullets[4];
static uint8_t  in_l, in_r, in_u, cmd_fire, cmd_start, fire_cd;

static void pump_io(void) {
    rvpc_key_event_t e;
    rvpc_buzzer_update();
    while (rvpc_ps2_poll(&e)) {
        uint8_t k = e.key, p = e.pressed;
        if (k == RVPC_KEY_LEFT  || k == 'a' || k == 'A') in_l = p;
        if (k == RVPC_KEY_RIGHT || k == 'd' || k == 'D') in_r = p;
        if (k == RVPC_KEY_UP    || k == 'w' || k == 'W') in_u = p;
        if (k == ' ' && p) cmd_fire = 1;
        if ((k == RVPC_KEY_ENTER || k == 'r' || k == 'R') && p) cmd_start = 1;
    }
}

static void wait_frames(uint8_t n) {
    uint32_t t = rvpc_gfx_frame_count() + n;
    while ((int32_t)(rvpc_gfx_frame_count() - t) < 0) pump_io();
}

static void spawn_wave(void) {
    for (int i = 0; i < 8; i++) rocks[i].size = 0;
    for (int i = 0; i < 4; i++) {
        rocks[i].size = 2; /* large */
        rocks[i].x = (int16_t)(((i & 1) ? 16 : 112) << 4);
        rocks[i].y = (int16_t)(((i & 2) ? 14 : 52) << 4);
        rocks[i].vx = (int8_t)((int)(rng_next() % 17) - 8);
        rocks[i].vy = (int8_t)((int)(rng_next() % 17) - 8);
        if (rocks[i].vx == 0 && rocks[i].vy == 0) rocks[i].vx = 6;
    }
}

static void reset_game(void) {
    sx = 64 << 4; sy = 32 << 4; svx = svy = 0; sang = 12;
    lives = 3; score = 0; invuln = 30;
    for (int i = 0; i < 4; i++) bullets[i].life = 0;
    spawn_wave();
    state = 1;
    cmd_start = cmd_fire = 0;
}

static void wrap_pos(int16_t *x, int16_t *y) {
    if (*x < 0) *x += (128 << 4);
    if (*x >= (128 << 4)) *x -= (128 << 4);
    if (*y < 0) *y += (64 << 4);
    if (*y >= (64 << 4)) *y -= (64 << 4);
}

static void draw_rock(const rock_t *r) {
    int cx = r->x >> 4, cy = r->y >> 4;
    int rad = r->size == 2 ? 6 : 3;
    rvpc_gfx_line(cx - rad, cy - 1, cx - 1, cy - rad, RVPC_GFX_WHITE);
    rvpc_gfx_line(cx - 1, cy - rad, cx + rad, cy - 1, RVPC_GFX_WHITE);
    rvpc_gfx_line(cx + rad, cy - 1, cx + 1, cy + rad, RVPC_GFX_WHITE);
    rvpc_gfx_line(cx + 1, cy + rad, cx - rad, cy + 1, RVPC_GFX_WHITE);
    rvpc_gfx_line(cx - rad, cy + 1, cx - rad, cy - 1, RVPC_GFX_WHITE);
}

static void render(void) {
    rvpc_gfx_clear(0x00);
    rvpc_gfx_puts(2, 1, "SCR", RVPC_GFX_WHITE);
    rvpc_gfx_put_int(20, 1, score, RVPC_GFX_WHITE);
    rvpc_gfx_puts(92, 1, "L", RVPC_GFX_WHITE);
    rvpc_gfx_put_int(100, 1, lives, RVPC_GFX_WHITE);

    for (int i = 0; i < 8; i++) if (rocks[i].size) draw_rock(&rocks[i]);
    for (int i = 0; i < 4; i++) {
        if (bullets[i].life) rvpc_gfx_pixel(bullets[i].x >> 4, bullets[i].y >> 4, RVPC_GFX_WHITE);
    }

    if (state == 1 && (invuln == 0 || (invuln & 2) == 0)) {
        int cx = sx >> 4, cy = sy >> 4;
        int nx = cx + ((cos16[sang] * 5) >> 4);
        int ny = cy + ((sin16[sang] * 5) >> 4);
        int lx = cx + ((cos16[(sang + 6) & 15] * 4) >> 4);
        int ly = cy + ((sin16[(sang + 6) & 15] * 4) >> 4);
        int rx = cx + ((cos16[(sang + 10) & 15] * 4) >> 4);
        int ry = cy + ((sin16[(sang + 10) & 15] * 4) >> 4);
        rvpc_gfx_line(nx, ny, lx, ly, RVPC_GFX_WHITE);
        rvpc_gfx_line(nx, ny, rx, ry, RVPC_GFX_WHITE);
        rvpc_gfx_line(lx, ly, rx, ry, RVPC_GFX_WHITE);
    }

    if (state == 0) {
        rvpc_gfx_fill_rect(20, 20, 88, 22, RVPC_GFX_BLACK);
        rvpc_gfx_rect(20, 20, 88, 22, RVPC_GFX_WHITE);
        rvpc_gfx_puts(38, 24, "ASTEROIDS", RVPC_GFX_WHITE);
        rvpc_gfx_puts(30, 33, "PRESS ENTER", RVPC_GFX_WHITE);
    } else if (state == 2) {
        rvpc_gfx_fill_rect(22, 20, 84, 22, RVPC_GFX_BLACK);
        rvpc_gfx_rect(22, 20, 84, 22, RVPC_GFX_WHITE);
        rvpc_gfx_puts(38, 24, "GAME OVER", RVPC_GFX_WHITE);
        rvpc_gfx_puts(30, 33, "ENTER RETRY", RVPC_GFX_WHITE);
    }
}

int main(void) {
    rvpc_hal_init();
    rng_state = (uint16_t)(rvpc_ticks() ^ 0x62E9u);

    for (;;) {
        if (state == 1) {
            if (in_l) sang = (uint8_t)((sang + 15) & 15u);
            if (in_r) sang = (uint8_t)((sang + 1) & 15u);
            if (in_u) {
                svx += (int16_t)(cos16[sang] >> 2);
                svy += (int16_t)(sin16[sang] >> 2);
            }
            /* Gentle drag + velocity clamp */
            svx = (int16_t)(svx - (svx >> 5));
            svy = (int16_t)(svy - (svy >> 5));
            sx += svx; sy += svy;
            wrap_pos(&sx, &sy);
            if (invuln) invuln--;

            if (fire_cd) fire_cd--;
            if (cmd_fire && !fire_cd) {
                for (int i = 0; i < 4; i++) {
                    if (!bullets[i].life) {
                        bullets[i].life = 28;
                        bullets[i].x = sx; bullets[i].y = sy;
                        bullets[i].vx = (int8_t)(cos16[sang] * 3);
                        bullets[i].vy = (int8_t)(sin16[sang] * 3);
                        fire_cd = 6;
                        rvpc_buzzer_tone(920, 18);
                        break;
                    }
                }
            }
            cmd_fire = cmd_start = 0;

            for (int i = 0; i < 4; i++) {
                if (!bullets[i].life) continue;
                bullets[i].life--;
                bullets[i].x += bullets[i].vx;
                bullets[i].y += bullets[i].vy;
                wrap_pos(&bullets[i].x, &bullets[i].y);
            }

            uint8_t active_rocks = 0;
            for (int i = 0; i < 8; i++) {
                if (!rocks[i].size) continue;
                active_rocks++;
                rocks[i].x += rocks[i].vx;
                rocks[i].y += rocks[i].vy;
                wrap_pos(&rocks[i].x, &rocks[i].y);
                int rx = rocks[i].x >> 4, ry = rocks[i].y >> 4;
                int rad = rocks[i].size == 2 ? 7 : 4;

                /* Bullet hit */
                for (int b = 0; b < 4; b++) {
                    if (!bullets[b].life) continue;
                    int dx = (bullets[b].x >> 4) - rx;
                    int dy = (bullets[b].y >> 4) - ry;
                    if (dx >= -rad && dx <= rad && dy >= -rad && dy <= rad) {
                        bullets[b].life = 0;
                        score += (rocks[i].size == 2 ? 20 : 50);
                        rvpc_buzzer_tone(rocks[i].size == 2 ? 220 : 340, 40);
                        if (rocks[i].size == 2) {
                            rocks[i].size = 1;
                            rocks[i].vx = (int8_t)(-rocks[i].vx + 3);
                            for (int k = 0; k < 8; k++) {
                                if (!rocks[k].size) {
                                    rocks[k].size = 1;
                                    rocks[k].x = rocks[i].x; rocks[k].y = rocks[i].y;
                                    rocks[k].vx = (int8_t)(-rocks[i].vx);
                                    rocks[k].vy = (int8_t)(-rocks[i].vy + 3);
                                    break;
                                }
                            }
                        } else {
                            rocks[i].size = 0;
                        }
                        break;
                    }
                }

                /* Ship collision */
                if (rocks[i].size && !invuln) {
                    int dx = (sx >> 4) - rx, dy = (sy >> 4) - ry;
                    if (dx >= -rad && dx <= rad && dy >= -rad && dy <= rad) {
                        lives--;
                        invuln = 45;
                        sx = 64 << 4; sy = 32 << 4; svx = svy = 0;
                        rvpc_buzzer_tone(100, 240);
                        if (lives == 0) state = 2;
                    }
                }
            }
            if (active_rocks == 0) { spawn_wave(); rvpc_buzzer_tone(780, 100); }
        } else {
            if (cmd_start || cmd_fire) reset_game();
        }
        render();
        wait_frames(2);
    }
}
