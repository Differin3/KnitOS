#ifndef CONSOLE_FONT_H
#define CONSOLE_FONT_H

#include <stdint.h>

/* 8x16 bitmap font (Terminus 16, Latin + Cyrillic + punctuation).
   Cells store a font glyph index; use console_font_glyph() to map a
   Unicode codepoint to it. */
const uint8_t* console_font_data(void);
uint8_t console_font_glyph(uint32_t cp);

#endif
