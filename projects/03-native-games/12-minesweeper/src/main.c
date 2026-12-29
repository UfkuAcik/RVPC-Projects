/*
 * 12-minesweeper - Classic 12x8 Minesweeper (iterative queue flood-fill, zero recursion)
 * Controls: Arrows/WASD cursor, Space/Enter reveal, F flag, R new game
 * Clean-room MIT, zero floating-point math.
 */

#include <stdint.h>
#include "rvpc_hal.h"

#define GW     12
#define GH     8
#define CW     8
#define CH     6
#define OX     16
#define OY     12
#define MINES  14

/* Cell bitfield: bit0-3=adj count, bit4=mine, bit5=revealed, bit6=flagged */
static uint8_t grid[GH * GW];
static uint8_t bfs_q[GH * GW]; /* 96 bytes iterative flood-fill queue */
static uint8_t cur_x, cur_y, state, first_move, flags;
static uint8_t cmd_l, cmd_r, cmd_u, cmd_d, cmd_rev, cmd_flag, cmd_new;

static uint16_t rng_state = 0x3C7Du;
static uint16_t rng_next(void) {
    uint16_t x = rng_state;
    x ^= (uint16_t)(x << 7);
    x ^= (uint16_t)(x >> 9);
    x ^= (uint16_t)(x << 8);
    rng_state = x ? x : 0x7733u;
    return rng_state;
}

static void pump_io(void) {
    rvpc_key_event_t e;
    rvpc_buzzer_update();
    while (rvpc_ps2_poll(&e)) {
        if (!e.pressed) continue;
        uint8_t k = e.key;
        if (k == RVPC_KEY_LEFT  || k == 'a' || k == 'A') cmd_l = 1;
        if (k == RVPC_KEY_RIGHT || k == 'd' || k == 'D') cmd_r = 1;
        if (k == RVPC_KEY_UP    || k == 'w' || k == 'W') cmd_u = 1;
        if (k == RVPC_KEY_DOWN  || k == 's' || k == 'S') cmd_d = 1;
        if (k == ' ' || k == RVPC_KEY_ENTER) cmd_rev = 1;
        if (k == 'f' || k == 'F') cmd_flag = 1;
        if (k == 'r' || k == 'R') cmd_new  = 1;
    }
}

static void wait_frames(uint8_t n) {
    uint32_t t = rvpc_gfx_frame_count() + n;
    while ((int32_t)(rvpc_gfx_frame_count() - t) < 0) pump_io();
}

static void reset_game(void) {
    for (int i = 0; i < GW * GH; i++) grid[i] = 0;
    cur_x = GW / 2; cur_y = GH / 2;
    first_move = 1;
    flags = 0;
    state = 0; /* 0=playing, 1=won, 2=lost */
    cmd_l = cmd_r = cmd_u = cmd_d = cmd_rev = cmd_flag = cmd_new = 0;
}

static void place_mines(uint8_t safe_x, uint8_t safe_y) {
    uint8_t placed = 0;
    while (placed < MINES) {
        uint8_t x = (uint8_t)(rng_next() % GW);
        uint8_t y = (uint8_t)(rng_next() % GH);
        int idx = y * GW + x;
        if ((x == safe_x && y == safe_y) || (grid[idx] & 0x10u)) continue;
        grid[idx] |= 0x10u;
        placed++;
    }
    for (int y = 0; y < GH; y++) {
        for (int x = 0; x < GW; x++) {
            int idx = y * GW + x;
            if (grid[idx] & 0x10u) continue;
            uint8_t cnt = 0;
            for (int dy = -1; dy <= 1; dy++) {
                for (int dx = -1; dx <= 1; dx++) {
                    int nx = x + dx, ny = y + dy;
                    if (nx >= 0 && nx < GW && ny >= 0 && ny < GH && (grid[ny * GW + nx] & 0x10u)) cnt++;
                }
            }
            grid[idx] |= cnt;
        }
    }
}

