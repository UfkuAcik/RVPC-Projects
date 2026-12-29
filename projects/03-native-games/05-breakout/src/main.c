/*
 * 05-breakout - Classic brick breaker with fixed-point (x16) ball physics
 * Controls: Left/Right or A/D paddle, Space launch, Enter start/retry
 * Clean-room MIT, zero floating-point math.
 */

#include <stdint.h>
#include "rvpc_hal.h"

#define ROWS 5
#define COLS 10
#define BW   11
#define BH   4
#define BX0  9
#define BY0  11

static uint16_t bricks[ROWS]; /* 10 bits per row */
static int16_t  bx, by, vx, vy; /* fixed point x16 */
static int16_t  pad_x;
static uint16_t score, remain;
static uint8_t  lives, state, launched;
static uint8_t  in_left, in_right, cmd_fire, cmd_start;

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

static void reset_bricks(void) {
    for (int r = 0; r < ROWS; r++) bricks[r] = 0x03FFu;
    remain = ROWS * COLS;
}

static void serve_ball(void) {
    launched = 0;
    bx = (int16_t)((pad_x + 10) << 4);
    by = (int16_t)(56 << 4);
    vx = 18;
    vy = -22;
}

static void reset_game(void) {
    pad_x = 54;
    score = 0;
    lives = 3;
    reset_bricks();
    serve_ball();
    state = 1;
    cmd_start = 0;
    cmd_fire = 0;
}

static void render(void) {
    rvpc_gfx_clear(0x00);
    rvpc_gfx_puts(2, 1, "SCR", RVPC_GFX_WHITE);
    rvpc_gfx_put_int(20, 1, score, RVPC_GFX_WHITE);
    rvpc_gfx_puts(82, 1, "LIVES", RVPC_GFX_WHITE);
    rvpc_gfx_put_int(114, 1, lives, RVPC_GFX_WHITE);
    rvpc_gfx_rect(0, 8, 128, 56, RVPC_GFX_WHITE);

    for (int r = 0; r < ROWS; r++) {
        for (int c = 0; c < COLS; c++) {
            if ((bricks[r] >> c) & 1u) {
                rvpc_gfx_fill_rect(BX0 + c * BW, BY0 + r * (BH + 1), BW - 1, BH - 1, RVPC_GFX_WHITE);
            }
        }
    }

    rvpc_gfx_fill_rect(pad_x, 59, 20, 3, RVPC_GFX_WHITE);
    rvpc_gfx_fill_rect((bx >> 4) - 1, (by >> 4) - 1, 3, 3, RVPC_GFX_WHITE);

    if (state == 0) {
        rvpc_gfx_fill_rect(22, 28, 84, 22, RVPC_GFX_BLACK);
        rvpc_gfx_rect(22, 28, 84, 22, RVPC_GFX_WHITE);
        rvpc_gfx_puts(40, 32, "BREAKOUT", RVPC_GFX_WHITE);
        rvpc_gfx_puts(30, 41, "PRESS ENTER", RVPC_GFX_WHITE);
    } else if (state == 2) {
        rvpc_gfx_fill_rect(22, 28, 84, 22, RVPC_GFX_BLACK);
        rvpc_gfx_rect(22, 28, 84, 22, RVPC_GFX_WHITE);
        rvpc_gfx_puts(38, 32, "GAME OVER", RVPC_GFX_WHITE);
        rvpc_gfx_puts(30, 41, "ENTER RETRY", RVPC_GFX_WHITE);
    }
}

int main(void) {
    rvpc_hal_init();

    for (;;) {
        if (state == 1) {
            if (in_left  && pad_x > 2)   pad_x -= 3;
            if (in_right && pad_x < 106) pad_x += 3;
            if (!launched) {
                bx = (int16_t)((pad_x + 10) << 4);
                if (cmd_fire || cmd_start) { launched = 1; cmd_fire = cmd_start = 0; rvpc_buzzer_tone(480, 30); }
            } else {
                cmd_fire = cmd_start = 0;
                bx += vx;
                by += vy;
                int px = bx >> 4, py = by >> 4;
                if (px <= 2)   { bx = 2 << 4;   vx = (vx < 0) ? -vx : vx; rvpc_buzzer_tone(300, 15); }
                if (px >= 125) { bx = 125 << 4; vx = (vx > 0) ? -vx : vx; rvpc_buzzer_tone(300, 15); }
                if (py <= 10)  { by = 10 << 4;  vy = (vy < 0) ? -vy : vy; rvpc_buzzer_tone(340, 15); }

                /* Paddle bounce */
                if (vy > 0 && py >= 57 && py <= 60 && px >= pad_x - 2 && px <= pad_x + 22) {
                    int off = px - (pad_x + 10); /* -12..+12 */
                    vx = (int16_t)(off * 3);
                    if (vx > -6 && vx < 6) vx = (off < 0) ? -6 : 6;
                    vy = -22;
                    by = 57 << 4;
                    rvpc_buzzer_tone(420, 22);
                }

                /* Brick collision */
                if (py >= BY0 && py < BY0 + ROWS * (BH + 1) && px >= BX0 && px < BX0 + COLS * BW) {
                    int r = (py - BY0) / (BH + 1);
                    int c = (px - BX0) / BW;
                    if (r >= 0 && r < ROWS && c >= 0 && c < COLS && ((bricks[r] >> c) & 1u)) {
                        bricks[r] &= (uint16_t)~(1u << c);
                        vy = -vy;
                        score += (uint16_t)((ROWS - r) * 10);
                        remain--;
                        rvpc_buzzer_tone((uint16_t)(480 + (ROWS - r) * 110), 32);
                        if (remain == 0) { reset_bricks(); serve_ball(); rvpc_buzzer_tone(880, 120); }
                    }
                }

                if (py > 63) {
                    lives--;
                    rvpc_buzzer_tone(120, 180);
                    if (lives == 0) state = 2;
                    else serve_ball();
                }
            }
        } else {
            if (cmd_start || cmd_fire) reset_game();
        }
        render();
        wait_frames(1);
    }
}
