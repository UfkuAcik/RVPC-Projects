/*
 * rvpc_vga.h - Zero-jitter 640x480@60Hz (31x15 text) monochrome VGA driver
 * License: MIT
 */

#ifndef RVPC_VGA_H
#define RVPC_VGA_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Active text geometry (quad-scan: 15 * 8 * 4 = 480 active scanlines) */
#define RVPC_VGA_COLS           31u
#define RVPC_VGA_ROWS           15u
#define RVPC_VGA_VACTIVE_LINES  (RVPC_VGA_ROWS * 8u * 4u)  /* 480 */

/* Exact IBM VGA 640x480 @ 60.0 Hz timing at 48 MHz timer clock (-H/-V) */
#define RVPC_VGA_H_PERIOD       1524u   /* 1525 ticks -> 31.475 kHz */
#define RVPC_VGA_H_PULSE        183u    /* 3.813 us negative HSync */
#define RVPC_VGA_H_START_TARGET 336u    /* SRAM phase-lock start tick */
#define RVPC_VGA_V_PERIOD       524u    /* 525 lines -> 59.953 Hz */
#define RVPC_VGA_V_PULSE        2u      /* 2 lines negative VSync */
#define RVPC_VGA_V_BACK_PORCH   34u     /* Line 34 prepares row 0; 35..514 active */

/* Framebuffer cell attribute bit: OR with glyph index to invert video */
#define RVPC_VGA_INVERT         0x80u

/* Framebuffer states */
#define RVPC_VGA_STATE_VBLANK   0u
#define RVPC_VGA_STATE_ACTIVE   1u

/* Framebuffer exposed directly for zero-overhead apps & RAM capture tools.
 * Row 15 and col 31 are dummy padding used by branchless 8-col prep. */
extern uint8_t rvpc_vga_fb[RVPC_VGA_ROWS + 1][32];

typedef struct {
    uint16_t min_he;
    uint16_t max_he;
    uint16_t last_he;
    uint32_t frame_count;
} rvpc_vga_timing_t;

/* Initialize TIM2 (HSync, prio 0), TIM1 (VSync slave, prio 1), and PC2 output. */
void rvpc_vga_init(void);

/* Clear all visible cells (and padding) with ch (typically ' '). */
void rvpc_vga_clear(uint8_t ch);

/* Draw a 1-px box border from (r, c) spanning height rows and width cols. */
void rvpc_vga_draw_box(uint8_t r, uint8_t c, uint8_t height, uint8_t width);

/* Write a single character/glyph (bit 7 = invert). */
void rvpc_vga_putc(uint8_t r, uint8_t c, uint8_t ch);

/* Write a null-terminated string starting at (r, c) without wrapping. */
void rvpc_vga_puts(uint8_t r, uint8_t c, const char *s);

/* Lightweight formatted print (%c %s %d %u %x %X with optional width & 0-pad). */
void rvpc_vga_printf(uint8_t r, uint8_t c, const char *fmt, ...);

/* Cell inversion helpers (manipulate bit 7 in rvpc_vga_fb). */
void rvpc_vga_set_invert(uint8_t r, uint8_t c, uint8_t inverted);
void rvpc_vga_toggle_invert(uint8_t r, uint8_t c);

/* Read cell glyph code (masked to 0x7F). */
uint8_t rvpc_vga_get_char(uint8_t r, uint8_t c);

/* Frame sync & timing diagnostics. */
uint32_t rvpc_vga_frame_count(void);
uint8_t  rvpc_vga_in_frame(void);
void     rvpc_vga_wait_vblank(void);
void     rvpc_vga_get_timing(rvpc_vga_timing_t *out);

#ifdef __cplusplus
}
#endif

#endif /* RVPC_VGA_H */
