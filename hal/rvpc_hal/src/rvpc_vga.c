/*
 * rvpc_vga.c - Zero-jitter 640x480@60Hz (31x15 text) monochrome VGA engine
 * 48 MHz TIM2 (HSync, prio 0) + TIM1 slave (VSync) + .highcode SRAM phase lock
 * License: MIT
 */

#include "rvpc_vga.h"
#ifndef RVPC_VGA_MODE_GFX
#include "rvpc_font.h"
#include "rvpc_sys.h"

#include <stdarg.h>

/* Pre-split 8x8 font table in Flash (4 KB) */
const uint32_t rvpc_font_data[8][128] = {
    RVPC_FONT_ROW(0),
    RVPC_FONT_ROW(1),
    RVPC_FONT_ROW(2),
    RVPC_FONT_ROW(3),
    RVPC_FONT_ROW(4),
    RVPC_FONT_ROW(5),
    RVPC_FONT_ROW(6),
    RVPC_FONT_ROW(7)
};

/* Exposed 31x15 text framebuffer + 1 dummy row & 32-byte stride for branchless shifts */
uint8_t rvpc_vga_fb[RVPC_VGA_ROWS + 1][32];

/* Double-buffered ping-pong prepared scanlines (256 B) */
static uint32_t vga_line_buf[2][32];

/* State & timing diagnostics */
static volatile uint8_t  vga_state      = RVPC_VGA_STATE_VBLANK;
static volatile uint32_t vga_frame_cnt  = 0u;
volatile uint16_t        rvpc_vga_max_he  = 0u;
volatile uint16_t        rvpc_vga_min_he  = 0u;
volatile uint16_t        rvpc_vga_last_he = 0u;

void rvpc_vga_init(void) {
    rvpc_vga_clear(' ');

    rvpc_gpio_config(RVPC_VIDEO_PORT, RVPC_VIDEO_PIN, GPIO_Mode_Out_PP);
    rvpc_gpio_config(RVPC_HSYNC_PORT, RVPC_HSYNC_PIN, GPIO_Mode_AF_PP);
    rvpc_gpio_config(RVPC_VSYNC_PORT, RVPC_VSYNC_PIN, GPIO_Mode_AF_PP);
    RVPC_VIDEO_PORT->BCR = RVPC_VIDEO_PIN;

    /* HSync: TIM2 CH4 @ PC1 (partial remap 1), 48 MHz tick, 31.475 kHz */
    GPIO_PinRemapConfig(GPIO_PartialRemap1_TIM2, ENABLE);
    RCC_APB1PeriphClockCmd(RCC_APB1Periph_TIM2, ENABLE);

    TIM_TimeBaseInitTypeDef tb = {0};
    tb.TIM_Period        = RVPC_VGA_H_PERIOD;
    tb.TIM_Prescaler     = 0u;
    tb.TIM_CounterMode   = TIM_CounterMode_Up;
    tb.TIM_ClockDivision = TIM_CKD_DIV1;
    TIM_TimeBaseInit(TIM2, &tb);

    TIM_OCInitTypeDef oc = {0};
    oc.TIM_OCMode      = TIM_OCMode_PWM1;
    oc.TIM_OutputState = TIM_OutputState_Enable;
    oc.TIM_Pulse       = RVPC_VGA_H_PULSE;
    oc.TIM_OCPolarity  = TIM_OCPolarity_Low;
    TIM_OC4Init(TIM2, &oc);
    TIM_OC4PreloadConfig(TIM2, TIM_OCPreload_Disable);
    TIM_CtrlPWMOutputs(TIM2, ENABLE);
    TIM_ARRPreloadConfig(TIM2, ENABLE);
    TIM_ITConfig(TIM2, TIM_IT_Update, ENABLE);

    /* TIM2 gets HIGHEST NVIC priority (0) for zero scanline preemption */
    NVIC_InitTypeDef nvic = {0};
    nvic.NVIC_IRQChannel                   = TIM2_IRQn;
    nvic.NVIC_IRQChannelPreemptionPriority = 0;
    nvic.NVIC_IRQChannelSubPriority        = 0;
    nvic.NVIC_IRQChannelCmd                = ENABLE;
    NVIC_Init(&nvic);

    /* VSync: TIM1 CH2 @ PA1 (partial remap 2), slave of TIM2 OC4Ref */
    GPIO_PinRemapConfig(GPIO_PartialRemap2_TIM1, ENABLE);
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_TIM1, ENABLE);

    TIM_SelectOutputTrigger(TIM2, TIM_TRGOSource_OC4Ref);
    TIM_SelectInputTrigger(TIM1, TIM_TS_ITR1);
    TIM_SelectSlaveMode(TIM1, TIM_SlaveMode_External1);
    TIM_CounterModeConfig(TIM1, TIM_CounterMode_Up);
    TIM_SetAutoreload(TIM1, RVPC_VGA_V_PERIOD);

    oc.TIM_Pulse = RVPC_VGA_V_PULSE;
    TIM_OC2Init(TIM1, &oc);
    TIM_OC2PreloadConfig(TIM1, TIM_OCPreload_Disable);
    TIM_CtrlPWMOutputs(TIM1, ENABLE);
    TIM_ARRPreloadConfig(TIM1, ENABLE);
    TIM_ITConfig(TIM1, TIM_IT_Update, ENABLE);

    nvic.NVIC_IRQChannel                   = TIM1_UP_IRQn;
    nvic.NVIC_IRQChannelPreemptionPriority = 1;
    nvic.NVIC_IRQChannelSubPriority        = 1;
    nvic.NVIC_IRQChannelCmd                = ENABLE;
    NVIC_Init(&nvic);

    /* Start slave first, then master */
    TIM_Cmd(TIM1, ENABLE);
    TIM_Cmd(TIM2, ENABLE);
}

