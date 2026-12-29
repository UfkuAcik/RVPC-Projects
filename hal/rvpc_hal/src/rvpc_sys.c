/*
 * rvpc_sys.c - System clock, GPIO helper, free-running SysTick, weak faults
 * License: MIT
 */

#include "rvpc_sys.h"

void rvpc_sys_init(void) {
    NVIC_PriorityGroupConfig(NVIC_PriorityGroup_1);
    SystemCoreClockUpdate();

    /* Release PA1/PA2 from external crystal oscillator for VGA VSync & PS/2 Data */
    RCC_HSEConfig(RCC_HSE_OFF);
    GPIO_PinRemapConfig(GPIO_Remap_PA1_2, DISABLE);

    RCC_APB2PeriphClockCmd(
        RCC_APB2Periph_AFIO | RCC_APB2Periph_GPIOA | RCC_APB2Periph_GPIOC | RCC_APB2Periph_GPIOD,
        ENABLE
    );

    /* Free-running 32-bit SysTick up-counter at full 48 MHz HCLK (no interrupt).
     * Never reset SysTick->CNT after this point so all modules can share it safely. */
    SysTick->CTLR = 0u;
    SysTick->SR   = 0u;
    SysTick->CNT  = 0u;
    SysTick->CTLR = 0x05u; /* STE=1 (enable), STCLK=1 (HCLK/1 = 48 MHz) */
}

void rvpc_gpio_config(GPIO_TypeDef *port, uint16_t pin, GPIOMode_TypeDef mode) {
    if (port == GPIOA) {
        RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA, ENABLE);
    } else if (port == GPIOC) {
        RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOC, ENABLE);
    } else if (port == GPIOD) {
        RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOD, ENABLE);
    }

    GPIO_InitTypeDef cfg = {0};
    cfg.GPIO_Pin   = pin;
    cfg.GPIO_Mode  = mode;
    cfg.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(port, &cfg);
}

void rvpc_delay_us(uint32_t us) {
    uint32_t start = rvpc_ticks();
    uint32_t wait  = us * RVPC_TICKS_PER_US;
    while ((uint32_t)(rvpc_ticks() - start) < wait) {
        /* wait */
    }
}

void rvpc_delay_ms(uint32_t ms) {
    while (ms--) {
        rvpc_delay_us(1000u);
    }
}

void NMI_Handler(void) __attribute__((weak, interrupt("WCH-Interrupt-fast")));
void NMI_Handler(void) {
}

void HardFault_Handler(void) __attribute__((weak, interrupt("WCH-Interrupt-fast")));
void HardFault_Handler(void) {
    while (1) {
    }
}
