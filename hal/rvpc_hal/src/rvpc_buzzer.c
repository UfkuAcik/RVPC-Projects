/*
 * rvpc_buzzer.c - Non-blocking SysTick-driven piezo buzzer driver (PC4)
 * License: MIT
 */

#include "rvpc_buzzer.h"
#include "rvpc_sys.h"

static uint8_t  bz_playing   = 0u;
static uint8_t  bz_pin_state = 0u;
static uint32_t bz_half_ticks = 0u;
static uint32_t bz_next_toggle = 0u;
static uint32_t bz_end_tick  = 0u;

/* 48-note chromatic scale from A3 (220 Hz) to D#7 (2489 Hz) */
static const uint16_t bz_notes[48] = {
    220,  233,  247,  262,  277,  294,  311,  330,
    349,  370,  392,  415,  440,  466,  494,  523,
    554,  587,  622,  659,  698,  740,  784,  831,
    880,  932,  988, 1047, 1109, 1175, 1245, 1319,
   1397, 1480, 1568, 1661, 1760, 1865, 1976, 2093,
   2217, 2349, 2489, 2637, 2794, 2960, 3136, 3322
};

void rvpc_buzzer_init(void) {
    rvpc_gpio_config(RVPC_BUZZER_PORT, RVPC_BUZZER_PIN, GPIO_Mode_Out_PP);
    RVPC_BUZZER_PORT->BCR = RVPC_BUZZER_PIN;
    bz_playing   = 0u;
    bz_pin_state = 0u;
}

void rvpc_buzzer_stop(void) {
    bz_playing   = 0u;
    bz_pin_state = 0u;
    RVPC_BUZZER_PORT->BCR = RVPC_BUZZER_PIN;
}

void rvpc_buzzer_tone(uint16_t freq_hz, uint16_t duration_ms) {
    if (freq_hz == 0u || duration_ms == 0u) {
        rvpc_buzzer_stop();
        return;
    }

    uint32_t now = rvpc_ticks();
    bz_half_ticks  = RVPC_SYSCLK_HZ / ((uint32_t)freq_hz * 2u);
    bz_next_toggle = now + bz_half_ticks;
    bz_end_tick    = now + ((uint32_t)duration_ms * RVPC_TICKS_PER_MS);
    bz_pin_state   = 1u;
    bz_playing     = 1u;
    RVPC_BUZZER_PORT->BSHR = RVPC_BUZZER_PIN;
}

void rvpc_buzzer_update(void) {
    if (!bz_playing) {
        return;
    }

    uint32_t now = rvpc_ticks();
    if ((int32_t)(now - bz_end_tick) >= 0) {
        rvpc_buzzer_stop();
        return;
    }

    if ((int32_t)(now - bz_next_toggle) >= 0) {
        bz_next_toggle += bz_half_ticks;
        if ((int32_t)(now - bz_next_toggle) >= 0) {
            bz_next_toggle = now + bz_half_ticks;
        }
        bz_pin_state ^= 1u;
        if (bz_pin_state) {
            RVPC_BUZZER_PORT->BSHR = RVPC_BUZZER_PIN;
        } else {
            RVPC_BUZZER_PORT->BCR = RVPC_BUZZER_PIN;
        }
    }
}

uint8_t rvpc_buzzer_is_playing(void) {
    return bz_playing;
}

uint16_t rvpc_buzzer_key_freq(uint8_t scancode, char ascii) {
    uint8_t idx;
    if (ascii >= 'A' && ascii <= 'Z') {
        idx = (uint8_t)(ascii - 'A');          /* 0..25 */
    } else if (ascii >= 'a' && ascii <= 'z') {
        idx = (uint8_t)(ascii - 'a');          /* 0..25 */
    } else if (ascii >= '0' && ascii <= '9') {
        idx = (uint8_t)(26 + (ascii - '0'));   /* 26..35 */
    } else if (ascii > ' ' && ascii <= '~') {
        idx = (uint8_t)(36 + ((uint8_t)ascii % 12u)); /* 36..47 */
    } else {
        idx = (uint8_t)(scancode % 48u);
    }
    return bz_notes[idx];
}