void rvpc_vga_clear(uint8_t ch) {
    for (uint32_t r = 0u; r <= RVPC_VGA_ROWS; r++) {
        for (uint32_t c = 0u; c < 32u; c++) {
            rvpc_vga_fb[r][c] = ch;
        }
    }
}

void rvpc_vga_draw_box(uint8_t r, uint8_t c, uint8_t height, uint8_t width) {
    if (height < 2u || width < 2u || r >= RVPC_VGA_ROWS || c >= RVPC_VGA_COLS) {
        return;
    }
    uint8_t r2 = (uint8_t)(r + height - 1u);
    uint8_t c2 = (uint8_t)(c + width - 1u);
    if (r2 >= RVPC_VGA_ROWS) r2 = RVPC_VGA_ROWS - 1u;
    if (c2 >= RVPC_VGA_COLS) c2 = RVPC_VGA_COLS - 1u;

    rvpc_vga_fb[r][c]   = RVPC_GLYPH_TL;
    rvpc_vga_fb[r][c2]  = RVPC_GLYPH_TR;
    rvpc_vga_fb[r2][c]  = RVPC_GLYPH_BL;
    rvpc_vga_fb[r2][c2] = RVPC_GLYPH_BR;

    for (uint8_t x = (uint8_t)(c + 1u); x < c2; x++) {
        rvpc_vga_fb[r][x]  = RVPC_GLYPH_TOP;
        rvpc_vga_fb[r2][x] = RVPC_GLYPH_BOT;
    }
    for (uint8_t y = (uint8_t)(r + 1u); y < r2; y++) {
        rvpc_vga_fb[y][c]  = RVPC_GLYPH_LEFT;
        rvpc_vga_fb[y][c2] = RVPC_GLYPH_RIGHT;
    }
}

void rvpc_vga_putc(uint8_t r, uint8_t c, uint8_t ch) {
    if (r < RVPC_VGA_ROWS && c < RVPC_VGA_COLS) {
        rvpc_vga_fb[r][c] = ch;
    }
}

void rvpc_vga_puts(uint8_t r, uint8_t c, const char *s) {
    if (r >= RVPC_VGA_ROWS || !s) {
        return;
    }
    while (*s && c < RVPC_VGA_COLS) {
        rvpc_vga_fb[r][c++] = (uint8_t)(*s++);
    }
}

