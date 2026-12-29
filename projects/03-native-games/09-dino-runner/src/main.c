/*
 * 09-dino-runner - Endless desert runner with jump/duck, cacti & birds
 * Controls: Space/Up/W jump, Down/S duck, Enter retry
 * Clean-room MIT, zero floating-point math.
 */

#include <stdint.h>
#include "rvpc_hal.h"

#define GROUND_Y 54

static uint16_t rng_state = 0x4A1Cu;
static uint16_t rng_next(void) {
    uint16_t x = rng_state;
    x ^= (uint16_t)(x << 7);
    x ^= (uint16_t)(x >> 9);
    x ^= (uint16_t)(x << 8);
    rng_state = x ? x : 0x55AAu;
    return rng_state;
}

typedef struct {
    int16_t x;
    uint8_t type; /* 0=small cactus, 1=tall cactus, 2=pterodactyl */
} obs_t;

static int16_t  dy, dvy; /* dino height above ground (fixed x16) */
static uint8_t  in_duck, cmd_jump, cmd_start;
static uint8_t  state, spd, leg;
static uint16_t score, best, g_ofs;
static obs_t    obs[2];

static void pump_io(void) {
    rvpc_key_event_t e;
    rvpc_buzzer_update();
    while (rvpc_ps2_poll(&e)) {
        uint8_t k = e.key, p = e.pressed;
        if (k == RVPC_KEY_DOWN || k == 's' || k == 'S') in_duck = p;
        if ((k == ' ' || k == RVPC_KEY_UP || k == 'w' || k == 'W') && p) cmd_jump = 1;
        if ((k == RVPC_KEY_ENTER || k == 'r' || k == 'R') && p) cmd_start = 1;
    }
}

static void wait_frames(uint8_t n) {
    uint32_t t = rvpc_gfx_frame_count() + n;
    while ((int32_t)(rvpc_gfx_frame_count() - t) < 0) pump_io();
}

static void spawn_obs(int i, int16_t base_x) {
    obs[i].x = (int16_t)(base_x + 48 + (rng_next() % 52));
    uint8_t r = (uint8_t)(rng_next() & 7u);
    obs[i].type = (score > 100 && r >= 5) ? 2 : (uint8_t)(r & 1u);
}

static void reset_game(void) {
    dy = 0; dvy = 0;
    score = 0;
    spd = 2;
    obs[0].x = 132; obs[0].type = 0;
    obs[1].x = 210; obs[1].type = 1;
    state = 1;
    cmd_jump = cmd_start = 0;
}

