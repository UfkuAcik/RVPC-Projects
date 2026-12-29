/*
 * rvpc_gfx.c - Zero-jitter 128x64 1-bit full-screen bitmap VGA engine
 * Active only when compiled with -D RVPC_VGA_MODE_GFX
 * License: MIT
 */

#ifdef RVPC_VGA_MODE_GFX

#include "rvpc_gfx.h"
#include "rvpc_font.h"
#include "rvpc_sys.h"

/* 1024-byte 1-bit framebuffer in SRAM */
uint8_t rvpc_gfx_fb[RVPC_GFX_H][RVPC_GFX_STRIDE];

/* Prepared scanline BSHR words (16 bytes * 4 B = 64 B SRAM) */
static uint32_t gfx_line_buf[RVPC_GFX_STRIDE];

/* 256-entry Flash LUT mapping any pixel byte directly to BSHR word (1 KB Flash) */
#define S16(b) \
    RVPC_VGA_SPLIT((b)+0),  RVPC_VGA_SPLIT((b)+1),  RVPC_VGA_SPLIT((b)+2),  RVPC_VGA_SPLIT((b)+3), \
    RVPC_VGA_SPLIT((b)+4),  RVPC_VGA_SPLIT((b)+5),  RVPC_VGA_SPLIT((b)+6),  RVPC_VGA_SPLIT((b)+7), \
    RVPC_VGA_SPLIT((b)+8),  RVPC_VGA_SPLIT((b)+9),  RVPC_VGA_SPLIT((b)+10), RVPC_VGA_SPLIT((b)+11), \
    RVPC_VGA_SPLIT((b)+12), RVPC_VGA_SPLIT((b)+13), RVPC_VGA_SPLIT((b)+14), RVPC_VGA_SPLIT((b)+15)

static const uint32_t gfx_byte_lut[256] = {
    S16(0x00), S16(0x10), S16(0x20), S16(0x30),
    S16(0x40), S16(0x50), S16(0x60), S16(0x70),
    S16(0x80), S16(0x90), S16(0xA0), S16(0xB0),
    S16(0xC0), S16(0xD0), S16(0xE0), S16(0xF0)
};

/* State & timing diagnostics */
static volatile uint8_t  gfx_state     = 0u;
static volatile uint32_t gfx_frame_cnt = 0u;
static uint8_t           gfx_y         = 0u;
static uint8_t           gfx_sub       = 0u;
volatile uint16_t        rvpc_gfx_max_he  = 0u;
volatile uint16_t        rvpc_gfx_min_he  = 0u;
volatile uint16_t        rvpc_gfx_last_he = 0u;