static void vga_emit_uint(uint8_t r, uint8_t *col, uint32_t val, uint8_t base,
                          uint8_t upper, uint8_t width, char pad) {
    static const char hex_l[] = "0123456789abcdef";
    static const char hex_u[] = "0123456789ABCDEF";
    const char *digits = upper ? hex_u : hex_l;
    char buf[12];
    uint8_t len = 0u;

    if (val == 0u) {
        buf[len++] = '0';
    } else {
        while (val > 0u && len < sizeof(buf)) {
            buf[len++] = digits[val % base];
            val /= base;
        }
    }
    while (len < width && *col < RVPC_VGA_COLS) {
        rvpc_vga_fb[r][(*col)++] = (uint8_t)pad;
        width--;
    }
    while (len > 0u && *col < RVPC_VGA_COLS) {
        rvpc_vga_fb[r][(*col)++] = (uint8_t)buf[--len];
    }
}

void rvpc_vga_printf(uint8_t r, uint8_t c, const char *fmt, ...) {
    if (r >= RVPC_VGA_ROWS || !fmt) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);

    while (*fmt && c < RVPC_VGA_COLS) {
        if (*fmt != '%') {
            rvpc_vga_fb[r][c++] = (uint8_t)(*fmt++);
            continue;
        }
        fmt++;
        char pad = ' ';
        uint8_t width = 0u;
        if (*fmt == '0') {
            pad = '0';
            fmt++;
        }
        while (*fmt >= '0' && *fmt <= '9') {
            width = (uint8_t)(width * 10u + (uint8_t)(*fmt - '0'));
            fmt++;
        }
        switch (*fmt) {
            case '%':
                rvpc_vga_fb[r][c++] = '%';
                break;
            case 'c':
                rvpc_vga_fb[r][c++] = (uint8_t)va_arg(ap, int);
                break;
            case 's': {
                const char *s = va_arg(ap, const char *);
                if (!s) s = "";
                while (*s && c < RVPC_VGA_COLS) {
                    rvpc_vga_fb[r][c++] = (uint8_t)(*s++);
                }
                break;
            }
            case 'd': {
                int32_t v = va_arg(ap, int32_t);
                if (v < 0) {
                    if (c < RVPC_VGA_COLS) rvpc_vga_fb[r][c++] = '-';
                    v = -v;
                    if (width > 0u) width--;
                }
                vga_emit_uint(r, &c, (uint32_t)v, 10u, 0u, width, pad);
                break;
            }
            case 'u':
                vga_emit_uint(r, &c, va_arg(ap, uint32_t), 10u, 0u, width, pad);
                break;
            case 'x':
                vga_emit_uint(r, &c, va_arg(ap, uint32_t), 16u, 0u, width, pad);
                break;
            case 'X':
                vga_emit_uint(r, &c, va_arg(ap, uint32_t), 16u, 1u, width, pad);
                break;
            default:
                break;
        }
        if (*fmt) fmt++;
    }

    va_end(ap);
}

void rvpc_vga_set_invert(uint8_t r, uint8_t c, uint8_t inverted) {
    if (r >= RVPC_VGA_ROWS || c >= RVPC_VGA_COLS) {
        return;
    }
    if (inverted) {
        rvpc_vga_fb[r][c] |= RVPC_VGA_INVERT;
    } else {
        rvpc_vga_fb[r][c] &= (uint8_t)(~RVPC_VGA_INVERT);
    }
}

void rvpc_vga_toggle_invert(uint8_t r, uint8_t c) {
    if (r < RVPC_VGA_ROWS && c < RVPC_VGA_COLS) {
        rvpc_vga_fb[r][c] ^= RVPC_VGA_INVERT;
    }
}

uint8_t rvpc_vga_get_char(uint8_t r, uint8_t c) {
    if (r >= RVPC_VGA_ROWS || c >= RVPC_VGA_COLS) {
        return 0u;
    }
    return (uint8_t)(rvpc_vga_fb[r][c] & 0x7Fu);
}

uint32_t rvpc_vga_frame_count(void) {
    return vga_frame_cnt;
}

uint8_t rvpc_vga_in_frame(void) {
    return (uint8_t)(vga_state == RVPC_VGA_STATE_ACTIVE);
}

void rvpc_vga_wait_vblank(void) {
    while (vga_state == RVPC_VGA_STATE_ACTIVE) {
        /* wait */
    }
}

void rvpc_vga_get_timing(rvpc_vga_timing_t *out) {
    if (!out) return;
    out->min_he      = rvpc_vga_min_he;
    out->max_he      = rvpc_vga_max_he;
    out->last_he     = rvpc_vga_last_he;
    out->frame_count = vga_frame_cnt;
}

