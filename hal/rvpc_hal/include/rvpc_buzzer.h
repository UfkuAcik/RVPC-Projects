/*
 * rvpc_buzzer.h - Non-blocking SysTick-driven piezo buzzer driver (PC4)
 * License: MIT
 */

#ifndef RVPC_BUZZER_H
#define RVPC_BUZZER_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Initialize PC4 as push-pull output, driven LOW (silent). */
void rvpc_buzzer_init(void);

/* Start a non-blocking square-wave tone (freq_hz == 0 mutes immediately). */
void rvpc_buzzer_tone(uint16_t freq_hz, uint16_t duration_ms);

/* Stop tone immediately and drive PC4 LOW. */
void rvpc_buzzer_stop(void);

/* Service tone toggling; call frequently from the main loop. */
void rvpc_buzzer_update(void);

/* Returns 1 while a tone is actively playing. */
uint8_t rvpc_buzzer_is_playing(void);

/* Map any keyboard press to a distinct musical frequency (220..2489 Hz). */
uint16_t rvpc_buzzer_key_freq(uint8_t scancode, char ascii);

#ifdef __cplusplus
}
#endif

#endif /* RVPC_BUZZER_H */
