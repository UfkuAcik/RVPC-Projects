/*
 * rvpc_ps2.c - Interrupt-driven PS/2 Set-2 keyboard driver
 * PD1 = KBD_CLK (EXTI_Line1, falling edge, prio 1), PA2 = KBD_DAT
 * License: MIT
 */

#include "rvpc_ps2.h"
#include "rvpc_sys.h"

#define PS2_FIFO_SIZE   16u
#define PS2_FIFO_MASK   (PS2_FIFO_SIZE - 1u)
#define PS2_TIMEOUT_TK  (3u * RVPC_TICKS_PER_MS)

/* Raw byte FIFO filled by EXTI7_0_IRQHandler */
static volatile uint8_t  ps2_fifo[PS2_FIFO_SIZE];
static volatile uint8_t  ps2_head = 0u;
static volatile uint8_t  ps2_tail = 0u;

/* Shift-register state inside ISR */
static volatile uint16_t ps2_frame     = 0u;
static volatile uint8_t  ps2_bit_count = 0u;
static volatile uint32_t ps2_last_tick = 0u;

/* Decoder state */
static uint8_t dec_break = 0u;
static uint8_t dec_ext   = 0u;
static uint8_t dec_shift = 0u;
static uint8_t dec_caps  = 0u;

/* Compact PS/2 Set-2 unshifted lookup (0x00..0x7F) */
static const char ps2_unshifted[128] = {
    [0x0D] = '\t',
    [0x0E] = '`',
    [0x15] = 'q', [0x16] = '1', [0x1A] = 'z', [0x1B] = 's', [0x1C] = 'a', [0x1D] = 'w', [0x1E] = '2',
    [0x21] = 'c', [0x22] = 'x', [0x23] = 'd', [0x24] = 'e', [0x25] = '4', [0x26] = '3',
    [0x29] = ' ', [0x2A] = 'v', [0x2B] = 'f', [0x2C] = 't', [0x2D] = 'r', [0x2E] = '5',
    [0x31] = 'n', [0x32] = 'b', [0x33] = 'h', [0x34] = 'g', [0x35] = 'y', [0x36] = '6',
    [0x3A] = 'm', [0x3B] = 'j', [0x3C] = 'u', [0x3D] = '7', [0x3E] = '8',
    [0x41] = ',', [0x42] = 'k', [0x43] = 'i', [0x44] = 'o', [0x45] = '0', [0x46] = '9',
    [0x49] = '.', [0x4A] = '/', [0x4B] = 'l', [0x4C] = ';', [0x4D] = 'p', [0x4E] = '-',
    [0x52] = '\'', [0x54] = '[', [0x55] = '=',
    [0x5A] = '\r', [0x5B] = ']', [0x5D] = '\\',
    [0x66] = '\b',
    [0x69] = '1', [0x6B] = '4', [0x6C] = '7',
    [0x70] = '0', [0x71] = '.', [0x72] = '2', [0x73] = '5', [0x74] = '6', [0x75] = '8',
    [0x76] = 0x1B, [0x79] = '+', [0x7A] = '3', [0x7B] = '-', [0x7C] = '*', [0x7D] = '9'
};

static char ps2_apply_shift(char ch) {
    switch (ch) {
        case '`':  return '~';
        case '1':  return '!';
        case '2':  return '@';
        case '3':  return '#';
        case '4':  return '$';
        case '5':  return '%';
        case '6':  return '^';
        case '7':  return '&';
        case '8':  return '*';
        case '9':  return '(';
        case '0':  return ')';
        case '-':  return '_';
        case '=':  return '+';
        case '[':  return '{';
        case ']':  return '}';
        case '\\': return '|';
        case ';':  return ':';
        case '\'': return '"';
        case ',':  return '<';
        case '.':  return '>';
        case '/':  return '?';
        default:   return ch;
    }
}

void rvpc_ps2_init(void) {
    rvpc_gpio_config(RVPC_PS2_DAT_PORT, RVPC_PS2_DAT_PIN, GPIO_Mode_IN_FLOATING);
    rvpc_gpio_config(RVPC_PS2_CLK_PORT, RVPC_PS2_CLK_PIN, GPIO_Mode_IN_FLOATING);

    ps2_head = 0u;
    ps2_tail = 0u;
    ps2_frame = 0u;
    ps2_bit_count = 0u;
    ps2_last_tick = rvpc_ticks();
    dec_break = 0u;
    dec_ext = 0u;
    dec_shift = 0u;
    dec_caps = 0u;

    GPIO_EXTILineConfig(GPIO_PortSourceGPIOD, GPIO_PinSource1);

    EXTI_InitTypeDef exti = {0};
    exti.EXTI_Line    = EXTI_Line1;
    exti.EXTI_Mode    = EXTI_Mode_Interrupt;
    exti.EXTI_Trigger = EXTI_Trigger_Falling;
    exti.EXTI_LineCmd = ENABLE;
    EXTI_Init(&exti);

    /* Priority 1 so PS/2 clock edges (or SWIO noise) can NEVER preempt TIM2 VGA */
    NVIC_InitTypeDef nvic = {0};
    nvic.NVIC_IRQChannel                   = EXTI7_0_IRQn;
    nvic.NVIC_IRQChannelPreemptionPriority = 1;
    nvic.NVIC_IRQChannelSubPriority        = 1;
    nvic.NVIC_IRQChannelCmd                = ENABLE;
    NVIC_Init(&nvic);
}

