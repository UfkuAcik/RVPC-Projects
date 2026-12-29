/*
 * 04-media-player - Real-time audio & video streaming receiver for Olimex RVPC
 * Self-tagged STATELESS packet protocol over non-halting WCH-LinkE DMDATA0/DMDATA1:
 *   It is mathematically IMPOSSIBLE for audio bytes to corrupt the framebuffer
 *   or for video bytes to enter the buzzer audio ring — even if a packet is missed!
 *
 * Packet Format (Host -> MCU via DMDATA0 @ 0xE00000F4):
 *   Bit 31:    toggle (flips every packet; CPU never halts)
 *   Bits 30..29 (ptype):
 *     0 = VIDEO_ABS  : bits[28:20] = 9-bit slot (0..511), bits[15:0] = 2 raw FB bytes (LE)
 *     1 = AUDIO_PDM  : bits[23:0]  = 3 raw 31.475 kHz 1-bit PDM bytes (MSB shifted out first)
 *     3 = CTRL       : bits[28:25] = cmd (0=NOP, 1=MUTE, 2=CLEAR_FB), bits[24:0] = arg
 *
 * Telemetry (MCU -> Host via DMDATA1 @ 0xE00000F8):
 *   Bits 31..24: audio_ring used bytes (0..255)
 *   Bits 23..16: mode (0=31.5kHz 1-bit audio, 1=Muted/Idle)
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

/* Shared audio state accessed from TIM2_IRQHandler (31.475 kHz, ZERO busy-wait!) */
static volatile uint8_t  audio_ring[AUDIO_RING_SZ];
static volatile uint8_t  a_head = 0u;       /* written by main loop */
static volatile uint8_t  a_tail = 0u;       /* read by TIM2 ISR */
static volatile uint8_t  a_bit_idx = 0u;
static volatile uint8_t  a_cur_byte = 0u;
static volatile uint8_t  a_mode = 1u;       /* 0=31.5kHz 1-bit audio, 1=Muted/Idle */

/* Ultra-fast ~12-instruction 31.475 kHz scanline audio hook (ZERO jitter, ZERO busy-wait!) */
void rvpc_gfx_audio_tick(void) {
    if (a_mode == 0u) {
        if (a_bit_idx == 0u) {
            uint8_t t = a_tail;
            if (t != a_head) {
                a_cur_byte = audio_ring[t];
                a_tail = (uint8_t)((t + 1u) & AUDIO_RING_MASK);
                a_bit_idx = 8u;
            } else {
                /* Underrun: park PC4 LOW cleanly (dead silent, zero buzz) */
                RVPC_BUZZER_PORT->BCR = RVPC_BUZZER_PIN;
                return;
            }
        }
        if (a_cur_byte & 0x80u) {
            RVPC_BUZZER_PORT->BSHR = RVPC_BUZZER_PIN;
        } else {
            RVPC_BUZZER_PORT->BCR = RVPC_BUZZER_PIN;
        }
        a_cur_byte = (uint8_t)(a_cur_byte << 1);
        a_bit_idx--;
    } else {
        RVPC_BUZZER_PORT->BCR = RVPC_BUZZER_PIN;
    }
}

static void draw_waiting_screen(void) {
    rvpc_gfx_clear(0x00u);
    rvpc_gfx_rect(2, 2, 124, 60, RVPC_GFX_WHITE);
    rvpc_gfx_rect(4, 4, 120, 56, RVPC_GFX_WHITE);
    rvpc_gfx_puts(18, 12, "RVPC MEDIA PLAYER", RVPC_GFX_WHITE);
    rvpc_gfx_hline(14, 20, 100, RVPC_GFX_WHITE);
    rvpc_gfx_puts(16, 26, "WCH-LINKE STREAMER", RVPC_GFX_WHITE);
    rvpc_gfx_puts(12, 36, "CLEAR 1-BIT / 31.5KHZ", RVPC_GFX_WHITE);
    rvpc_gfx_puts(22, 48, "WAITING FOR PC...", RVPC_GFX_WHITE);
}

static inline void publish_telemetry(uint16_t rx_count) {
    uint8_t used = (uint8_t)((a_head - a_tail) & AUDIO_RING_MASK);
    *DM_DATA1 = ((uint32_t)used << 24) | ((uint32_t)a_mode << 16) | (uint32_t)rx_count;
}

int main(void) {
    rvpc_hal_init();
    RVPC_BUZZER_PORT->BCR = RVPC_BUZZER_PIN;

    draw_waiting_screen();

    uint8_t   last_toggle = 0u;
    uint16_t  rx_count = 0u;
    uint32_t  last_frame_pub = 0u;
    uint8_t   connected = 0u;
    uint16_t *const fb16 = (uint16_t *)&rvpc_gfx_fb[0][0];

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

            uint8_t ptype = (uint8_t)((d0 >> 29) & 0x03u);
            if (ptype == 0u) {
                /* VIDEO_ABS: 9-bit slot (0..511) -> direct 16-bit write (2 bytes) */
                uint16_t slot = (uint16_t)((d0 >> 20) & 0x1FFu);
                fb16[slot] = (uint16_t)(d0 & 0xFFFFu);
            } else if (ptype == 1u) {
                /* AUDIO_PDM: 3 raw 31.475 kHz 1-bit PDM bytes */
                a_mode = 0u;
                uint8_t h = a_head;
                uint8_t t = a_tail;
                uint8_t free_b = (uint8_t)((t - h - 1u) & AUDIO_RING_MASK);
                if (free_b >= 3u) {
                    audio_ring[h] = (uint8_t)(d0 & 0xFFu);
                    h = (uint8_t)((h + 1u) & AUDIO_RING_MASK);
                    audio_ring[h] = (uint8_t)((d0 >> 8) & 0xFFu);
                    h = (uint8_t)((h + 1u) & AUDIO_RING_MASK);
                    audio_ring[h] = (uint8_t)((d0 >> 16) & 0xFFu);
                    h = (uint8_t)((h + 1u) & AUDIO_RING_MASK);
                    a_head = h;
                }
            } else if (ptype == 3u) {
                /* CTRL: 0=NOP, 1=MUTE, 2=CLEAR_FB */
                uint8_t cmd = (uint8_t)((d0 >> 25) & 0x0Fu);
                uint8_t arg = (uint8_t)(d0 & 0xFFu);
                if (cmd == 1u) {
                    a_mode = 1u;
                    a_head = a_tail = a_bit_idx = 0u;
                    a_cur_byte = 0u;
                    RVPC_BUZZER_PORT->BCR = RVPC_BUZZER_PIN;
                } else if (cmd == 2u) {
                    rvpc_gfx_clear(arg);
                }
            }

            if ((rx_count & 7u) == 0u) {
                publish_telemetry(rx_count);
            }
        }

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
