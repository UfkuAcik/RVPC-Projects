/*
 * 04-media-player - Real-time audio & video streaming receiver for Olimex RVPC
 * Receives video (128x64 1-bit) + audio (HQ 31.475 kHz ultrasonic PWM from 6-bit PCM,
 * OR Retro 8-bit square wave) over WCH-LinkE non-halting DMDATA0/DMDATA1 mailbox
 * while VGA runs smoothly at prio 0.
 *
 * Protocol (Host -> MCU via DMDATA0 @ 0xE00000F4):
 *   Bit 31: toggle (flips on every packet; MCU never halts)
 *   Bit 30: is_cmd (0 = DATA, 1 = CMD)
 *   If is_cmd == 1:
 *     Bits 29..26: cmd (0..15)
 *       0 = NOP / ping
 *       1 = SEEK_FB    (arg = byte offset 0..1023, sets target=VIDEO)
 *       2 = AUDIO_PCM  (arg = rate_div 1..15, default 5 -> 6295 Hz, sets target=AUDIO, mode=PWM)
 *       3 = RETRO_TONE (arg[12:0] = freq_hz, arg[25:13] = dur_ms, mode=RETRO)
 *       4 = AUDIO_MUTE (mutes PC4 & flushes PCM ring)
 *       5 = CLEAR_FB   (arg[7:0] = fill byte)
 *       6 = SKIP_FB    (arg[9:0] = advance fb_ptr, sets target=VIDEO)
 *   If is_cmd == 0 (DATA):
 *     In VIDEO mode: bits[29:24] = skip bytes (0..63), bits[23:0] = 3 raw FB bytes (LSB first)
 *     In AUDIO mode: bits[23:0] = 4 packed 6-bit unsigned PCM samples (0..63)
 *
 * Telemetry (MCU -> Host via DMDATA1 @ 0xE00000F8):
 *   Bits 31..24: audio_ring used samples (0..255)
 *   Bits 23..16: mode (0=HQ PWM, 1=RETRO, 2=IDLE)
 *   Bits 15..0:  received packet counter (mod 65536)
 *
 * License: MIT
 */

#include <stdint.h>
#include "rvpc_hal.h"

#define DM_DATA0    ((volatile uint32_t *)0xE00000F4u)
#define DM_DATA1    ((volatile uint32_t *)0xE00000F8u)

#define AUDIO_RING_SZ   256u
#define AUDIO_RING_MASK 255u

/* Shared audio state accessed from TIM2_IRQHandler (31.475 kHz) */
static volatile uint8_t  audio_ring[AUDIO_RING_SZ];
static volatile uint8_t  a_head = 0u;       /* written by main loop */
static volatile uint8_t  a_tail = 0u;       /* read by TIM2 ISR */
static volatile uint8_t  a_rate_div = 4u;   /* 4 -> 31475 / 4 = 7869 Hz PCM */
static volatile uint8_t  a_sub_step = 0u;
static volatile uint8_t  a_prev_s = 0u;
static volatile uint8_t  a_next_s = 0u;
static volatile uint8_t  a_sd_acc = 32u;    /* continuous 31.475 kHz Sigma-Delta accumulator */
static volatile uint8_t  a_mode = 2u;       /* 0=Clean PWM, 1=Retro 8-bit, 2=Muted/Idle, 3=Loud 31.5k SDM */

/* Retro 8-bit square-wave synthesizer (driven inside TIM2_IRQHandler) */
static volatile uint16_t retro_half_period = 0u; /* in 31.475 kHz ticks */
static volatile uint16_t retro_cnt = 0u;
static volatile uint32_t retro_ticks_left = 0u;  /* duration in 31.475 kHz ticks */
static volatile uint8_t  retro_state = 0u;

