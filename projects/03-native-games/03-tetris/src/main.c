/*
 * 03-tetris - Classic 10x20 Tetris for RVPC 128x64 VGA
 * Controls: Left/Right or A/D move, Up/W rotate, Down/S soft drop, Space hard drop, Enter retry
 * Clean-room MIT, zero floating-point math.
 */

#include <stdint.h>
#include "rvpc_hal.h"

#define WELL_W  10
#define WELL_H  20
#define CELL    3
#define WELL_X  48
#define WELL_Y  2

static uint16_t rng_state = 0x7E31u;
static uint16_t rng_next(void) {
    uint16_t x = rng_state;
    x ^= (uint16_t)(x << 7);
    x ^= (uint16_t)(x >> 9);
    x ^= (uint16_t)(x << 8);
    rng_state = x ? x : 0x4321u;
    return rng_state;
}

/* 7 pieces x 4 rotations packed as 16-bit 4x4 bitmasks (MSB = (0,0)) */
static const uint16_t pieces[7][4] = {
    { 0x0F00, 0x2222, 0x00F0, 0x4444 }, /* I */
    { 0x8E00, 0x6440, 0x0E20, 0x44C0 }, /* J */
    { 0x2E00, 0x4460, 0x0E80, 0xC440 }, /* L */
    { 0x6600, 0x6600, 0x6600, 0x6600 }, /* O */
    { 0x6C00, 0x4620, 0x06C0, 0x8C40 }, /* S */
    { 0x4E00, 0x4640, 0x0E40, 0x4C40 }, /* T */
    { 0xC600, 0x2640, 0x0C60, 0x4C80 }, /* Z */
};

/* Well stored as 20 10-bit rows = 40 bytes RAM! */
static uint16_t board[WELL_H];
static uint8_t  state; /* 0=title, 1=play, 2=gameover */
static uint8_t  cur_p, cur_r, next_p;
static int8_t   cur_x, cur_y;
static uint16_t score, lines;
static uint8_t  drop_cnt;
static uint8_t  cmd_left, cmd_right, cmd_rot, cmd_down, cmd_hard, cmd_start;

static void pump_io(void) {
    rvpc_key_event_t e;
    rvpc_buzzer_update();
    while (rvpc_ps2_poll(&e)) {
        if (!e.pressed) continue;
        uint8_t k = e.key;
        if (k == RVPC_KEY_LEFT  || k == 'a' || k == 'A') cmd_left  = 1;
        if (k == RVPC_KEY_RIGHT || k == 'd' || k == 'D') cmd_right = 1;
        if (k == RVPC_KEY_UP    || k == 'w' || k == 'W') cmd_rot   = 1;
        if (k == RVPC_KEY_DOWN  || k == 's' || k == 'S') cmd_down  = 1;
        if (k == ' ') cmd_hard = 1;
        if (k == RVPC_KEY_ENTER || k == 'r' || k == 'R') cmd_start = 1;
    }
}

static void wait_frames(uint8_t n) {
    uint32_t t = rvpc_gfx_frame_count() + n;
    while ((int32_t)(rvpc_gfx_frame_count() - t) < 0) pump_io();
}

static uint8_t bit_at(uint8_t p, uint8_t r, int bx, int by) {
    return (uint8_t)((pieces[p][r] >> (15 - (by * 4 + bx))) & 1u);
}

static uint8_t collides(uint8_t p, uint8_t r, int x, int y) {
    for (int by = 0; by < 4; by++) {
        for (int bx = 0; bx < 4; bx++) {
            if (!bit_at(p, r, bx, by)) continue;
            int gx = x + bx, gy = y + by;
            if (gx < 0 || gx >= WELL_W || gy >= WELL_H) return 1;
            if (gy >= 0 && ((board[gy] >> gx) & 1u)) return 1;
        }
    }
    return 0;
}

static void spawn_piece(void) {
    cur_p = next_p;
    next_p = (uint8_t)(rng_next() % 7u);
    cur_r = 0;
    cur_x = 3;
    cur_y = -1;
    if (collides(cur_p, cur_r, cur_x, cur_y)) {
        state = 2;
        rvpc_buzzer_tone(120, 300);
    }
}

static void reset_game(void) {
    for (int y = 0; y < WELL_H; y++) board[y] = 0;
    score = 0;
    lines = 0;
    drop_cnt = 0;
    next_p = (uint8_t)(rng_next() % 7u);
    spawn_piece();
    state = 1;
    cmd_start = 0;
}

static void lock_piece(void) {
    for (int by = 0; by < 4; by++) {
        for (int bx = 0; bx < 4; bx++) {
            if (!bit_at(cur_p, cur_r, bx, by)) continue;
            int gx = cur_x + bx, gy = cur_y + by;
            if (gy >= 0 && gy < WELL_H && gx >= 0 && gx < WELL_W) {
                board[gy] |= (uint16_t)(1u << gx);
            }
        }
    }
    /* Clear completed lines */
    uint8_t cleared = 0;
    for (int y = WELL_H - 1; y >= 0; y--) {
        if (board[y] == 0x03FFu) {
            cleared++;
            for (int ty = y; ty > 0; ty--) board[ty] = board[ty - 1];
            board[0] = 0;
            y++;
        }
    }
    if (cleared) {
        static const uint16_t pts[5] = { 0, 100, 300, 500, 800 };
        score += pts[cleared];
        lines += cleared;
        rvpc_buzzer_tone((uint16_t)(520 + cleared * 150), 90);
    } else {
        rvpc_buzzer_tone(180, 22);
    }
    spawn_piece();
}

