/*
 * rvpc_hal.h - Umbrella header for the Olimex RVPC (CH32V003) HAL
 * License: MIT
 */

#ifndef RVPC_HAL_H
#define RVPC_HAL_H

#include "rvpc_sys.h"
#include "rvpc_font.h"
#include "rvpc_vga.h"
#include "rvpc_ps2.h"
#include "rvpc_buzzer.h"

#ifdef __cplusplus
extern "C" {
#endif

static inline void rvpc_hal_init(void) {
    rvpc_sys_init();
    rvpc_buzzer_init();
    rvpc_vga_init();
    rvpc_ps2_init();
}

#ifdef __cplusplus
}
#endif

#endif /* RVPC_HAL_H */
