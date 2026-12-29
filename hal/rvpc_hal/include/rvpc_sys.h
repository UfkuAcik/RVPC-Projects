/*
 * rvpc_sys.h - Core system clock, pin definitions, and SysTick helpers
 * Target: Olimex RVPC (WCH CH32V003J4M6 @ 48 MHz HSI+PLL)
 * License: MIT
 */

#ifndef RVPC_SYS_H
#define RVPC_SYS_H

#include <stdint.h>
#include <ch32v00x.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Olimex RVPC Rev B hardware pin map */
#define RVPC_VSYNC_PORT     GPIOA
#define RVPC_VSYNC_PIN      GPIO_Pin_1   /* Pin 1: PA1 / PD6 -> VGA Pin 14 */

#define RVPC_PS2_DAT_PORT   GPIOA
#define RVPC_PS2_DAT_PIN    GPIO_Pin_2   /* Pin 3: PA2 -> PS/2 Data */

#define RVPC_HSYNC_PORT     GPIOC
#define RVPC_HSYNC_PIN      GPIO_Pin_1   /* Pin 5: PC1 -> VGA Pin 13 */

#define RVPC_VIDEO_PORT     GPIOC
#define RVPC_VIDEO_PIN      GPIO_Pin_2   /* Pin 6: PC2 -> VGA R/G/B resistors */

#define RVPC_BUZZER_PORT    GPIOC
#define RVPC_BUZZER_PIN     GPIO_Pin_4   /* Pin 7: PC4 -> 2N3904 -> Piezo buzzer */

#define RVPC_PS2_CLK_PORT   GPIOD
#define RVPC_PS2_CLK_PIN    GPIO_Pin_1   /* Pin 8: PD1 (shared with SWIO/PGM) */

/* Clock constants (48 MHz internal HSI + PLL) */
#define RVPC_SYSCLK_HZ      48000000UL
#define RVPC_TICKS_PER_US   48UL
#define RVPC_TICKS_PER_MS   48000UL

/* Initialize clocks, AFIO remaps, GPIO ports, and free-running 48 MHz SysTick. */
void rvpc_sys_init(void);

/* Configure a GPIO pin with clock enable (defaults to 50 MHz slew rate). */
void rvpc_gpio_config(GPIO_TypeDef *port, uint16_t pin, GPIOMode_TypeDef mode);

/* Free-running 32-bit 48 MHz counter (never reset after init). */
static inline uint32_t rvpc_ticks(void) {
    return (uint32_t)SysTick->CNT;
}

/* Overflow-safe millisecond uptime helper (wraps ~89s at 32-bit 48 MHz). */
static inline uint32_t rvpc_millis(void) {
    return (uint32_t)SysTick->CNT / RVPC_TICKS_PER_MS;
}

/* Busy-wait delays using the free-running SysTick counter. */
void rvpc_delay_us(uint32_t us);
void rvpc_delay_ms(uint32_t ms);

#ifdef __cplusplus
}
#endif

#endif /* RVPC_SYS_H */
