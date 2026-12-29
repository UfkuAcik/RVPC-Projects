/*
 * rvpc_ps2.h - Interrupt-driven PS/2 Set-2 keyboard driver
 * Uses PD1 (KBD_CLK, EXTI_Line1, prio 1) and PA2 (KBD_DAT)
 * License: MIT
 */

#ifndef RVPC_PS2_H
#define RVPC_PS2_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Special non-ASCII key identifiers returned in rvpc_key_event_t.key */
#define RVPC_KEY_NONE       0x00u
#define RVPC_KEY_BACKSPACE  0x08u
#define RVPC_KEY_TAB        0x09u
#define RVPC_KEY_ENTER      0x0Du
#define RVPC_KEY_ESC        0x1Bu
#define RVPC_KEY_UP         0x80u
#define RVPC_KEY_DOWN       0x81u
#define RVPC_KEY_LEFT       0x82u
#define RVPC_KEY_RIGHT      0x83u
#define RVPC_KEY_DELETE     0x84u
#define RVPC_KEY_HOME       0x85u
#define RVPC_KEY_END        0x86u

typedef struct {
    uint8_t scancode;   /* Raw PS/2 Set-2 make/break code */
    uint8_t key;        /* ASCII char (0x20..0x7E) or RVPC_KEY_* constant */
    char    ascii;      /* Printable ASCII char, or 0 for non-printable keys */
    uint8_t pressed;    /* 1 = key press (make), 0 = key release (break) */
    uint8_t extended;   /* 1 = preceded by 0xE0 */
    uint8_t shift;      /* 1 = Shift modifier active */
    uint8_t caps;       /* 1 = Caps Lock active */
} rvpc_key_event_t;

/* Initialize PA2 (data input), PD1 (clock falling-edge EXTI1, prio 1). */
void rvpc_ps2_init(void);

/* Poll and decode the next pending PS/2 event. Returns 1 if evt was filled. */
uint8_t rvpc_ps2_poll(rvpc_key_event_t *evt);

/* Clear pending raw FIFO bytes and reset decoder state. */
void rvpc_ps2_flush(void);

/* Returns current Caps Lock / Shift state (bit 0 = Shift, bit 1 = Caps). */
uint8_t rvpc_ps2_modifiers(void);

#ifdef __cplusplus
}
#endif

#endif /* RVPC_PS2_H */
