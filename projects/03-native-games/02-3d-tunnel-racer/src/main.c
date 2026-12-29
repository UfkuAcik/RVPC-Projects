/*
 * 02-3d-tunnel-racer - First-person wireframe 3D corridor racer
 * Controls: Left/Right/Up/Down or WASD steer, Space hyper-boost, Enter start/retry
 * Clean-room MIT, zero floating-point math.
 */

#include <stdint.h>
#include "rvpc_hal.h"

static uint16_t rng_state = 0xB412u;

static uint16_t rng_next(void) {
    uint16_t x = rng_state;
    x ^= (uint16_t)(x << 7);
    x ^= (uint16_t)(x >> 9);
    x ^= (uint16_t)(x << 8);
    rng_state = x ? x : 0x1357u;
    return rng_state;
}

static uint8_t in_left, in_right, in_up, in_down, in_boost, in_start;

static void pump_io(void) {
    rvpc_key_event_t e;
    rvpc_buzzer_update();
    while (rvpc_ps2_poll(&e)) {
        uint8_t k = e.key, p = e.pressed;
        if (k == RVPC_KEY_LEFT  || k == 'a' || k == 'A') in_left  = p;
        if (k == RVPC_KEY_RIGHT || k == 'd' || k == 'D') in_right = p;
        if (k == RVPC_KEY_UP    || k == 'w' || k == 'W') in_up    = p;
        if (k == RVPC_KEY_DOWN  || k == 's' || k == 'S') in_down  = p;
        if (k == ' ') in_boost = p;
        if ((k == RVPC_KEY_ENTER || k == 'r' || k == 'R') && p) in_start = 1u;
    }
}

static void wait_frames(uint8_t n) {
    uint32_t t = rvpc_gfx_frame_count() + n;
    while ((int32_t)(rvpc_gfx_frame_count() - t) < 0) pump_io();
}

/* Perspective half-size lookup for depth index z = 0..63 (0 = far, 63 = near) */
static uint8_t proj_w(int z) {
    if (z < 0) z = 0;
    if (z > 63) z = 63;
    return (uint8_t)(4 + ((z * z) >> 6));
}

static uint8_t proj_h(int z) {
    if (z < 0) z = 0;
    if (z > 63) z = 63;
    return (uint8_t)(3 + (((z * z) * 26) >> 12));
}

typedef struct {
    int8_t  z;      /* 0..63 */
    uint8_t quad;   /* 0=TL,1=TR,2=BL,3=BR safe gap */
} gate_t;

static uint8_t state;   /* 0=title, 1=play, 2=crash */
static int8_t  px, py;  /* ship position -32..+32 */
static uint8_t ring_ofs;
static uint8_t spd;
static uint16_t gates;
static uint16_t best_gates;
static gate_t  ob[2];

static void reset_game(void) {
    px = 0; py = 0;
    spd = 2;
    gates = 0;
    ring_ofs = 0;
    ob[0].z = 12; ob[0].quad = (uint8_t)(rng_next() & 3u);
    ob[1].z = 44; ob[1].quad = (uint8_t)(rng_next() & 3u);
    state = 1;
    in_start = 0;
}

static void draw_ring_rect(int z, int cx, int cy) {
    int w = proj_w(z);
    int h = proj_h(z);
    rvpc_gfx_rect(cx - w, cy - h, w * 2 + 1, h * 2 + 1, RVPC_GFX_WHITE);
}

static void draw_gate(const gate_t *g, int cx, int cy) {
    int z = g->z;
    if (z < 2 || z > 63) return;
    int w = proj_w(z);
    int h = proj_h(z);
    int x0 = cx - w;
    int y0 = cy - h;
    /* Draw 3 blocked quadrants, leave g->quad open */
    for (uint8_t q = 0; q < 4; q++) {
        if (q == g->quad) continue;
        int qx = (q & 1u) ? cx : x0;
        int qy = (q & 2u) ? cy : y0;
        rvpc_gfx_fill_rect(qx + 1, qy + 1, w - 1, h - 1, RVPC_GFX_WHITE);
        /* Inner dark cutout so gate reads clearly */
        if (w > 8 && h > 6) {
            rvpc_gfx_fill_rect(qx + 3, qy + 3, w - 5, h - 5, RVPC_GFX_BLACK);
            rvpc_gfx_line(qx + 1, qy + 1, qx + w - 1, qy + h - 1, RVPC_GFX_WHITE);
        }
    }
}

