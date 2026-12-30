#ifndef KEYBOARD_H
#define KEYBOARD_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define KEYBOARD_DATA_PORT   0x60
#define KEYBOARD_STATUS_PORT 0x64

/* Special keys — outside ASCII and outside the UTF-8 continuation range
   (keyboard text can be UTF-8: Cyrillic is D0/D1 + 80..BF). */
#define KEY_UP      0xE0
#define KEY_DOWN    0xE1
#define KEY_LEFT    0xE2
#define KEY_RIGHT   0xE3
#define KEY_PGUP    0xE4
#define KEY_PGDN    0xE5
#define KEY_HOME    0xE6
#define KEY_END     0xE7
#define KEY_INSERT  0xE8
#define KEY_DELETE  0xE9
#define KEY_F1      0xEA
#define KEY_F2      0xEB
#define KEY_F3      0xEC
#define KEY_F4      0xED
#define KEY_F5      0xEE
#define KEY_F6      0xEF
#define KEY_F7      0xF0
#define KEY_F8      0xF1
#define KEY_F9      0xF2
#define KEY_F10     0xF3
#define KEY_F11     0xF4
#define KEY_F12     0xF5

void keyboard_init(void);
#ifdef __cplusplus
extern "C" void keyboard_handler_main(void);
#else
void keyboard_handler_main(void);
#endif

/* Non-blocking: next buffered key (ASCII, Ctrl 1..26, or KEY_*). 0 = empty. */
char keyboard_getchar(void);
char keyboard_poll(void);

bool keyboard_shift_down(void);
bool keyboard_ctrl_down(void);
bool keyboard_alt_down(void);
bool keyboard_ru_on(void);
bool keyboard_caps_on(void);
bool keyboard_num_on(void);

uint32_t keyboard_irq_count(void);
uint32_t keyboard_drop_count(void);
uint32_t keyboard_available(void);

/* Autotest: same decode path as IRQ, no port I/O. */
void keyboard_test_reset(void);
void keyboard_test_end(void);
void keyboard_inject_scancode(uint8_t scancode);

#endif
