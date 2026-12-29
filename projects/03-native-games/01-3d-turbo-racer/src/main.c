/*
 * 01-3d-turbo-racer - OutRun-style pseudo-3D curving highway racer
 * Controls: Left/Right or A/D steer, Up/W/Space turbo, Down/S brake, Enter restart
 * Clean-room MIT, zero floating-point math.
 */

#include <stdint.h>
#include "rvpc_hal.h"

static uint16_t rng_state = 0x5A3Cu;

static uint16_t rng_next(void) {
    uint16_t x = rng_state;
    x ^= (uint16_t)(x << 7);
    x ^= (uint16_t)(x >> 9);
    x ^= (uint16_t)(x << 8);
    rng_state = x ? x : 0xACE1u;
    return rng_state;
}

/* Input state */
static uint8_t in_left, in_right, in_up, in_down, in_start;

static void pump_io(void) {
    rvpc_key_event_t e;
    rvpc_buzzer_update();
    while (rvpc_ps2_poll(&e)) {
        uint8_t k = e.key;
        uint8_t p = e.pressed;
        if (k == RVPC_KEY_LEFT  || k == 'a' || k == 'A') in_left  = p;
        if (k == RVPC_KEY_RIGHT || k == 'd' || k == 'D') in_right = p;
        if (k == RVPC_KEY_UP    || k == 'w' || k == 'W' || k == ' ') in_up = p;
        if (k == RVPC_KEY_DOWN  || k == 's' || k == 'S') in_down  = p;
        if ((k == RVPC_KEY_ENTER || k == 'r' || k == 'R') && p) in_start = 1u;
    }
}

static void wait_frames(uint8_t n) {
    uint32_t target = rvpc_gfx_frame_count() + n;
    while ((int32_t)(rvpc_gfx_frame_count() - target) < 0) {
        pump_io();
    }
}

/* Game state */
#define HORIZON_Y   22
#define ROAD_ROWS   42  /* y = 22..63 */

typedef struct {
    int16_t z;          /* 0..255 (255 = horizon, 0 = player) */
    int8_t  lane;       /* -1, 0, +1 */
    uint8_t active;
} car_t;

static uint8_t  state;      /* 0=title, 1=play, 2=crash */
static int16_t  player_x;   /* -128..+128 road units (x4) */
static int16_t  speed;      /* 0..180 */
static uint32_t dist;
static uint32_t best_dist;
static int16_t  curve;      /* -64..+64 */
static int16_t  curve_tgt;
static uint16_t curve_timer;
static uint16_t scroll;
static uint8_t  engine_tick;
static uint8_t  crash_timer;
static car_t    cars[2];

static void reset_game(void) {
    player_x = 0;
    speed = 40;
    dist = 0;
    curve = 0;
    curve_tgt = 0;
    curve_timer = 90;
    scroll = 0;
    crash_timer = 0;
    cars[0].z = 190; cars[0].lane = -1; cars[0].active = 1;
    cars[1].z = 110; cars[1].lane =  1; cars[1].active = 1;
    state = 1;
    in_start = 0;
}

static void draw_mountains(int16_t offset) {
    /* Simple scrolling ridge line above horizon */
    for (int x = 0; x < 128; x += 2) {
        int px = (x + (offset >> 1)) & 63;
        int h;
        if (px < 16) h = px >> 1;
        else if (px < 32) h = (32 - px) >> 1;
        else if (px < 44) h = (px - 32);
        else if (px < 56) h = (56 - px);
        else h = 2;
        if (h > 9) h = 9;
        rvpc_gfx_vline(x, HORIZON_Y - h, h, RVPC_GFX_WHITE);
        /* Sparse twinkling star */
        if (((x * 13 + (offset >> 3)) & 31) == 7 && (HORIZON_Y - h) > 10) {
            rvpc_gfx_pixel(x, 8 + (x & 3), RVPC_GFX_WHITE);
        }
    }
    rvpc_gfx_hline(0, HORIZON_Y, 128, RVPC_GFX_WHITE);
}

