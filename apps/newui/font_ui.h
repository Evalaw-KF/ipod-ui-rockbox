/* newui pixel font.
 *
 * Each glyph is UI_FONT_ROWS (12) rows tall.  Rows 0..UI_FONT_TOP-1 are
 * "top" rows above the cap line, used by accents on capitals and ascenders.
 * The classic glyph follows: cap height 8 (rows 2-9), x-height 6 (rows 4-9),
 * descender 2 (rows 10-11).  draw_glyph() places row UI_FONT_TOP on the y it
 * is given, so text positions are those of the old 10-row font.
 */
#ifndef NEWUI_FONT_UI_H
#define NEWUI_FONT_UI_H

#define UI_FONT_TOP   2                    /* rows above the cap line      */
#define UI_FONT_ROWS  12                   /* top rows + cap/descender (10) */

#define UI_FONT_LATIN_FIRST  0x00A0        /* Latin-1 Supplement ...       */
#define UI_FONT_LATIN_LAST   0x017F        /* ... + Latin Extended-A       */
#define UI_FONT_LATIN_COUNT  (UI_FONT_LATIN_LAST - UI_FONT_LATIN_FIRST + 1)

struct ui_glyph {
    unsigned char width;                 /* pixels; 0 = not in font   */
    unsigned char rows[UI_FONT_ROWS];    /* bit 0 = leftmost column   */
};

struct ui_glyph_ex {
    unsigned short codepoint;
    struct ui_glyph glyph;
};

extern const struct ui_glyph ui_font_ascii[95];                  /* 32..126       */
extern const struct ui_glyph ui_font_latin[UI_FONT_LATIN_COUNT]; /* index cp-0xA0 */
extern const struct ui_glyph_ex ui_font_extra[];                 /* anything else */
extern const int ui_font_extra_count;

#endif