static void render_scene(void) {
    rvpc_gfx_clear(0x00);
    /* Vanishing point shifts opposite to ship for crisp 3D parallax */
    int vcx = 64 - (px >> 1);
    int vcy = 34 - (py >> 2);

    /* Outer corner perspective rays */
    int fw = proj_w(4), fh = proj_h(4);
    rvpc_gfx_line(0, 8, vcx - fw, vcy - fh, RVPC_GFX_WHITE);
    rvpc_gfx_line(127, 8, vcx + fw, vcy - fh, RVPC_GFX_WHITE);
    rvpc_gfx_line(0, 63, vcx - fw, vcy + fh, RVPC_GFX_WHITE);
    rvpc_gfx_line(127, 63, vcx + fw, vcy + fh, RVPC_GFX_WHITE);

    /* Zooming corridor rings */
    for (int i = 0; i < 6; i++) {
        int z = (int)((ring_ofs + i * 11) % 64);
        int cx = vcx + ((64 - vcx) * z) / 64;
        int cy = vcy + ((34 - vcy) * z) / 64;
        draw_ring_rect(z, cx, cy);
    }

    /* Draw obstacle gates far-to-near */
    int i0 = (ob[0].z <= ob[1].z) ? 0 : 1;
    int i1 = 1 - i0;
    for (int k = 0; k < 2; k++) {
        const gate_t *g = &ob[k == 0 ? i0 : i1];
        int cx = vcx + ((64 - vcx) * g->z) / 64;
        int cy = vcy + ((34 - vcy) * g->z) / 64;
        draw_gate(g, cx, cy);
    }

    /* Cockpit reticle / player chevron */
    int sx = 64 + px;
    int sy = 36 + (py >> 1);
    rvpc_gfx_line(sx - 6, sy + 4, sx, sy - 3, RVPC_GFX_WHITE);
    rvpc_gfx_line(sx + 6, sy + 4, sx, sy - 3, RVPC_GFX_WHITE);
    rvpc_gfx_hline(sx - 4, sy + 3, 9, RVPC_GFX_WHITE);
    rvpc_gfx_pixel(sx, sy, RVPC_GFX_WHITE);

    /* Top HUD strip */
    rvpc_gfx_fill_rect(0, 0, 128, 7, RVPC_GFX_BLACK);
    rvpc_gfx_hline(0, 7, 128, RVPC_GFX_WHITE);
    rvpc_gfx_puts(2, 1, "GTS", RVPC_GFX_WHITE);
    rvpc_gfx_put_int(18, 1, gates, RVPC_GFX_WHITE);
    rvpc_gfx_puts(48, 1, "SPD", RVPC_GFX_WHITE);
    rvpc_gfx_put_int(64, 1, spd * 100, RVPC_GFX_WHITE);
    rvpc_gfx_puts(92, 1, "HI", RVPC_GFX_WHITE);
    rvpc_gfx_put_int(104, 1, best_gates, RVPC_GFX_WHITE);

    if (state == 0) {
        rvpc_gfx_fill_rect(12, 19, 104, 24, RVPC_GFX_BLACK);
        rvpc_gfx_rect(12, 19, 104, 24, RVPC_GFX_WHITE);
        rvpc_gfx_puts(18, 24, "3D TUNNEL RACER", RVPC_GFX_WHITE);
        rvpc_gfx_puts(30, 34, "PRESS ENTER", RVPC_GFX_WHITE);
    } else if (state == 2) {
        rvpc_gfx_fill_rect(22, 19, 84, 24, RVPC_GFX_BLACK);
        rvpc_gfx_rect(22, 19, 84, 24, RVPC_GFX_WHITE);
        rvpc_gfx_puts(42, 24, "IMPACTED", RVPC_GFX_WHITE);
        rvpc_gfx_puts(30, 34, "ENTER RETRY", RVPC_GFX_WHITE);
    }
}

int main(void) {
    rvpc_hal_init();
    rng_state = (uint16_t)(rvpc_ticks() ^ 0xB412u);

    for (;;) {
        if (state == 0) {
            ring_ofs = (uint8_t)((ring_ofs + 2) & 63u);
            if (in_start) reset_game();
        } else if (state == 1) {
            if (in_start) in_start = 0;
            if (in_left  && px > -28) px -= 3;
            if (in_right && px <  28) px += 3;
            if (in_up    && py > -24) py -= 3;
            if (in_down  && py <  24) py += 3;

            uint8_t cur_spd = (uint8_t)(spd + (in_boost ? 2 : 0));
            ring_ofs = (uint8_t)((ring_ofs + cur_spd) & 63u);

            for (int i = 0; i < 2; i++) {
                ob[i].z += (int8_t)cur_spd;
                if (ob[i].z >= 60) {
                    uint8_t ship_q = (uint8_t)(((px >= 0) ? 1u : 0u) | ((py >= 0) ? 2u : 0u));
                    if (ship_q != ob[i].quad) {
                        state = 2;
                        rvpc_buzzer_tone(95, 280);
                    } else {
                        gates++;
                        if (gates > best_gates) best_gates = gates;
                        if ((gates % 6u) == 0 && spd < 6) spd++;
                        rvpc_buzzer_tone((uint16_t)(440 + (gates & 7u) * 80), 45);
                        ob[i].z = 0;
                        ob[i].quad = (uint8_t)(rng_next() & 3u);
                    }
                }
            }
        } else {
            if (in_start) reset_game();
        }

        render_scene();
        wait_frames(2);
    }
}