static inline __attribute__((always_inline)) uint32_t vga_glyph_word(const uint32_t *cd, uint8_t raw) {
    uint32_t mask = (uint32_t)(-(int32_t)(raw >> 7)) & RVPC_VGA_INV_MASK;
    return cd[raw & 0x7Fu] ^ mask;
}

static inline __attribute__((always_inline)) void vga_prepare_full_line0(void) {
    const uint32_t *cd  = rvpc_font_data[0];
    const uint8_t  *ci  = rvpc_vga_fb[0];
    uint32_t       *dst = vga_line_buf[0];
    for (uint32_t i = 0u; i < 32u; i++) {
        uint8_t raw = ci[i];
        uint32_t mask = (uint32_t)(-(int32_t)(raw >> 7)) & RVPC_VGA_INV_MASK;
        dst[i] = cd[raw & 0x7Fu] ^ mask;
    }
}

/* Zero-wait-state SRAM phase-lock slide against 48 MHz TIM2->CNT.
 * Every c.nop is strictly 1.000 CPU cycle (20.8 ns). */
__attribute__((section(".highcode"), noinline, naked))
static void rvpc_vga_phase_lock(uint32_t target) {
    (void)target;
    __asm volatile (
    "li     a3, 0x40000000     \n"
    "1:                        \n"
    "lhu    a4, 0x24(a3)       \n"
    "bltu   a4, a0, 1b         \n"
    "sub    a4, a4, a0         \n"
    "sltiu  a5, a4, 8          \n"
    "bnez   a5, 2f             \n"
    "li     a4, 7              \n"
    "2:                        \n"
    "slli   a4, a4, 1          \n"
    ".option push              \n"
    ".option norvc             \n"
    "auipc  a5, 0              \n"
    "add    a5, a5, a4         \n"
    "jalr   zero, 12(a5)       \n"
    ".option pop               \n"
    ".option push              \n"
    ".option rvc               \n"
    "c.nop                     \n"
    "c.nop                     \n"
    "c.nop                     \n"
    "c.nop                     \n"
    "c.nop                     \n"
    "c.nop                     \n"
    "c.nop                     \n"
    "c.nop                     \n"
    ".option pop               \n"
    "ret                       \n"
    );
}

#define RVPC_OUT_GLYPH(offset) \
    "c.lw   a3," #offset "(a2) \n" \
    "and    a4,a3,t0 \n" \
    "c.sw   a4,0(a1) \n" \
    "c.srli a3,1     \n" \
    "and    a4,a3,t0 \n" \
    "c.sw   a4,0(a1) \n" \
    "c.srli a3,1     \n" \
    "and    a4,a3,t0 \n" \
    "c.sw   a4,0(a1) \n" \
    "c.srli a3,1     \n" \
    "and    a4,a3,t0 \n" \
    "c.sw   a4,0(a1) \n" \
    "c.srli a3,1     \n" \
    "and    a4,a3,t0 \n" \
    "c.sw   a4,0(a1) \n" \
    "c.srli a3,1     \n" \
    "and    a4,a3,t0 \n" \
    "c.sw   a4,0(a1) \n" \
    "c.srli a3,1     \n" \
    "and    a4,a3,t0 \n" \
    "c.sw   a4,0(a1) \n" \
    "c.srli a3,1     \n" \
    "and    a4,a3,t0 \n" \
    "c.sw   a4,0(a1) \n"