/* Called from TIM2_IRQHandler at 31.475 kHz; returns PWM width (0..126 ticks) or drives SDM directly */
uint16_t rvpc_gfx_audio_pwm(void) {
    if (a_mode == 0u || a_mode == 3u) {
        /* Zero-multiply 4x linear interpolation (7869 Hz -> 31.475 kHz) */
        uint8_t step = a_sub_step;
        uint8_t p = a_prev_s;
        uint8_t n = a_next_s;
        if (step == 0u) {
            p = n;
            a_prev_s = p;
            uint8_t t = a_tail;
            if (t != a_head) {
                n = audio_ring[t];
                a_tail = (uint8_t)((t + 1u) & AUDIO_RING_MASK);
            } else {
                /* Gentle ramp to zero on underrun (no crackle/buzz) */
                if (n > 0u) n--;
            }
            a_next_s = n;
        }

        uint16_t interp;
        if (step == 0u)      interp = p;
        else if (step == 1u) interp = (uint16_t)(((uint16_t)p + (uint16_t)p + (uint16_t)p + (uint16_t)n) >> 2);
        else if (step == 2u) interp = (uint16_t)(((uint16_t)p + (uint16_t)n) >> 1);
        else                 interp = (uint16_t)(((uint16_t)p + (uint16_t)n + (uint16_t)n + (uint16_t)n) >> 2);

        if (++step >= 4u) step = 0u;
        a_sub_step = step;

        if (interp == 0u) {
            RVPC_BUZZER_PORT->BCR = RVPC_BUZZER_PIN;
            a_sd_acc = 32u;
            return 0u;
        }
        if (a_mode == 0u) {
            /* Clean ultrasonic hardware-timed PWM: 0..126 CPU cycles @ 48 MHz */
            return (uint16_t)(interp << 1);
        }
        /* Loud 31.475 kHz continuous gated Sigma-Delta (full 5Vpp swing, zero wait) */
        uint16_t acc = (uint16_t)a_sd_acc + interp;
        if (acc >= 64u) {
            acc -= 64u;
            RVPC_BUZZER_PORT->BSHR = RVPC_BUZZER_PIN;
        } else {
            RVPC_BUZZER_PORT->BCR = RVPC_BUZZER_PIN;
        }
        a_sd_acc = (uint8_t)acc;
        return 0u;
    } else if (a_mode == 1u) {
        /* Retro 8-bit square-wave tone generator */
        if (retro_ticks_left > 0u && retro_half_period > 0u) {
            retro_ticks_left--;
            if (++retro_cnt >= retro_half_period) {
                retro_cnt = 0u;
                retro_state ^= 1u;
                if (retro_state) {
                    RVPC_BUZZER_PORT->BSHR = RVPC_BUZZER_PIN;
                } else {
                    RVPC_BUZZER_PORT->BCR = RVPC_BUZZER_PIN;
                }
            }
        } else {
            RVPC_BUZZER_PORT->BCR = RVPC_BUZZER_PIN;
        }
    } else {
        RVPC_BUZZER_PORT->BCR = RVPC_BUZZER_PIN;
    }
    return 0u;
}

static void draw_waiting_screen(void) {
    rvpc_gfx_clear(0x00u);
    rvpc_gfx_rect(2, 2, 124, 60, RVPC_GFX_WHITE);
    rvpc_gfx_rect(4, 4, 120, 56, RVPC_GFX_WHITE);
    rvpc_gfx_puts(18, 12, "RVPC MEDIA PLAYER", RVPC_GFX_WHITE);
    rvpc_gfx_hline(14, 20, 100, RVPC_GFX_WHITE);
    rvpc_gfx_puts(16, 26, "WCH-LINKE STREAMER", RVPC_GFX_WHITE);
    rvpc_gfx_puts(20, 36, "HQ PWM / 8-BIT", RVPC_GFX_WHITE);
    rvpc_gfx_puts(22, 48, "WAITING FOR PC...", RVPC_GFX_WHITE);
}

static inline void publish_telemetry(uint16_t rx_count) {
    uint8_t used = (uint8_t)((a_head - a_tail) & AUDIO_RING_MASK);
    *DM_DATA1 = ((uint32_t)used << 24) | ((uint32_t)a_mode << 16) | (uint32_t)rx_count;
}