static void draw_traffic_car(const car_t *c) {
    if (!c->active || c->z <= 6 || c->z >= 250) return;
    /* Depth ratio: near = large */
    int d = 256 - c->z; /* 6..250 */
    int y_bot = HORIZON_Y + ((d * ROAD_ROWS) >> 8);
    if (y_bot <= HORIZON_Y + 1 || y_bot >= 64) return;
    int persp = y_bot - HORIZON_Y; /* 1..41 */
    int half_w = 5 + ((persp * 52) / ROAD_ROWS);
    int curve_dx = (curve * (ROAD_ROWS - persp) * (ROAD_ROWS - persp)) >> 11;
    int road_cx = 64 + curve_dx - ((player_x * persp) / 96);
    int cx = road_cx + (c->lane * half_w) / 2;
    int cw = 3 + (persp >> 2);
    int ch = 2 + (persp >> 3);
    int x0 = cx - (cw >> 1);
    int y0 = y_bot - ch;

    /* Clear interior, white outline + roof + tail lights */
    rvpc_gfx_fill_rect(x0, y0, cw, ch, RVPC_GFX_BLACK);
    rvpc_gfx_rect(x0, y0, cw, ch, RVPC_GFX_WHITE);
    if (cw >= 7 && ch >= 4) {
        rvpc_gfx_hline(x0 + 2, y0 - 1, cw - 4, RVPC_GFX_WHITE);
        rvpc_gfx_pixel(x0 + 1, y_bot - 2, RVPC_GFX_WHITE);
        rvpc_gfx_pixel(x0 + cw - 2, y_bot - 2, RVPC_GFX_WHITE);
    }
}

static void draw_player_car(int8_t lean) {
    int cx = 64;
    int y = 55;
    if (state == 2 && (crash_timer & 2)) return;
    /* Main chassis */
    rvpc_gfx_fill_rect(cx - 10, y + 2, 20, 6, RVPC_GFX_BLACK);
    rvpc_gfx_rect(cx - 10, y + 2, 20, 6, RVPC_GFX_WHITE);
    /* Windshield/cabin shifted slightly with steering */
    rvpc_gfx_fill_rect(cx - 6 + lean, y - 1, 12, 4, RVPC_GFX_BLACK);
    rvpc_gfx_rect(cx - 6 + lean, y - 1, 12, 4, RVPC_GFX_WHITE);
    /* Wheels */
    rvpc_gfx_fill_rect(cx - 11, y + 5, 3, 4, RVPC_GFX_WHITE);
    rvpc_gfx_fill_rect(cx + 8,  y + 5, 3, 4, RVPC_GFX_WHITE);
    /* Spoiler / taillights */
    rvpc_gfx_hline(cx - 9, y + 4, 18, RVPC_GFX_WHITE);
    rvpc_gfx_pixel(cx - 7, y + 6, RVPC_GFX_BLACK);
    rvpc_gfx_pixel(cx + 6, y + 6, RVPC_GFX_BLACK);
}

static void render_scene(int16_t hill_ofs, int8_t lean) {
    rvpc_gfx_clear(0x00);
    draw_mountains(hill_ofs);

    /* Road scanlines from horizon downward */
    for (int i = 1; i < ROAD_ROWS; i++) {
        int y = HORIZON_Y + i;
        int half_w = 5 + ((i * 52) / ROAD_ROWS);
        int inv = ROAD_ROWS - i;
        int curve_dx = (curve * inv * inv) >> 11;
        int cx = 64 + curve_dx - ((player_x * i) / 96);

        int lx = cx - half_w;
        int rx = cx + half_w;

        /* Perspective band phase for scrolling stripes & poles */
        int zband = ((256 * 10) / (i + 2)) + (scroll >> 2);
        uint8_t alt = (uint8_t)((zband >> 4) & 1u);

        /* Left & right road edges */
        rvpc_gfx_pixel(lx, y, RVPC_GFX_WHITE);
        rvpc_gfx_pixel(rx, y, RVPC_GFX_WHITE);
        if (alt) {
            /* Thickened kerb */
            rvpc_gfx_pixel(lx - 1, y, RVPC_GFX_WHITE);
            rvpc_gfx_pixel(rx + 1, y, RVPC_GFX_WHITE);
            /* Center dashed lane line */
            if (i > 4) {
                rvpc_gfx_pixel(cx, y, RVPC_GFX_WHITE);
            }
            /* Off-road ground tick lines */
            if ((i & 3) == 0 && lx > 4) rvpc_gfx_pixel(lx - 4, y, RVPC_GFX_WHITE);
            if ((i & 3) == 0 && rx < 123) rvpc_gfx_pixel(rx + 4, y, RVPC_GFX_WHITE);
        }

        /* Roadside marker poles on curve edge */
        if (((zband >> 5) & 3u) == 0 && (i & 3) == 1 && i > 6) {
            int ph = 2 + (i >> 3);
            rvpc_gfx_vline(lx - 3 - (i >> 4), y - ph, ph, RVPC_GFX_WHITE);
            rvpc_gfx_vline(rx + 3 + (i >> 4), y - ph, ph, RVPC_GFX_WHITE);
        }
    }

    /* Draw traffic far-to-near */
    if (cars[0].z >= cars[1].z) {
        draw_traffic_car(&cars[0]);
        draw_traffic_car(&cars[1]);
    } else {
        draw_traffic_car(&cars[1]);
        draw_traffic_car(&cars[0]);
    }

    draw_player_car(lean);

    /* Top HUD */
    rvpc_gfx_puts(2, 1, "SPD", RVPC_GFX_WHITE);
    rvpc_gfx_put_int(18, 1, speed, RVPC_GFX_WHITE);
    rvpc_gfx_puts(46, 1, "DST", RVPC_GFX_WHITE);
    rvpc_gfx_put_int(62, 1, (int32_t)(dist >> 4), RVPC_GFX_WHITE);
    rvpc_gfx_puts(92, 1, "HI", RVPC_GFX_WHITE);
    rvpc_gfx_put_int(104, 1, (int32_t)(best_dist >> 4), RVPC_GFX_WHITE);

    if (state == 0) {
        rvpc_gfx_fill_rect(14, 12, 100, 22, RVPC_GFX_BLACK);
        rvpc_gfx_rect(14, 12, 100, 22, RVPC_GFX_WHITE);
        rvpc_gfx_puts(22, 16, "3D TURBO RACER", RVPC_GFX_WHITE);
        rvpc_gfx_puts(30, 25, "PRESS ENTER", RVPC_GFX_WHITE);
    } else if (state == 2) {
        rvpc_gfx_fill_rect(22, 14, 84, 20, RVPC_GFX_BLACK);
        rvpc_gfx_rect(22, 14, 84, 20, RVPC_GFX_WHITE);
        rvpc_gfx_puts(44, 17, "CRASHED", RVPC_GFX_WHITE);
        rvpc_gfx_puts(30, 25, "ENTER RETRY", RVPC_GFX_WHITE);
    }
}