void TIM2_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));
void TIM2_IRQHandler(void) {
    RVPC_VIDEO_PORT->BCR = RVPC_VIDEO_PIN;
    uint32_t line = TIM1->CNT;

    if (line < RVPC_VGA_V_BACK_PORCH) {
        vga_state = RVPC_VGA_STATE_VBLANK;
        goto done;
    }

    line -= RVPC_VGA_V_BACK_PORCH;
    if (line == 0u) {
        vga_state = RVPC_VGA_STATE_ACTIVE;
        vga_prepare_full_line0();
        goto done;
    }

    uint32_t active_line = line - 1u;
    if (active_line >= RVPC_VGA_VACTIVE_LINES) {
        vga_state = RVPC_VGA_STATE_VBLANK;
        goto done;
    }

    vga_state = RVPC_VGA_STATE_ACTIVE;

    uint32_t row_idx   = active_line >> 2;  /* 0..119 */
    uint32_t sub       = active_line & 3u;  /* 0..3 */
    uint32_t next_line = row_idx + 1u;      /* 1..120 (row 15 is safe padding) */
    uint32_t offset    = sub << 3;          /* 0, 8, 16, 24 */

    /* Constant-time branchless 8-column pre-prepare during HSync/Back Porch */
    const uint32_t *cd  = rvpc_font_data[next_line & 7u];
    const uint8_t  *ci  = &rvpc_vga_fb[next_line >> 3][offset];
    uint32_t       *dst = &vga_line_buf[next_line & 1u][offset];
    dst[0] = vga_glyph_word(cd, ci[0]);
    dst[1] = vga_glyph_word(cd, ci[1]);
    dst[2] = vga_glyph_word(cd, ci[2]);
    dst[3] = vga_glyph_word(cd, ci[3]);
    dst[4] = vga_glyph_word(cd, ci[4]);
    dst[5] = vga_glyph_word(cd, ci[5]);
    dst[6] = vga_glyph_word(cd, ci[6]);
    dst[7] = vga_glyph_word(cd, ci[7]);

    const uint32_t *draw_buf = vga_line_buf[row_idx & 1u];

    rvpc_vga_phase_lock(RVPC_VGA_H_START_TARGET);

    __asm volatile (
    "mv     a2, %[buf]         \n"
    "li     a1, 0x40011010     \n"
    "li     t0, 0x00040004     \n"
    RVPC_OUT_GLYPH(4*0)
    RVPC_OUT_GLYPH(4*1)
    RVPC_OUT_GLYPH(4*2)
    RVPC_OUT_GLYPH(4*3)
    RVPC_OUT_GLYPH(4*4)
    RVPC_OUT_GLYPH(4*5)
    RVPC_OUT_GLYPH(4*6)
    RVPC_OUT_GLYPH(4*7)
    RVPC_OUT_GLYPH(4*8)
    RVPC_OUT_GLYPH(4*9)
    RVPC_OUT_GLYPH(4*10)
    RVPC_OUT_GLYPH(4*11)
    RVPC_OUT_GLYPH(4*12)
    RVPC_OUT_GLYPH(4*13)
    RVPC_OUT_GLYPH(4*14)
    RVPC_OUT_GLYPH(4*15)
    RVPC_OUT_GLYPH(4*16)
    RVPC_OUT_GLYPH(4*17)
    RVPC_OUT_GLYPH(4*18)
    RVPC_OUT_GLYPH(4*19)
    RVPC_OUT_GLYPH(4*20)
    RVPC_OUT_GLYPH(4*21)
    RVPC_OUT_GLYPH(4*22)
    RVPC_OUT_GLYPH(4*23)
    RVPC_OUT_GLYPH(4*24)
    RVPC_OUT_GLYPH(4*25)
    RVPC_OUT_GLYPH(4*26)
    RVPC_OUT_GLYPH(4*27)
    RVPC_OUT_GLYPH(4*28)
    RVPC_OUT_GLYPH(4*29)
    RVPC_OUT_GLYPH(4*30)
    "li     a3, 4              \n"
    "c.sw   a3, 4(a1)          \n"
    :
    : [buf] "r" (draw_buf)
    : "a1", "a2", "a3", "a4", "t0", "memory"
    );

    /* Measure end tick across ALL 480 active scanlines after 5-frame warmup */
    {
        uint16_t c = TIM2->CNT;
        static uint8_t warmup = 0u;
        if (active_line == 0u && warmup < 5u) {
            warmup++;
        }
        if (warmup >= 5u) {
            rvpc_vga_last_he = c;
            if (rvpc_vga_min_he == 0u || c < rvpc_vga_min_he) rvpc_vga_min_he = c;
            if (c > rvpc_vga_max_he) rvpc_vga_max_he = c;
        }
    }

done:
    TIM2->INTFR = (uint16_t)(~TIM_IT_Update);
}

void TIM1_UP_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));
void TIM1_UP_IRQHandler(void) {
    vga_frame_cnt++;
    TIM1->INTFR = (uint16_t)(~TIM_IT_Update);
}
#endif /* !RVPC_VGA_MODE_GFX */