int main(void) {
    rvpc_hal_init();
    /* Ensure buzzer pin is completely quiet at boot */
    RVPC_BUZZER_PORT->BCR = RVPC_BUZZER_PIN;

    draw_waiting_screen();

    uint8_t  last_toggle = 0u;
    uint8_t  target_audio = 0u; /* 0=VIDEO, 1=AUDIO PCM */
    uint16_t fb_ptr = 0u;
    uint16_t rx_count = 0u;
    uint32_t last_frame_pub = 0u;
    uint8_t  connected = 0u;
    uint8_t *const fb_flat = &rvpc_gfx_fb[0][0];

    /* Seed DM_DATA0/DM_DATA1 so host sees ready state immediately */
    *DM_DATA0 = 0u;
    publish_telemetry(0u);

    for (;;) {
        uint32_t d0 = *DM_DATA0;
        uint8_t  tog = (uint8_t)(d0 >> 31);

        if (tog != last_toggle) {
            last_toggle = tog;
            rx_count++;
            if (!connected) {
                connected = 1u;
                rvpc_gfx_clear(0x00u);
            }

            if (d0 & 0x40000000u) {
                /* Control command */
                uint8_t  cmd = (uint8_t)((d0 >> 26) & 0x0Fu);
                uint32_t arg = d0 & 0x03FFFFFFu;
                switch (cmd) {
                    case 1u: /* SEEK_FB */
                        fb_ptr = (uint16_t)(arg & 0x3FFu);
                        target_audio = 0u;
                        break;
                    case 2u: /* AUDIO_PCM (bit 4 = 0 Clean PWM, bit 4 = 1 Loud 31.5k SDM) */
                        a_rate_div = (uint8_t)((arg & 0x0Fu) ? (arg & 0x0Fu) : 4u);
                        a_mode = (arg & 0x10u) ? 3u : 0u;
                        target_audio = 1u;
                        break;
                    case 3u: { /* RETRO_TONE */
                        uint16_t freq = (uint16_t)(arg & 0x1FFFu);
                        uint16_t dur_ms = (uint16_t)((arg >> 13) & 0x1FFFu);
                        a_mode = 1u;
                        if (freq >= 40u && dur_ms > 0u) {
                            retro_half_period = (uint16_t)(15738u / freq);
                            if (retro_half_period == 0u) retro_half_period = 1u;
                            retro_ticks_left = (uint32_t)dur_ms * 31u;
                        } else {
                            retro_half_period = 0u;
                            retro_ticks_left = 0u;
                            RVPC_BUZZER_PORT->BCR = RVPC_BUZZER_PIN;
                        }
                        break;
                    }
                    case 4u: /* AUDIO_MUTE */
                        a_mode = 2u;
                        a_head = a_tail = a_sub_step = 0u;
                        a_prev_s = a_next_s = 0u;
                        a_sd_acc = 32u;
                        retro_half_period = 0u;
                        retro_ticks_left = 0u;
                        RVPC_BUZZER_PORT->BCR = RVPC_BUZZER_PIN;
                        break;
                    case 5u: /* CLEAR_FB */
                        rvpc_gfx_clear((uint8_t)(arg & 0xFFu));
                        fb_ptr = 0u;
                        target_audio = 0u;
                        break;
                    case 6u: /* SKIP_FB */
                        fb_ptr = (uint16_t)((fb_ptr + (arg & 0x3FFu)) & 0x3FFu);
                        target_audio = 0u;
                        break;
                    default:
                        break;
                }
            } else if (target_audio) {
                /* Audio PCM6 DATA: 4 packed 6-bit unsigned samples (0..63) in bits 23..0 */
                uint8_t h = a_head;
                uint8_t t = a_tail;
                uint8_t free_bytes = (uint8_t)((t - h - 1u) & AUDIO_RING_MASK);
                if (free_bytes >= 4u) {
                    audio_ring[h] = (uint8_t)(d0 & 0x3Fu);
                    h = (uint8_t)((h + 1u) & AUDIO_RING_MASK);
                    audio_ring[h] = (uint8_t)((d0 >> 6) & 0x3Fu);
                    h = (uint8_t)((h + 1u) & AUDIO_RING_MASK);
                    audio_ring[h] = (uint8_t)((d0 >> 12) & 0x3Fu);
                    h = (uint8_t)((h + 1u) & AUDIO_RING_MASK);
                    audio_ring[h] = (uint8_t)((d0 >> 18) & 0x3Fu);
                    h = (uint8_t)((h + 1u) & AUDIO_RING_MASK);
                    a_head = h;
                }
            } else {
                /* Video DATA: skip 0..63 bytes (bits 29..24), write 3 raw bytes (bits 23..0) */
                uint16_t skip = (uint16_t)((d0 >> 24) & 0x3Fu);
                fb_ptr = (uint16_t)((fb_ptr + skip) & 0x3FFu);
                fb_flat[fb_ptr] = (uint8_t)(d0 & 0xFFu);
                fb_ptr = (uint16_t)((fb_ptr + 1u) & 0x3FFu);
                fb_flat[fb_ptr] = (uint8_t)((d0 >> 8) & 0xFFu);
                fb_ptr = (uint16_t)((fb_ptr + 1u) & 0x3FFu);
                fb_flat[fb_ptr] = (uint8_t)((d0 >> 16) & 0xFFu);
                fb_ptr = (uint16_t)((fb_ptr + 1u) & 0x3FFu);
            }

            /* Fast telemetry update every 4 packets */
            if ((rx_count & 3u) == 0u) {
                publish_telemetry(rx_count);
            }
        }

        /* Idle heartbeat blink while waiting + periodic telemetry refresh */
        uint32_t fc = rvpc_gfx_frame_count();
        if (fc != last_frame_pub) {
            last_frame_pub = fc;
            publish_telemetry(rx_count);
            if (!connected) {
                uint8_t dot = (uint8_t)((fc >> 4) & 3u);
                for (int i = 0; i < 3; i++) {
                    rvpc_gfx_fill_rect(54 + i * 8, 56, 4, 2, (i == dot) ? RVPC_GFX_WHITE : RVPC_GFX_BLACK);
                }
            }
        }
    }
}