int main(void) {
    rvpc_hal_init();
    rng_state = (uint16_t)(rvpc_ticks() ^ 0x5A3Cu);
    int16_t hill_ofs = 0;

    for (;;) {
        int8_t lean = 0;
        if (state == 0) {
            scroll += 6;
            curve = (int16_t)(((int16_t)((scroll >> 5) & 63) - 32) / 2);
            hill_ofs += curve >> 3;
            if (in_start) reset_game();
        } else if (state == 1) {
            if (in_start) in_start = 0;
            /* Accelerate / brake */
            if (in_up) {
                if (speed < 180) speed += 3;
            } else if (in_down) {
                if (speed > 20) speed -= 4;
            } else {
                if (speed < 110) speed += 1;
                else if (speed > 110) speed -= 1;
            }

            /* Curve generator */
            if (curve_timer == 0) {
                int16_t r = (int16_t)(rng_next() % 11) - 5;
                curve_tgt = r * 11;
                curve_timer = 55 + (rng_next() % 80);
            } else {
                curve_timer--;
            }
            if (curve < curve_tgt) curve++;
            else if (curve > curve_tgt) curve--;

            /* Steering + centrifugal push */
            if (in_left)  { player_x -= (4 + (speed >> 5)); lean = -2; }
            if (in_right) { player_x += (4 + (speed >> 5)); lean =  2; }
            player_x -= (curve * speed) >> 9;

            /* Off-road slowdown */
            if (player_x < -90 || player_x > 90) {
                if (speed > 55) speed -= 3;
                if (player_x < -128) player_x = -128;
                if (player_x >  128) player_x =  128;
            }

            scroll += (uint16_t)(speed >> 2);
            dist += (uint32_t)(speed >> 3);
            if (dist > best_dist) best_dist = dist;
            hill_ofs += (curve * speed) >> 10;

            /* Move & collide traffic */
            for (int i = 0; i < 2; i++) {
                int16_t dz = (speed >> 4) - 2;
                if (dz < 1) dz = 1;
                cars[i].z -= dz;
                if (cars[i].z < 0) {
                    cars[i].z = 235 + (int16_t)(rng_next() & 15);
                    cars[i].lane = (int8_t)((int)(rng_next() % 3) - 1);
                }
                if (cars[i].z >= 10 && cars[i].z <= 28) {
                    int16_t car_x = (int16_t)cars[i].lane * 48;
                    int16_t dx = player_x - car_x;
                    if (dx < 0) dx = -dx;
                    if (dx < 26) {
                        state = 2;
                        crash_timer = 24;
                        rvpc_buzzer_tone(110, 260);
                    }
                }
            }

            /* Quiet rhythmic engine purr */
            engine_tick++;
            if ((engine_tick & 3u) == 0 && !rvpc_buzzer_is_playing()) {
                uint16_t f = (uint16_t)(75 + (speed >> 1));
                rvpc_buzzer_tone(f, 18);
            }
        } else {
            if (crash_timer > 0) crash_timer--;
            if (in_start) reset_game();
        }

        render_scene(hill_ofs, lean);
        wait_frames(2);
    }
}
