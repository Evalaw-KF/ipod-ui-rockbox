/* newui drawing layer: 4-shade primitives, clipping, icons and the UI font.
 *
 * Colours follow the design spec: 0 white, 1 light grey, 2 dark grey, 3 black.
 */
#ifndef NEWUI_GFX_H
#define NEWUI_GFX_H

#include <stdbool.h>

enum ui_colour { C_WHITE = 0, C_LIGHT = 1, C_DARK = 2, C_BLACK = 3 };

/* Screen geometry (design spec) */
#define UI_W        160
#define UI_H        128
#define UI_HEADER_H 18      /* header height; hairline drawn at y = 18 */
#define UI_Y0       19      /* first content row */
#define UI_ROW      18      /* list row height */
#define UI_MARGIN   8       /* left/right text margin */

/* An icon is an array of strings, '#' = ink (same format as the mockup). */
struct ui_icon { int w, h; const char *const *rows; };
extern const struct ui_icon ICON_PLAY, ICON_PAUSE, ICON_LOCK, ICON_BOLT, ICON_CHEV;

/* Text that scrolls when it doesn't fit: ticks < 0 means draw with "…". */
void gfx_text_marquee(int x, int y, const char *utf8, int max_w, int c, bool bold, long ticks);

void gfx_clear(void);
void gfx_update(void);

void gfx_push_clip(int x, int y, int w, int h);   /* intersects with current */
void gfx_set_origin(int dx);                      /* shift all drawing right by dx */
void gfx_pop_clip(void);

void gfx_pixel(int x, int y, int c);
void gfx_rect(int x, int y, int w, int h, int c);
void gfx_rrect(int x, int y, int w, int h, int c, int radius); /* radius 0..2 */
void gfx_icon(int x, int y, const struct ui_icon *icon, int c);
void gfx_battery(int x, int y, int percent);
/* Progress-style bar: light track, black fill for num/den. Returns the knob x. */
int  gfx_bar(int x, int y, int w, int h, long num, long den);

int  gfx_text_width(const char *utf8, bool bold);
int  gfx_text(int x, int y, const char *utf8, int c, bool bold); /* returns end x */
/* Draw text, ending in "…" if it is wider than max_w. */
void gfx_text_fit(int x, int y, const char *utf8, int max_w, int c, bool bold);
int  gfx_text_fit_width(const char *utf8, int max_w, bool bold);
void gfx_text_centred(int y, const char *utf8, int c, bool bold);
void gfx_text_wrapped(int y, const char *utf8, int max_w, int c); /* centred */

/* A big Rockbox font for the lock screen clock (35 px Adobe Helvetica Bold:
 * digits are 24 px tall). Loaded on first use; gfx_big_available() is false
 * if the file is missing, and the caller falls back to the normal font. */
#define GFX_BIG_DIGIT_H    24   /* height of a digit                    */
#define GFX_BIG_DIGIT_TOP   4   /* digit top, below the top of the cell */
bool gfx_big_available(void);
int  gfx_big_width(const char *ascii);
void gfx_big_text(int x, int y, const char *ascii, int c);   /* y = top of the digits */

/* A native-format bitmap (stride as for lcd_bitmap_part), cropped to the clip. */
void gfx_bitmap(int x, int y, const void *data, int bw, int bh, int stride);

#endif
