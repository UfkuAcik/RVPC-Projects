/*
 * 07-pong - Classic Pong (1P vs AI or 2P local, first to 7)
 * Controls: 1 = vs AI, 2 = 2-Player (W/S vs Up/Down), Enter/Space start
 * Clean-room MIT, zero floating-point math.
 */

#include <stdint.h>
#include "rvpc_hal.h"

static int16_t bx, by, vx, vy; /* fixed-point x16 */
static int8_t  p1y, p2y;
static uint8_t s1, s2, two_player, state, win;
static uint8_t w_up, w_dn, a_up, a_dn, cmd_1, cmd_2, cmd_start;

static void pump_io(void) {
    rvpc_key_event_t e;
    rvpc_buzzer_update();
    while (rvpc_ps2_poll(&e)) {
        uint8_t k = e.key, p = e.pressed;
        if (k == 'w' || k == 'W') w_up = p;
        if (k == 's' || k == 'S') w_dn = p;
        if (k == RVPC_KEY_UP)   a_up = p;
        if (k == RVPC_KEY_DOWN) a_dn = p;
        if (k == '1' && p) cmd_1 = 1;
        if (k == '2' && p) cmd_2 = 1;
        if ((k == RVPC_KEY_ENTER || k == ' ' || k == 'r' || k == 'R') && p) cmd_start = 1;
    }
}

static void wait_frames(uint8_t n) {
    uint32_t t = rvpc_gfx_frame_count() + n;
    while ((int32_t)(rvpc_gfx_frame_count() - t) < 0) pump_io();
}

static void serve(int8_t dir) {
    bx = 64 << 4;
    by = 32 << 4;
    vx = (int16_t)(dir * 26);
    vy = (int16_t)(((rvpc_ticks() & 1u) ? 14 : -14));
}

static void start_game(uint8_t is_2p) {
    two_player = is_2p;
    p1y = 26; p2y = 26;
    s1 = 0; s2 = 0;
    serve(1);
    state = 1;
    cmd_1 = cmd_2 = cmd_start = 0;
}

static void render(void) {
    rvpc_gfx_clear(0x00);
    /* Center dashed net */
    for (int y = 2; y < 64; y += 6) rvpc_gfx_vline(63, y, 3, RVPC_GFX_WHITE);
    rvpc_gfx_hline(0, 0, 128, RVPC_GFX_WHITE);
    rvpc_gfx_hline(0, 63, 128, RVPC_GFX_WHITE);

    /* Scores */
    rvpc_gfx_put_int(46, 5, s1, RVPC_GFX_WHITE);
    rvpc_gfx_put_int(78, 5, s2, RVPC_GFX_WHITE);

    /* Paddles & ball */
    rvpc_gfx_fill_rect(4, p1y, 3, 12, RVPC_GFX_WHITE);
    rvpc_gfx_fill_rect(121, p2y, 3, 12, RVPC_GFX_WHITE);
    rvpc_gfx_fill_rect((bx >> 4) - 1, (by >> 4) - 1, 3, 3, RVPC_GFX_WHITE);

    if (state == 0) {
        rvpc_gfx_fill_rect(18, 18, 92, 28, RVPC_GFX_BLACK);
        rvpc_gfx_rect(18, 18, 92, 28, RVPC_GFX_WHITE);
        rvpc_gfx_puts(52, 22, "PONG", RVPC_GFX_WHITE);
        rvpc_gfx_puts(24, 30, "1: VS AI  2: 2P", RVPC_GFX_WHITE);
        rvpc_gfx_puts(30, 38, "ENTER START", RVPC_GFX_WHITE);
    } else if (state == 2) {
        rvpc_gfx_fill_rect(22, 20, 84, 24, RVPC_GFX_BLACK);
        rvpc_gfx_rect(22, 20, 84, 24, RVPC_GFX_WHITE);
        rvpc_gfx_puts(32, 24, win == 1 ? "P1 WINS" : (two_player ? "P2 WINS" : "AI WINS"), RVPC_GFX_WHITE);
        rvpc_gfx_puts(30, 34, "ENTER RETRY", RVPC_GFX_WHITE);
    }
}

int main(void) {
    rvpc_hal_init();

    for (;;) {
        if (state == 1) {
            if (cmd_1) { start_game(0); }
            if (cmd_2) { start_game(1); }
            cmd_start = 0;

            /* P1 movement (W/S, or arrows in 1P mode) */
            uint8_t up1 = two_player ? w_up : (uint8_t)(w_up | a_up);
            uint8_t dn1 = two_player ? w_dn : (uint8_t)(w_dn | a_dn);
            if (up1 && p1y > 2)  p1y -= 2;
            if (dn1 && p1y < 50) p1y += 2;

            /* P2 movement (2P arrows or AI tracking) */
            if (two_player) {
                if (a_up && p2y > 2)  p2y -= 2;
                if (a_dn && p2y < 50) p2y += 2;
            } else {
                int target = (by >> 4) - 6;
                if (p2y < target && p2y < 50) p2y += 1;
                if (p2y > target && p2y > 2)  p2y -= 1;
            }

            bx += vx;
            by += vy;
            int px = bx >> 4, py = by >> 4;
            if (py <= 2)  { by = 2 << 4;  vy = -vy; rvpc_buzzer_tone(320, 14); }
            if (py >= 61) { by = 61 << 4; vy = -vy; rvpc_buzzer_tone(320, 14); }

            /* Left paddle */
            if (vx < 0 && px >= 4 && px <= 8 && py >= p1y - 1 && py <= p1y + 13) {
                int off = py - (p1y + 6);
                vx = (int16_t)(vx < 0 ? (-vx + 1) : vx);
                if (vx > 44) vx = 44;
                vy = (int16_t)(off * 4);
                bx = 8 << 4;
                rvpc_buzzer_tone(480, 20);
            }
            /* Right paddle */
            if (vx > 0 && px >= 119 && px <= 123 && py >= p2y - 1 && py <= p2y + 13) {
                int off = py - (p2y + 6);
                vx = (int16_t)(-vx - 1);
                if (vx < -44) vx = -44;
                vy = (int16_t)(off * 4);
                bx = 119 << 4;
                rvpc_buzzer_tone(540, 20);
            }

            if (px < 0) {
                s2++; rvpc_buzzer_tone(180, 120);
                if (s2 >= 7) { win = 2; state = 2; }
                else serve(1);
            } else if (px > 127) {
                s1++; rvpc_buzzer_tone(660, 120);
                if (s1 >= 7) { win = 1; state = 2; }
                else serve(-1);
            }
        } else {
            if (cmd_1) start_game(0);
            else if (cmd_2) start_game(1);
            else if (cmd_start) start_game(two_player);
        }
        render();
        wait_frames(1);
    }
}