static void reveal_cell(uint8_t sx, uint8_t sy) {
    int sidx = sy * GW + sx;
    if (grid[sidx] & 0x60u) return; /* revealed or flagged */
    if (first_move) {
        place_mines(sx, sy);
        first_move = 0;
    }
    if (grid[sidx] & 0x10u) {
        grid[sidx] |= 0x20u;
        state = 2;
        rvpc_buzzer_tone(100, 280);
        return;
    }
    /* Iterative BFS flood-fill */
    uint8_t qh = 0, qt = 0;
    bfs_q[qt++] = (uint8_t)sidx;
    grid[sidx] |= 0x20u;
    while (qh < qt) {
        uint8_t idx = bfs_q[qh++];
        if ((grid[idx] & 0x0Fu) != 0) continue;
        int x = idx % GW, y = idx / GW;
        for (int dy = -1; dy <= 1; dy++) {
            for (int dx = -1; dx <= 1; dx++) {
                int nx = x + dx, ny = y + dy;
                if (nx < 0 || nx >= GW || ny < 0 || ny >= GH) continue;
                int nidx = ny * GW + nx;
                if (!(grid[nidx] & 0x70u)) { /* not mine, not revealed, not flagged */
                    grid[nidx] |= 0x20u;
                    if (qt < GW * GH) bfs_q[qt++] = (uint8_t)nidx;
                }
            }
        }
    }
    rvpc_buzzer_tone(540, 25);

    /* Check win */
    uint8_t unrev = 0;
    for (int i = 0; i < GW * GH; i++) if (!(grid[i] & 0x20u)) unrev++;
    if (unrev == MINES) { state = 1; rvpc_buzzer_tone(880, 180); }
}

static void render(void) {
    rvpc_gfx_clear(0x00);
    rvpc_gfx_puts(2, 2, "MINES", RVPC_GFX_WHITE);
    rvpc_gfx_put_int(32, 2, MINES - flags, RVPC_GFX_WHITE);
    rvpc_gfx_puts(66, 2, state == 1 ? "WIN!" : (state == 2 ? "BOOM!" : "F:FLG"), RVPC_GFX_WHITE);

    for (int y = 0; y < GH; y++) {
        for (int x = 0; x < GW; x++) {
            uint8_t c = grid[y * GW + x];
            int px = OX + x * CW, py = OY + y * CH;
            rvpc_gfx_rect(px, py, CW + 1, CH + 1, RVPC_GFX_WHITE);
            if (c & 0x20u) {
                if (c & 0x10u) {
                    rvpc_gfx_fill_rect(px + 2, py + 1, 4, 4, RVPC_GFX_WHITE);
                } else {
                    uint8_t n = (uint8_t)(c & 0x0Fu);
                    if (n) rvpc_gfx_putc(px + 2, py + 1, (char)('0' + n), RVPC_GFX_WHITE);
                }
            } else {
                if (state == 2 && (c & 0x10u)) {
                    rvpc_gfx_fill_rect(px + 2, py + 2, 3, 2, RVPC_GFX_WHITE);
                } else if (c & 0x40u) {
                    rvpc_gfx_putc(px + 2, py + 1, 'F', RVPC_GFX_WHITE);
                } else {
                    /* Covered subtle fill dot */
                    rvpc_gfx_pixel(px + 3, py + 3, RVPC_GFX_WHITE);
                    rvpc_gfx_pixel(px + 5, py + 3, RVPC_GFX_WHITE);
                }
            }
            if (x == cur_x && y == cur_y && (rvpc_gfx_frame_count() & 8u) == 0) {
                rvpc_gfx_rect(px + 1, py + 1, CW - 1, CH - 1, RVPC_GFX_XOR);
            }
        }
    }
}

int main(void) {
    rvpc_hal_init();
    rng_state = (uint16_t)(rvpc_ticks() ^ 0x3C7Du);
    reset_game();

    for (;;) {
        if (cmd_new) reset_game();
        if (state == 0) {
            if (cmd_l && cur_x > 0) cur_x--;
            if (cmd_r && cur_x < GW - 1) cur_x++;
            if (cmd_u && cur_y > 0) cur_y--;
            if (cmd_d && cur_y < GH - 1) cur_y++;
            if (cmd_flag) {
                int idx = cur_y * GW + cur_x;
                if (!(grid[idx] & 0x20u)) {
                    grid[idx] ^= 0x40u;
                    flags = (uint8_t)(flags + ((grid[idx] & 0x40u) ? 1 : -1));
                    rvpc_buzzer_tone(380, 15);
                }
            }
            if (cmd_rev) reveal_cell(cur_x, cur_y);
        } else if (cmd_rev) {
            reset_game();
        }
        cmd_l = cmd_r = cmd_u = cmd_d = cmd_rev = cmd_flag = cmd_new = 0;
        render();
        wait_frames(2);
    }
}