static void render(void) {
    rvpc_gfx_clear(0x00);

    /* Clouds */
    for (int i = 0; i < 3; i++) {
        int cx = (int)((140 + i * 48 - (g_ofs >> 2)) % 148) - 12;
        rvpc_gfx_hline(cx, 14 + i * 5, 10, RVPC_GFX_WHITE);
        rvpc_gfx_hline(cx + 2, 13 + i * 5, 6, RVPC_GFX_WHITE);
    }

    /* Ground + pebbles */
    rvpc_gfx_hline(0, GROUND_Y, 128, RVPC_GFX_WHITE);
    for (int x = 0; x < 128; x += 8) {
        int px = (x - (g_ofs & 7));
        rvpc_gfx_pixel(px, GROUND_Y + 2, RVPC_GFX_WHITE);
        if ((x & 8) == 0) rvpc_gfx_pixel(px + 3, GROUND_Y + 4, RVPC_GFX_WHITE);
    }

    /* Dino at x=16 */
    int dh = dy >> 4;
    int base = GROUND_Y - dh;
    if (in_duck && dh == 0) {
        rvpc_gfx_fill_rect(14, base - 6, 12, 5, RVPC_GFX_WHITE);
        rvpc_gfx_pixel(23, base - 5, RVPC_GFX_BLACK);
    } else {
        rvpc_gfx_fill_rect(16, base - 10, 6, 8, RVPC_GFX_WHITE); /* body */
        rvpc_gfx_fill_rect(19, base - 14, 6, 5, RVPC_GFX_WHITE); /* head */
        rvpc_gfx_pixel(23, base - 13, RVPC_GFX_BLACK);           /* eye */
        rvpc_gfx_hline(13, base - 6, 4, RVPC_GFX_WHITE);         /* tail */
        if (leg) {
            rvpc_gfx_vline(17, base - 2, 2, RVPC_GFX_WHITE);
        } else {
            rvpc_gfx_vline(20, base - 2, 2, RVPC_GFX_WHITE);
        }
    }

    /* Obstacles */
    for (int i = 0; i < 2; i++) {
        int ox = obs[i].x;
        if (ox < -12 || ox > 128) continue;
        if (obs[i].type == 0) {
            rvpc_gfx_fill_rect(ox, GROUND_Y - 8, 4, 8, RVPC_GFX_WHITE);
            rvpc_gfx_pixel(ox - 1, GROUND_Y - 5, RVPC_GFX_WHITE);
            rvpc_gfx_pixel(ox + 4, GROUND_Y - 6, RVPC_GFX_WHITE);
        } else if (obs[i].type == 1) {
            rvpc_gfx_fill_rect(ox, GROUND_Y - 12, 5, 12, RVPC_GFX_WHITE);
            rvpc_gfx_vline(ox - 2, GROUND_Y - 9, 4, RVPC_GFX_WHITE);
            rvpc_gfx_vline(ox + 6, GROUND_Y - 7, 3, RVPC_GFX_WHITE);
        } else {
            int by = GROUND_Y - 15;
            rvpc_gfx_hline(ox, by, 9, RVPC_GFX_WHITE);
            if (leg) rvpc_gfx_hline(ox + 2, by - 3, 5, RVPC_GFX_WHITE);
            else     rvpc_gfx_hline(ox + 2, by + 2, 5, RVPC_GFX_WHITE);
        }
    }

    /* HUD */
    rvpc_gfx_puts(2, 1, "SCR", RVPC_GFX_WHITE);
    rvpc_gfx_put_int(20, 1, score, RVPC_GFX_WHITE);
    rvpc_gfx_puts(82, 1, "HI", RVPC_GFX_WHITE);
    rvpc_gfx_put_int(94, 1, best, RVPC_GFX_WHITE);

    if (state == 0) {
        rvpc_gfx_fill_rect(20, 18, 88, 22, RVPC_GFX_BLACK);
        rvpc_gfx_rect(20, 18, 88, 22, RVPC_GFX_WHITE);
        rvpc_gfx_puts(32, 22, "DINO RUNNER", RVPC_GFX_WHITE);
        rvpc_gfx_puts(30, 31, "SPACE JUMP", RVPC_GFX_WHITE);
    } else if (state == 2) {
        rvpc_gfx_fill_rect(22, 18, 84, 22, RVPC_GFX_BLACK);
        rvpc_gfx_rect(22, 18, 84, 22, RVPC_GFX_WHITE);
        rvpc_gfx_puts(38, 22, "GAME OVER", RVPC_GFX_WHITE);
        rvpc_gfx_puts(30, 31, "SPACE RETRY", RVPC_GFX_WHITE);
    }
}

int main(void) {
    rvpc_hal_init();
    rng_state = (uint16_t)(rvpc_ticks() ^ 0x4A1Cu);

    for (;;) {
        if (state == 1) {
            if (cmd_jump && dy == 0) { dvy = 54; rvpc_buzzer_tone(640, 28); }
            cmd_jump = cmd_start = 0;

            dvy -= (in_duck ? 8 : 5);
            dy += dvy;
            if (dy < 0) { dy = 0; dvy = 0; }

            g_ofs += spd;
            score++;
            if (score > best) best = score;
            if ((score % 250u) == 0 && spd < 5) spd++;
            leg = (uint8_t)((g_ofs >> 2) & 1u);

            int dh = dy >> 4;
            int d_top = GROUND_Y - dh - (in_duck && dh == 0 ? 6 : 13);
            int d_bot = GROUND_Y - dh;
            for (int i = 0; i < 2; i++) {
                obs[i].x -= spd;
                if (obs[i].x < -12) {
                    int16_t other = obs[1 - i].x;
                    spawn_obs(i, other > 128 ? other : 128);
                }
                int ox = obs[i].x;
                if (ox < 23 && ox + (obs[i].type == 2 ? 8 : 4) > 16) {
                    if (obs[i].type == 2) {
                        if (d_top <= GROUND_Y - 13 && d_bot >= GROUND_Y - 16) {
                            state = 2; rvpc_buzzer_tone(120, 260);
                        }
                    } else {
                        int oh = obs[i].type == 0 ? 8 : 11;
                        if (d_bot >= GROUND_Y - oh) {
                            state = 2; rvpc_buzzer_tone(120, 260);
                        }
                    }
                }
            }
        } else {
            if (cmd_jump || cmd_start) reset_game();
        }
        render();
        wait_frames(2);
    }
}
