/* newui pixel font: cap height 8, x-height 6, descender 2 (10 rows). */
#ifndef NEWUI_FONT_UI_H
#define NEWUI_FONT_UI_H

#define UI_FONT_ROWS 10

struct ui_glyph {
    unsigned char width;                 /* pixels; 0 = not in font   */
    unsigned char rows[UI_FONT_ROWS];    /* bit 0 = leftmost column   */
};

struct ui_glyph_ex {
    unsigned short codepoint;
    struct ui_glyph glyph;
};

extern const struct ui_glyph ui_font_ascii[95];
extern const struct ui_glyph_ex ui_font_extra[];
extern const int ui_font_extra_count;

#endif
