/*
 * rvpc_gfx.h - Zero-jitter 128x64 1-bit full-screen bitmap VGA engine (640x480@60Hz)
 * Enable by compiling with -D RVPC_VGA_MODE_GFX
 * License: MIT
 */

#ifndef RVPC_GFX_HDR_H
#define RVPC_GFX_HDR_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RVPC_GFX_W          128u
#define RVPC_GFX_H          64u
#define RVPC_GFX_STRIDE     16u   /* 128 / 8 bytes per scanline */

/* Vertical centering: 64 rows * 7 scanlines = 448 active lines inside 35..514 */
#define RVPC_GFX_H_PERIOD       1524u   /* 31.475 kHz */
#define RVPC_GFX_H_PULSE        183u    /* 3.813 us */
#define RVPC_GFX_H_START_TARGET 336u    /* SRAM phase-lock start tick */
#define RVPC_GFX_V_PERIOD       524u    /* 59.953 Hz */
#define RVPC_GFX_V_PULSE        2u
#define RVPC_GFX_V_START        51u     /* First active line (51..498) */
#define RVPC_GFX_V_END          499u    /* Exclusive end (448 lines) */

/* Drawing color modes */
#define RVPC_GFX_BLACK      0u
#define RVPC_GFX_WHITE      1u
#define RVPC_GFX_XOR        2u

/* 1024-byte 1-bit framebuffer (MSB of each byte = leftmost pixel) */
extern uint8_t rvpc_gfx_fb[RVPC_GFX_H][RVPC_GFX_STRIDE];

/* Optional 31.475 kHz scanline audio hook for real-time playback firmware */
#ifdef RVPC_GFX_AUDIO_CALLBACK
extern void rvpc_gfx_audio_tick(void);
#endif
#ifdef RVPC_GFX_AUDIO_PWM
/* Returns ultrasonic PWM pulse width in 48 MHz ticks (0 = off/external, 1..240 = pulse). */
extern uint16_t rvpc_gfx_audio_pwm(void);
#endif

/* Initialize TIM2 (HSync prio 0), TIM1 slave (VSync prio 1), and PC2 output. */
void rvpc_gfx_init(void);

/* Clear framebuffer with byte pattern (0x00 = black, 0xFF = white). */
void rvpc_gfx_clear(uint8_t fill_byte);

/* Pixel & geometric primitives (all safely clipped to 0..127, 0..63). */
void    rvpc_gfx_pixel(int x, int y, uint8_t color);
uint8_t rvpc_gfx_get_pixel(int x, int y);
void    rvpc_gfx_hline(int x, int y, int w, uint8_t color);
void    rvpc_gfx_vline(int x, int y, int h, uint8_t color);
void    rvpc_gfx_line(int x0, int y0, int x1, int y1, uint8_t color);
void    rvpc_gfx_rect(int x, int y, int w, int h, uint8_t color);
void    rvpc_gfx_fill_rect(int x, int y, int w, int h, uint8_t color);

/* Compact 4x5 HUD bitmap font (uppercase A-Z, 0-9, basic punctuation). */
void rvpc_gfx_putc(int x, int y, char ch, uint8_t color);
void rvpc_gfx_puts(int x, int y, const char *s, uint8_t color);
void rvpc_gfx_put_int(int x, int y, int32_t val, uint8_t color);

/* Frame synchronization & timing diagnostics. */
uint32_t rvpc_gfx_frame_count(void);
uint8_t  rvpc_gfx_in_frame(void);
void     rvpc_gfx_wait_vblank(void);
void     rvpc_gfx_get_timing(uint16_t *min_he, uint16_t *max_he, uint16_t *last_he);

#ifdef __cplusplus
}
#endif

#endif /* RVPC_GFX_HDR_H */
