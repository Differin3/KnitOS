#include "console_font.h"
#include "font8x16.h"

uint8_t console_font_glyph(uint32_t cp) {
    if (cp < 0x80) return (uint8_t)cp;
    for (unsigned i = 0; i < FONT_UNICODE_MAP_COUNT; i++) {
        if ((uint32_t)font_unicode_map[i].cp == cp) return font_unicode_map[i].glyph;
    }
    return (uint8_t)'?';
}

const uint8_t* console_font_data(void) {
    return &font8x16_bits[0][0];
}