static void draw_cell(int gx, int gy) {
    rvpc_gfx_fill_rect(WELL_X + gx * CELL, WELL_Y + gy * CELL, CELL - 1, CELL - 1, RVPC_GFX_WHITE);
}

static void render(void) {
    rvpc_gfx_clear(0x00);

    /* Well border */
    rvpc_gfx_rect(WELL_X - 2, WELL_Y - 1, WELL_W * CELL + 3, WELL_H * CELL + 2, RVPC_GFX_WHITE);

    /* Locked blocks */
    for (int y = 0; y < WELL_H; y++) {
        uint16_t row = board[y];
        for (int x = 0; x < WELL_W; x++) {
            if ((row >> x) & 1u) draw_cell(x, y);
        }
    }

    /* Active piece */
    if (state == 1) {
        for (int by = 0; by < 4; by++) {
            for (int bx = 0; bx < 4; bx++) {
                if (bit_at(cur_p, cur_r, bx, by) && (cur_y + by) >= 0) {
                    draw_cell(cur_x + bx, cur_y + by);
                }
            }
        }
    }

    /* Left HUD */
    rvpc_gfx_puts(4, 4, "TETRIS", RVPC_GFX_WHITE);
    rvpc_gfx_puts(4, 16, "SCORE", RVPC_GFX_WHITE);
    rvpc_gfx_put_int(4, 24, score, RVPC_GFX_WHITE);
    rvpc_gfx_puts(4, 36, "LINES", RVPC_GFX_WHITE);
    rvpc_gfx_put_int(4, 44, lines, RVPC_GFX_WHITE);

    /* Right HUD: Next piece */
    rvpc_gfx_puts(86, 4, "NEXT", RVPC_GFX_WHITE);
    rvpc_gfx_rect(86, 12, 22, 22, RVPC_GFX_WHITE);
    for (int by = 0; by < 4; by++) {
        for (int bx = 0; bx < 4; bx++) {
            if (bit_at(next_p, 0, bx, by)) {
                rvpc_gfx_fill_rect(90 + bx * 4, 16 + by * 4, 3, 3, RVPC_GFX_WHITE);
            }
        }
    }
    rvpc_gfx_puts(86, 42, "LV", RVPC_GFX_WHITE);
    rvpc_gfx_put_int(100, 42, 1 + (lines / 10), RVPC_GFX_WHITE);

    if (state == 0) {
        rvpc_gfx_fill_rect(22, 20, 84, 22, RVPC_GFX_BLACK);
        rvpc_gfx_rect(22, 20, 84, 22, RVPC_GFX_WHITE);
        rvpc_gfx_puts(44, 24, "TETRIS", RVPC_GFX_WHITE);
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
    rng_state = (uint16_t)(rvpc_ticks() ^ 0x7E31u);

    for (;;) {
        if (state == 1) {
            if (cmd_left && !collides(cur_p, cur_r, cur_x - 1, cur_y)) { cur_x--; rvpc_buzzer_tone(320, 12); }
            if (cmd_right && !collides(cur_p, cur_r, cur_x + 1, cur_y)) { cur_x++; rvpc_buzzer_tone(340, 12); }
            if (cmd_rot) {
                uint8_t nr = (uint8_t)((cur_r + 1u) & 3u);
                if (!collides(cur_p, nr, cur_x, cur_y)) cur_r = nr;
                else if (!collides(cur_p, nr, cur_x - 1, cur_y)) { cur_x--; cur_r = nr; }
                else if (!collides(cur_p, nr, cur_x + 1, cur_y)) { cur_x++; cur_r = nr; }
                rvpc_buzzer_tone(480, 15);
            }
            if (cmd_hard) {
                while (!collides(cur_p, cur_r, cur_x, cur_y + 1)) { cur_y++; score += 2; }
                lock_piece();
            } else if (cmd_down) {
                if (!collides(cur_p, cur_r, cur_x, cur_y + 1)) { cur_y++; score++; }
                else lock_piece();
                drop_cnt = 0;
            }
            cmd_left = cmd_right = cmd_rot = cmd_down = cmd_hard = cmd_start = 0;

            uint8_t grav = (uint8_t)(lines < 90 ? (18 - (lines / 5)) : 2);
            if (++drop_cnt >= grav) {
                drop_cnt = 0;
                if (!collides(cur_p, cur_r, cur_x, cur_y + 1)) cur_y++;
                else lock_piece();
            }
        } else {
            if (cmd_start) reset_game();
            cmd_left = cmd_right = cmd_rot = cmd_down = cmd_hard = cmd_start = 0;
        }

        render();
        wait_frames(2);
    }
}