void rvpc_ps2_flush(void) {
    ps2_head = ps2_tail;
    ps2_bit_count = 0u;
    ps2_frame = 0u;
    dec_break = 0u;
    dec_ext = 0u;
}

uint8_t rvpc_ps2_modifiers(void) {
    return (uint8_t)((dec_shift ? 1u : 0u) | (dec_caps ? 2u : 0u));
}

static uint8_t ps2_pop(uint8_t *out) {
    if (ps2_head == ps2_tail) {
        return 0u;
    }
    *out = ps2_fifo[ps2_tail];
    ps2_tail = (uint8_t)((ps2_tail + 1u) & PS2_FIFO_MASK);
    return 1u;
}

uint8_t rvpc_ps2_poll(rvpc_key_event_t *evt) {
    uint8_t raw;
    while (ps2_pop(&raw)) {
        if (raw == 0xE0u) {
            dec_ext = 1u;
            continue;
        }
        if (raw == 0xF0u) {
            dec_break = 1u;
            continue;
        }

        uint8_t is_press = (uint8_t)(!dec_break);
        uint8_t is_ext   = dec_ext;
        dec_break = 0u;
        dec_ext   = 0u;

        /* Modifiers */
        if (raw == 0x12u || raw == 0x59u) {
            dec_shift = is_press;
            continue;
        }
        if (raw == 0x58u && is_press) {
            dec_caps ^= 1u;
            continue;
        }

        uint8_t key   = RVPC_KEY_NONE;
        char    ascii = 0;

        if (is_ext) {
            switch (raw) {
                case 0x75u: key = RVPC_KEY_UP;     break;
                case 0x72u: key = RVPC_KEY_DOWN;   break;
                case 0x6Bu: key = RVPC_KEY_LEFT;   break;
                case 0x74u: key = RVPC_KEY_RIGHT;  break;
                case 0x71u: key = RVPC_KEY_DELETE; break;
                case 0x6Cu: key = RVPC_KEY_HOME;   break;
                case 0x69u: key = RVPC_KEY_END;    break;
                case 0x4Au: key = '/'; ascii = '/'; break; /* Numpad slash */
                case 0x5Au: key = RVPC_KEY_ENTER;  break; /* Numpad enter */
                default:    key = RVPC_KEY_NONE;   break;
            }
        } else if (raw < 128u) {
            char ch = ps2_unshifted[raw];
            if (ch == '\r') {
                key = RVPC_KEY_ENTER;
            } else if (ch == '\b') {
                key = RVPC_KEY_BACKSPACE;
            } else if (ch == '\t') {
                key = RVPC_KEY_TAB;
            } else if (ch == 0x1B) {
                key = RVPC_KEY_ESC;
            } else if (ch >= 0x20 && ch <= 0x7E) {
                if (ch >= 'a' && ch <= 'z') {
                    if (dec_shift ^ dec_caps) {
                        ch = (char)(ch - ('a' - 'A'));
                    }
                } else if (dec_shift && raw < 0x69u) {
                    ch = ps2_apply_shift(ch);
                }
                ascii = ch;
                key   = (uint8_t)ch;
            }
        }

        evt->scancode = raw;
        evt->key      = key;
        evt->ascii    = ascii;
        evt->pressed  = is_press;
        evt->extended = is_ext;
        evt->shift    = dec_shift;
        evt->caps     = dec_caps;
        return 1u;
    }

    return 0u;
}

void EXTI7_0_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));
void EXTI7_0_IRQHandler(void) {
    uint32_t now = rvpc_ticks();
    if ((uint32_t)(now - ps2_last_tick) > PS2_TIMEOUT_TK) {
        ps2_bit_count = 0u;
        ps2_frame = 0u;
    }
    ps2_last_tick = now;

    /* Shift in LSB-first: bit 0 = start (0), bits 1..8 = data, bit 9 = parity, bit 10 = stop (1) */
    uint16_t bit = (RVPC_PS2_DAT_PORT->INDR & RVPC_PS2_DAT_PIN) ? 1u : 0u;
    ps2_frame = (uint16_t)((ps2_frame >> 1) | (bit << 10));
    ps2_bit_count++;

    if (ps2_bit_count >= 11u) {
        uint16_t f = ps2_frame;
        ps2_bit_count = 0u;
        ps2_frame = 0u;

        /* Verify start bit == 0 and stop bit == 1 */
        if ((f & 0x001u) == 0u && (f & 0x400u) != 0u) {
            uint8_t data   = (uint8_t)((f >> 1) & 0xFFu);
            uint8_t parity = (uint8_t)((f >> 9) & 1u);
            uint8_t ones   = parity;
            for (uint8_t b = 0u; b < 8u; b++) {
                ones ^= (uint8_t)((data >> b) & 1u);
            }
            /* PS/2 uses odd parity -> XOR of 8 data bits + parity bit == 1 */
            if (ones == 1u) {
                uint8_t next = (uint8_t)((ps2_head + 1u) & PS2_FIFO_MASK);
                if (next != ps2_tail) {
                    ps2_fifo[ps2_head] = data;
                    ps2_head = next;
                }
            }
        }
    }

    EXTI->INTFR = EXTI_Line1;
}
