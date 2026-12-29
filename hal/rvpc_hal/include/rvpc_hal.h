/*
 * rvpc_hal.h - Umbrella header for the Olimex RVPC (CH32V003) HAL
 * Define RVPC_VGA_MODE_GFX in build_flags to use 128x64 1-bit bitmap graphics.
 * License: MIT
 */

#ifndef RVPC_HAL_H
#define RVPC_HAL_H

#include "rvpc_sys.h"
#include "rvpc_font.h"
#ifdef RVPC_VGA_MODE_GFX
#include "rvpc_gfx.h"
#else
#include "rvpc_vga.h"
#endif
#include "rvpc_ps2.h"
#include "rvpc_buzzer.h"

#ifdef __cplusplus
extern "C" {
#endif

static inline void rvpc_hal_init(void) {
    rvpc_sys_init();
    rvpc_buzzer_init();
#ifdef RVPC_VGA_MODE_GFX
    rvpc_gfx_init();
#else
    rvpc_vga_init();
#endif
    rvpc_ps2_init();
}

#ifdef __cplusplus
}
#endif

#endif /* RVPC_HAL_H */