/* Zero-wait-state SRAM phase-lock slide against 48 MHz TIM2->CNT */
__attribute__((section(".highcode"), noinline, naked))
static void rvpc_gfx_phase_lock(uint32_t target) {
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

void rvpc_gfx_init(void) {
    rvpc_gfx_clear(0x00u);

    rvpc_gpio_config(RVPC_VIDEO_PORT, RVPC_VIDEO_PIN, GPIO_Mode_Out_PP);
    rvpc_gpio_config(RVPC_HSYNC_PORT, RVPC_HSYNC_PIN, GPIO_Mode_AF_PP);
    rvpc_gpio_config(RVPC_VSYNC_PORT, RVPC_VSYNC_PIN, GPIO_Mode_AF_PP);
    RVPC_VIDEO_PORT->BCR = RVPC_VIDEO_PIN;

    /* HSync: TIM2 CH4 @ PC1 (partial remap 1), 48 MHz tick, 31.475 kHz */
    GPIO_PinRemapConfig(GPIO_PartialRemap1_TIM2, ENABLE);
    RCC_APB1PeriphClockCmd(RCC_APB1Periph_TIM2, ENABLE);

    TIM_TimeBaseInitTypeDef tb = {0};
    tb.TIM_Period        = RVPC_GFX_H_PERIOD;
    tb.TIM_Prescaler     = 0u;
    tb.TIM_CounterMode   = TIM_CounterMode_Up;
    tb.TIM_ClockDivision = TIM_CKD_DIV1;
    TIM_TimeBaseInit(TIM2, &tb);

    TIM_OCInitTypeDef oc = {0};
    oc.TIM_OCMode      = TIM_OCMode_PWM1;
    oc.TIM_OutputState = TIM_OutputState_Enable;
    oc.TIM_Pulse       = RVPC_GFX_H_PULSE;
    oc.TIM_OCPolarity  = TIM_OCPolarity_Low;
    TIM_OC4Init(TIM2, &oc);
    TIM_OC4PreloadConfig(TIM2, TIM_OCPreload_Disable);
    TIM_CtrlPWMOutputs(TIM2, ENABLE);
    TIM_ARRPreloadConfig(TIM2, ENABLE);
    TIM_ITConfig(TIM2, TIM_IT_Update, ENABLE);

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
    TIM_SetAutoreload(TIM1, RVPC_GFX_V_PERIOD);

    oc.TIM_Pulse = RVPC_GFX_V_PULSE;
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

    TIM_Cmd(TIM1, ENABLE);
    TIM_Cmd(TIM2, ENABLE);
}

void rvpc_gfx_clear(uint8_t fill_byte) {
    for (uint32_t y = 0u; y < RVPC_GFX_H; y++) {
        for (uint32_t x = 0u; x < RVPC_GFX_STRIDE; x++) {
            rvpc_gfx_fb[y][x] = fill_byte;
        }
    }
}

void rvpc_gfx_pixel(int x, int y, uint8_t color) {
    if ((unsigned)x >= RVPC_GFX_W || (unsigned)y >= RVPC_GFX_H) {
        return;
    }
    uint8_t mask = (uint8_t)(0x80u >> (x & 7));
    uint8_t *cell = &rvpc_gfx_fb[y][x >> 3];
    if (color == RVPC_GFX_WHITE) {
        *cell |= mask;
    } else if (color == RVPC_GFX_BLACK) {
        *cell &= (uint8_t)(~mask);
    } else {
        *cell ^= mask;
    }
}

uint8_t rvpc_gfx_get_pixel(int x, int y) {
    if ((unsigned)x >= RVPC_GFX_W || (unsigned)y >= RVPC_GFX_H) {
        return 0u;
    }
    return (uint8_t)((rvpc_gfx_fb[y][x >> 3] & (0x80u >> (x & 7))) != 0u);
}

void rvpc_gfx_hline(int x, int y, int w, uint8_t color) {
    if ((unsigned)y >= RVPC_GFX_H || w <= 0) return;
    int x1 = x + w - 1;
    if (x < 0) x = 0;
    if (x1 >= (int)RVPC_GFX_W) x1 = (int)RVPC_GFX_W - 1;
    for (int i = x; i <= x1; i++) {
        rvpc_gfx_pixel(i, y, color);
    }
}

void rvpc_gfx_vline(int x, int y, int h, uint8_t color) {
    if ((unsigned)x >= RVPC_GFX_W || h <= 0) return;
    int y1 = y + h - 1;
    if (y < 0) y = 0;
    if (y1 >= (int)RVPC_GFX_H) y1 = (int)RVPC_GFX_H - 1;
    for (int j = y; j <= y1; j++) {
        rvpc_gfx_pixel(x, j, color);
    }
}

void rvpc_gfx_line(int x0, int y0, int x1, int y1, uint8_t color) {
    int dx = x1 - x0; if (dx < 0) dx = -dx;
    int sx = (x0 < x1) ? 1 : -1;
    int dy = y1 - y0; if (dy > 0) dy = -dy;
    int sy = (y0 < y1) ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        rvpc_gfx_pixel(x0, y0, color);
        if (x0 == x1 && y0 == y1) break;
        int e2 = err * 2;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void rvpc_gfx_rect(int x, int y, int w, int h, uint8_t color) {
    if (w <= 0 || h <= 0) return;
    rvpc_gfx_hline(x, y, w, color);
    rvpc_gfx_hline(x, y + h - 1, w, color);
    rvpc_gfx_vline(x, y, h, color);
    rvpc_gfx_vline(x + w - 1, y, h, color);
}

void rvpc_gfx_fill_rect(int x, int y, int w, int h, uint8_t color) {
    for (int j = 0; j < h; j++) {
        rvpc_gfx_hline(x, y + j, w, color);
    }
}

/* Compact 3x5 pixel font (each glyph is 15 bits packed in uint16_t: row0=bits14..12 .. row4=bits2..0) */
static const uint16_t font3x5_digits[10] = {
    0x7B6F, /* 0 */ 0x2497, /* 1 */ 0x73E7, /* 2 */ 0x73CF, /* 3 */ 0x5BC9, /* 4 */
    0x79CF, /* 5 */ 0x79EF, /* 6 */ 0x7249, /* 7 */ 0x7BEF, /* 8 */ 0x7BCF  /* 9 */
};

static const uint16_t font3x5_upper[26] = {
    0b010101111101101, /* A */
    0b110101110101110, /* B */
    0b011100100100011, /* C */
    0b110101101101110, /* D */
    0b111100110100111, /* E */
    0b111100110100100, /* F */
    0b011100101101011, /* G */
    0b101101111101101, /* H */
    0b111010010010111, /* I */
    0b001001001101010, /* J */
    0b101101110101101, /* K */
    0b100100100100111, /* L */
    0b101111111101101, /* M */
    0b110101101101101, /* N */
    0b010101101101010, /* O */
    0b110101110100100, /* P */
    0b010101101111001, /* Q */
    0b110101110101101, /* R */
    0b011100010001110, /* S */
    0b111010010010010, /* T */
    0b101101101101111, /* U */
    0b101101101101010, /* V */
    0b101101111111101, /* W */
    0b101101010101101, /* X */
    0b101101010010010, /* Y */
    0b111001010100111  /* Z */
};

static uint16_t lookup_3x5(char ch) {
    if (ch >= 'a' && ch <= 'z') ch = (char)(ch - ('a' - 'A'));
    if (ch >= '0' && ch <= '9') return font3x5_digits[ch - '0'];
    if (ch >= 'A' && ch <= 'Z') return font3x5_upper[ch - 'A'];
    switch (ch) {
        case ':': return 0b000010000010000;
        case '-': return 0b000000111000000;
        case '.': return 0b000000000000010;
        case '!': return 0b010010010000010;
        case '/': return 0b001001010100100;
        case '+': return 0b000010111010000;
        case '?': return 0b110001010000010;
        case '>': return 0b100010001010100;
        case '<': return 0b001010100010001;
        case '=': return 0b000111000111000;
        case '(': return 0b001010010010001;
        case ')': return 0b100010010010100;
        case '_': return 0b000000000000111;
        case '*': return 0b000101010101000;
        case '#': return 0b101111101111101;
        default:  return 0u;
    }
}

void rvpc_gfx_putc(int x, int y, char ch, uint8_t color) {
    uint16_t bits = lookup_3x5(ch);
    for (int r = 0; r < 5; r++) {
        for (int c = 0; c < 3; c++) {
            int idx = (4 - r) * 3 + (2 - c);
            if ((bits >> idx) & 1u) {
                rvpc_gfx_pixel(x + c, y + r, color);
            }
        }
    }
}

void rvpc_gfx_puts(int x, int y, const char *s, uint8_t color) {
    if (!s) return;
    while (*s) {
        rvpc_gfx_putc(x, y, *s++, color);
        x += 4;
    }
}

void rvpc_gfx_put_int(int x, int y, int32_t val, uint8_t color) {
    char buf[12];
    int len = 0;
    if (val < 0) {
        rvpc_gfx_putc(x, y, '-', color);
        x += 4;
        val = -val;
    }
    if (val == 0) {
        buf[len++] = '0';
    } else {
        while (val > 0 && len < 11) {
            buf[len++] = (char)('0' + (val % 10));
            val /= 10;
        }
    }
    while (len > 0) {
        rvpc_gfx_putc(x, y, buf[--len], color);
        x += 4;
    }
}

uint32_t rvpc_gfx_frame_count(void) {
    return gfx_frame_cnt;
}

uint8_t rvpc_gfx_in_frame(void) {
    return gfx_state;
}

void rvpc_gfx_wait_vblank(void) {
    while (gfx_state) {
        /* wait */
    }
}

void rvpc_gfx_get_timing(uint16_t *min_he, uint16_t *max_he, uint16_t *last_he) {
    if (min_he)  *min_he  = rvpc_gfx_min_he;
    if (max_he)  *max_he  = rvpc_gfx_max_he;
    if (last_he) *last_he = rvpc_gfx_last_he;
}

/* Output 8 pixels from one BSHR word at ~8 cycles/pixel (128 px ~= 1040 cycles) */
#define RVPC_GFX_OUT_BYTE(offset) \
    "c.lw   a3," #offset "(a2) \n" \
    "and    a4,a3,t0 \n" \
    "c.sw   a4,0(a1) \n" \
    "c.nop \nc.nop \nc.nop \nc.nop \n" \
    "c.srli a3,1     \n" \
    "and    a4,a3,t0 \n" \
    "c.sw   a4,0(a1) \n" \
    "c.nop \nc.nop \nc.nop \nc.nop \n" \
    "c.srli a3,1     \n" \
    "and    a4,a3,t0 \n" \
    "c.sw   a4,0(a1) \n" \
    "c.nop \nc.nop \nc.nop \nc.nop \n" \
    "c.srli a3,1     \n" \
    "and    a4,a3,t0 \n" \
    "c.sw   a4,0(a1) \n" \
    "c.nop \nc.nop \nc.nop \nc.nop \n" \
    "c.srli a3,1     \n" \
    "and    a4,a3,t0 \n" \
    "c.sw   a4,0(a1) \n" \
    "c.nop \nc.nop \nc.nop \nc.nop \n" \
    "c.srli a3,1     \n" \
    "and    a4,a3,t0 \n" \
    "c.sw   a4,0(a1) \n" \
    "c.nop \nc.nop \nc.nop \nc.nop \n" \
    "c.srli a3,1     \n" \
    "and    a4,a3,t0 \n" \
    "c.sw   a4,0(a1) \n" \
    "c.nop \nc.nop \nc.nop \nc.nop \n" \
    "c.srli a3,1     \n" \
    "and    a4,a3,t0 \n" \
    "c.sw   a4,0(a1) \n" \
    "c.nop \nc.nop \nc.nop \nc.nop \n"

void TIM2_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));
void TIM2_IRQHandler(void) {
    RVPC_VIDEO_PORT->BCR = RVPC_VIDEO_PIN;

#ifdef RVPC_GFX_AUDIO_CALLBACK
    rvpc_gfx_audio_tick();
#endif
#ifdef RVPC_GFX_AUDIO_PWM
    uint16_t pwm_duty = rvpc_gfx_audio_pwm();
#endif

    uint32_t line = TIM1->CNT;
    if (line < RVPC_GFX_V_START || line >= RVPC_GFX_V_END) {
#ifdef RVPC_GFX_AUDIO_PWM
        if (pwm_duty > 0u) {
            uint16_t t0 = TIM2->CNT;
            RVPC_BUZZER_PORT->BSHR = RVPC_BUZZER_PIN;
            while ((uint16_t)(TIM2->CNT - t0) < pwm_duty) { }
            RVPC_BUZZER_PORT->BCR = RVPC_BUZZER_PIN;
        }
#endif
        gfx_state = 0u;
        gfx_y     = 0u;
        gfx_sub   = 0u;
        goto done;
    }

    gfx_state = 1u;

    /* Prepare current row's 16 bytes into BSHR words via Flash LUT
     * (overlaps ultrasonic PWM pulse when RVPC_GFX_AUDIO_PWM is enabled) */
    const uint8_t *row = rvpc_gfx_fb[gfx_y];
#ifdef RVPC_GFX_AUDIO_PWM
    uint16_t pwm_t0 = 0u;
    uint8_t  pwm_on = 0u;
#endif
    gfx_line_buf[ 0] = gfx_byte_lut[row[ 0]];
    gfx_line_buf[ 1] = gfx_byte_lut[row[ 1]];
    gfx_line_buf[ 2] = gfx_byte_lut[row[ 2]];
    gfx_line_buf[ 3] = gfx_byte_lut[row[ 3]];
#ifdef RVPC_GFX_AUDIO_PWM
    if (pwm_duty >= 105u) {
        pwm_t0 = TIM2->CNT;
        RVPC_BUZZER_PORT->BSHR = RVPC_BUZZER_PIN;
        pwm_on = 1u;
    }
#endif
    gfx_line_buf[ 4] = gfx_byte_lut[row[ 4]];
    gfx_line_buf[ 5] = gfx_byte_lut[row[ 5]];
    gfx_line_buf[ 6] = gfx_byte_lut[row[ 6]];
    gfx_line_buf[ 7] = gfx_byte_lut[row[ 7]];
#ifdef RVPC_GFX_AUDIO_PWM
    if (!pwm_on && pwm_duty >= 72u) {
        pwm_t0 = TIM2->CNT;
        RVPC_BUZZER_PORT->BSHR = RVPC_BUZZER_PIN;
        pwm_on = 1u;
    }
#endif
    gfx_line_buf[ 8] = gfx_byte_lut[row[ 8]];
    gfx_line_buf[ 9] = gfx_byte_lut[row[ 9]];
    gfx_line_buf[10] = gfx_byte_lut[row[10]];
    gfx_line_buf[11] = gfx_byte_lut[row[11]];
#ifdef RVPC_GFX_AUDIO_PWM
    if (!pwm_on && pwm_duty >= 38u) {
        pwm_t0 = TIM2->CNT;
        RVPC_BUZZER_PORT->BSHR = RVPC_BUZZER_PIN;
        pwm_on = 1u;
    }
#endif
    gfx_line_buf[12] = gfx_byte_lut[row[12]];
    gfx_line_buf[13] = gfx_byte_lut[row[13]];
    gfx_line_buf[14] = gfx_byte_lut[row[14]];
    gfx_line_buf[15] = gfx_byte_lut[row[15]];
#ifdef RVPC_GFX_AUDIO_PWM
    if (pwm_duty > 0u) {
        if (!pwm_on) {
            pwm_t0 = TIM2->CNT;
            RVPC_BUZZER_PORT->BSHR = RVPC_BUZZER_PIN;
        }
        while ((uint16_t)(TIM2->CNT - pwm_t0) < pwm_duty && TIM2->CNT < 326u) { }
        RVPC_BUZZER_PORT->BCR = RVPC_BUZZER_PIN;
    }
#endif

    /* Advance 64-row * 7-scanline vertical counter (zero division) */
    if (++gfx_sub >= 7u) {
        gfx_sub = 0u;
        gfx_y++;
    }

    rvpc_gfx_phase_lock(RVPC_GFX_H_START_TARGET);

    __asm volatile (
    "mv     a2, %[buf]         \n"
    "li     a1, 0x40011010     \n"
    "li     t0, 0x00040004     \n"
    RVPC_GFX_OUT_BYTE(4*0)
    RVPC_GFX_OUT_BYTE(4*1)
    RVPC_GFX_OUT_BYTE(4*2)
    RVPC_GFX_OUT_BYTE(4*3)
    RVPC_GFX_OUT_BYTE(4*4)
    RVPC_GFX_OUT_BYTE(4*5)
    RVPC_GFX_OUT_BYTE(4*6)
    RVPC_GFX_OUT_BYTE(4*7)
    RVPC_GFX_OUT_BYTE(4*8)
    RVPC_GFX_OUT_BYTE(4*9)
    RVPC_GFX_OUT_BYTE(4*10)
    RVPC_GFX_OUT_BYTE(4*11)
    RVPC_GFX_OUT_BYTE(4*12)
    RVPC_GFX_OUT_BYTE(4*13)
    RVPC_GFX_OUT_BYTE(4*14)
    RVPC_GFX_OUT_BYTE(4*15)
    "li     a3, 4              \n"
    "c.sw   a3, 4(a1)          \n"
    :
    : [buf] "r" (gfx_line_buf)
    : "a1", "a2", "a3", "a4", "t0", "memory"
    );

    {
        uint16_t c = TIM2->CNT;
        static uint8_t warmup = 0u;
        if (line == RVPC_GFX_V_START && warmup < 5u) {
            warmup++;
        }
        if (warmup >= 5u) {
            rvpc_gfx_last_he = c;
            if (rvpc_gfx_min_he == 0u || c < rvpc_gfx_min_he) rvpc_gfx_min_he = c;
            if (c > rvpc_gfx_max_he) rvpc_gfx_max_he = c;
        }
    }

done:
    TIM2->INTFR = (uint16_t)(~TIM_IT_Update);
}

void TIM1_UP_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));
void TIM1_UP_IRQHandler(void) {
    gfx_frame_cnt++;
    TIM1->INTFR = (uint16_t)(~TIM_IT_Update);
}

#endif /* RVPC_VGA_MODE_GFX */
