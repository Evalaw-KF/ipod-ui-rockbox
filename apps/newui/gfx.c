#include <string.h>
/* newui drawing layer. See gfx.h. */
#include "config.h"
#include "lcd.h"
#include "font.h"
#include "rbpaths.h"
#include "kernel.h"
#include "rbunicode.h"
#include "gfx.h"
#include "font_ui.h"

/* ---- colours --------------------------------------------------------- */

static const unsigned lcd_level[4] = { LCD_WHITE, LCD_LIGHTGRAY, LCD_DARKGRAY, LCD_BLACK };
static int cur_fg = -1;

static inline void set_fg(int c)
{
    if (c != cur_fg) {
        lcd_set_foreground(lcd_level[c & 3]);
        cur_fg = c;
    }
}

/* ---- clipping -------------------------------------------------------- */

struct clip { int x0, y0, x1, y1; };          /* x1/y1 exclusive */
#define CLIP_DEPTH 6
static struct clip clips[CLIP_DEPTH] = { { 0, 0, UI_W, UI_H } };
static int clip_top = 0;
static int origin_x = 0;                       /* horizontal shift for slides */

void gfx_set_origin(int dx) { origin_x = dx; }

static inline int imax(int a, int b) { return a > b ? a : b; }
static inline int imin(int a, int b) { return a < b ? a : b; }

void gfx_push_clip(int x, int y, int w, int h)
{
    const struct clip *c = &clips[clip_top];
    if (clip_top + 1 >= CLIP_DEPTH)
        return;
    struct clip *n = &clips[++clip_top];
    x += origin_x;
    n->x0 = imax(c->x0, x);       n->y0 = imax(c->y0, y);
    n->x1 = imin(c->x1, x + w);   n->y1 = imin(c->y1, y + h);
    if (n->x1 < n->x0) n->x1 = n->x0;
    if (n->y1 < n->y0) n->y1 = n->y0;
}

void gfx_pop_clip(void)
{
    if (clip_top > 0)
        clip_top--;
}

/* ---- primitives ------------------------------------------------------ */

void gfx_clear(void)
{
    lcd_set_viewport(NULL);
    lcd_set_drawmode(DRMODE_SOLID);
    clip_top = 0;
    origin_x = 0;
    cur_fg = -1;
    gfx_rect(0, 0, UI_W, UI_H, C_WHITE);
}

void gfx_update(void)
{
    lcd_update();
}

void gfx_pixel(int x, int y, int c)
{
    const struct clip *k = &clips[clip_top];
    x += origin_x;
    if (x < k->x0 || y < k->y0 || x >= k->x1 || y >= k->y1)
        return;
    set_fg(c);
    lcd_drawpixel(x, y);
}

void gfx_rect(int x, int y, int w, int h, int c)
{
    const struct clip *k = &clips[clip_top];
    x += origin_x;
    int x0 = imax(x, k->x0), y0 = imax(y, k->y0);
    int x1 = imin(x + w, k->x1), y1 = imin(y + h, k->y1);
    if (x1 <= x0 || y1 <= y0)
        return;
    set_fg(c);
    lcd_fillrect(x0, y0, x1 - x0, y1 - y0);
}

/* Pixel-rounded rectangle, same rule as the mockup's rrect(). */
void gfx_rrect(int x, int y, int w, int h, int c, int r)
{
    for (int j = 0; j < h; j++) {
        int e = imin(j, h - 1 - j), ins = 0;
        if (r >= 2)      ins = e == 0 ? 2 : (e == 1 ? 1 : 0);
        else if (r == 1) ins = e == 0 ? 1 : 0;
        gfx_rect(x + ins, y + j, w - 2 * ins, 1, c);
    }
}

void gfx_icon(int x, int y, const struct ui_icon *icon, int c)
{
    for (int j = 0; j < icon->h; j++) {
        const char *row = icon->rows[j];
        for (int i = 0; row[i]; i++)
            if (row[i] == '#')
                gfx_pixel(x + i, y + j, c);
    }
}

/* Battery outline 12x7 with a nub, fill 8x3 (design spec). */
void gfx_battery(int x, int y, int percent)
{
    if (percent < 0)   percent = 0;
    if (percent > 100) percent = 100;
    gfx_rect(x, y, 12, 1, C_BLACK);
    gfx_rect(x, y + 6, 12, 1, C_BLACK);
    gfx_rect(x, y, 1, 7, C_BLACK);
    gfx_rect(x + 11, y, 1, 7, C_BLACK);
    gfx_rect(x + 12, y + 2, 1, 3, C_BLACK);
    gfx_rect(x + 2, y + 2, (8 * percent + 50) / 100, 3, percent < 20 ? C_DARK : C_BLACK);
}

/* Progress-style bar (the Now Playing and lock screen progress). */
int gfx_bar(int x, int y, int w, int h, long num, long den)
{
    int r = h > 2 ? 1 : 0;
    gfx_rrect(x, y, w, h, C_LIGHT, r);
    if (den <= 0) den = 1;
    if (num < 0) num = 0;
    if (num > den) num = den;
    int fw = (int)((w * num + den / 2) / den);
    if (fw > 0) {
        gfx_push_clip(x, y, fw, h);
        gfx_rrect(x, y, w, h, C_BLACK, r);
        gfx_pop_clip();
    }
    return x + fw;
}

/* ---- icons (copied from the mockup) ---------------------------------- */

static const char *const play_rows[]  = { "#...", "##..", "###.", "####", "###.", "##..", "#..." };
static const char *const pause_rows[] = { "##.##", "##.##", "##.##", "##.##", "##.##", "##.##", "##.##" };
static const char *const lock_rows[]  = { ".###.", "#...#", "#...#", "#####", "##.##", "##.##", "#####" };
static const char *const bolt_rows[]  = { "...##", "..##.", ".##..", "#####", "..##.", ".##..", "##..." };
static const char *const chev_rows[]  = { "#..", ".#.", "..#", ".#.", "#.." };

const struct ui_icon ICON_PLAY  = { 4, 7, play_rows };
const struct ui_icon ICON_PAUSE = { 5, 7, pause_rows };
const struct ui_icon ICON_LOCK  = { 5, 7, lock_rows };
const struct ui_icon ICON_BOLT  = { 5, 7, bolt_rows };
const struct ui_icon ICON_CHEV  = { 3, 5, chev_rows };

/* ---- text ------------------------------------------------------------ */

static const struct ui_glyph *glyph(ucschar_t cp)
{
    switch (cp) {                       /* typographic look-alikes */
        case 0x2018: case 0x2019: cp = '\''; break;
        case 0x201C: case 0x201D: cp = '"';  break;
        case 0x2013: case 0x2014: cp = '-';  break;
    }
    if (cp >= 32 && cp <= 126 && ui_font_ascii[cp - 32].width)
        return &ui_font_ascii[cp - 32];
    if (cp >= UI_FONT_LATIN_FIRST && cp <= UI_FONT_LATIN_LAST) {
        const struct ui_glyph *g = &ui_font_latin[cp - UI_FONT_LATIN_FIRST];
        if (g->width)
            return g;
    } else {
        for (int i = 0; i < ui_font_extra_count; i++)
            if (ui_font_extra[i].codepoint == cp)
                return &ui_font_extra[i].glyph;
    }
    return &ui_font_ascii['?' - 32];     /* not in the font (non-Latin script) */
}

static inline int advance(const struct ui_glyph *g, bool bold)
{
    return g->width + 1 + (bold ? 1 : 0);
}

int gfx_text_width(const char *s, bool bold)
{
    const unsigned char *p = (const unsigned char *)s;
    ucschar_t cp;
    int w = 0;
    while (*p) {
        p = utf8decode(p, &cp);
        w += advance(glyph(cp), bold);
    }
    return w ? w - 1 : 0;
}

static void draw_glyph(int x, int y, const struct ui_glyph *g, int c, bool bold)
{
    for (int j = 0; j < UI_FONT_ROWS; j++) {
        unsigned bits = g->rows[j];
        for (int i = 0; bits; i++, bits >>= 1)
            if (bits & 1) {
                gfx_pixel(x + i, y - UI_FONT_TOP + j, c);
                if (bold)
                    gfx_pixel(x + i + 1, y - UI_FONT_TOP + j, c);
            }
    }
}

int gfx_text(int x, int y, const char *s, int c, bool bold)
{
    const unsigned char *p = (const unsigned char *)s;
    ucschar_t cp;
    while (*p) {
        p = utf8decode(p, &cp);
        const struct ui_glyph *g = glyph(cp);
        draw_glyph(x, y, g, c, bold);
        x += advance(g, bold);
    }
    return x;
}

/* Width that gfx_text_fit() will draw for s, so a fitted title can be centred. */
int gfx_text_fit_width(const char *s, int max_w, bool bold)
{
    int full = gfx_text_width(s, bold);
    if (full <= max_w)
        return full;
    const struct ui_glyph *dots = glyph(0x2026);
    int dots_w = dots->width + (bold ? 1 : 0);
    const unsigned char *p = (const unsigned char *)s;
    int w = 0, cut_w = 0;
    ucschar_t cp;
    while (*p) {
        const unsigned char *next = utf8decode(p, &cp);
        w += advance(glyph(cp), bold);
        if (w + dots_w > max_w)
            break;
        if (cp != ' ')
            cut_w = w;
        p = next;
    }
    return cut_w + advance(dots, bold);
}

void gfx_text_fit(int x, int y, const char *s, int max_w, int c, bool bold)
{
    if (gfx_text_width(s, bold) <= max_w) {
        gfx_text(x, y, s, c, bold);
        return;
    }
    /* Same rule as the mockup: the longest prefix such that
     * prefix (without trailing spaces) + "…" fits in max_w. */
    const struct ui_glyph *dots = glyph(0x2026);
    int dots_w = dots->width + (bold ? 1 : 0);
    const unsigned char *p = (const unsigned char *)s;
    const unsigned char *cut = p;        /* end of the text we will draw   */
    int w = 0;                           /* advance up to p                */
    ucschar_t cp;
    while (*p) {
        const unsigned char *next = utf8decode(p, &cp);
        w += advance(glyph(cp), bold);
        if (w + dots_w > max_w)
            break;
        if (cp != ' ')                   /* only cut after a visible char */
            cut = next;
        p = next;
    }
    int px = x;
    for (p = (const unsigned char *)s; p < cut; ) {
        p = utf8decode(p, &cp);
        const struct ui_glyph *g = glyph(cp);
        draw_glyph(px, y, g, c, bold);
        px += advance(g, bold);
    }
    draw_glyph(px, y, dots, c, bold);
}

void gfx_text_centred(int y, const char *s, int c, bool bold)
{
    int w = gfx_text_width(s, bold);
    if (w > UI_W - 2 * UI_MARGIN)
        gfx_text_fit(UI_MARGIN, y, s, UI_W - 2 * UI_MARGIN, c, bold);
    else
        gfx_text((UI_W - w) / 2, y, s, c, bold);
}

/* Scrolling text, same timing as the mockup: wait 1.2 s, then move at
 * 28 px/s, with a 28 px gap before the text repeats. */
void gfx_text_marquee(int x, int y, const char *s, int max_w, int c, bool bold, long ticks)
{
    int w = gfx_text_width(s, bold);
    if (w <= max_w) {
        gfx_text(x, y, s, c, bold);
        return;
    }
    if (ticks < 0) {
        gfx_text_fit(x, y, s, max_w, c, bold);
        return;
    }
    const long pause = HZ * 12 / 10;
    const int gap = 28, speed = 28;
    int travel = w + gap;
    long cycle = pause + (long)travel * HZ / speed;
    long t = ticks % cycle;
    int off = t > pause ? (int)((t - pause) * speed / HZ) : 0;
    /* Same bottom edge as before (y + 10); two more rows above for accents. */
    gfx_push_clip(x, y - UI_FONT_TOP - 1, max_w, UI_FONT_ROWS + 2);
    gfx_text(x - off, y, s, c, bold);
    gfx_text(x - off + travel, y, s, c, bold);
    gfx_pop_clip();
}

/* Centred text, wrapped at spaces to max_w, 13 px per line. */
void gfx_text_wrapped(int y, const char *s, int max_w, int c)
{
    char buf[96];
    const char *p = s;
    while (*p) {
        int len = 0, best = 0;
        while (p[len]) {
            while (p[len] && p[len] != ' ') len++;
            memcpy(buf, p, len);
            buf[len] = '\0';
            if (gfx_text_width(buf, false) > max_w && best)
                break;
            best = len;
            if (!p[len]) break;
            len++;
        }
        memcpy(buf, p, best);
        buf[best] = '\0';
        gfx_text_centred(y, buf, c, false);
        y += 13;
        p += best;
        while (*p == ' ') p++;
    }
}

/* ---- big font (Rockbox .fnt, lock screen clock) ------------------------ */

#define BIG_FONT_FILE  ROCKBOX_DIR "/fonts/35-Adobe-Helvetica-Bold.fnt"
static int big_font = -2;               /* -2: not tried yet, -1: not available */

bool gfx_big_available(void)
{
    if (big_font == -2) {               /* load once, on the first lock */
        big_font = font_load(BIG_FONT_FILE);
        if (big_font < 0)
            big_font = -1;
    }
    return big_font >= 0;
}

int gfx_big_width(const char *s)
{
    int w = 0, h = 0;
    if (gfx_big_available())
        font_getstringsize((const unsigned char *)s, &w, &h, big_font);
    return w;
}

/* Draws with a viewport of its own so the font and "foreground only" mode do
 * not leak into the pixel-font drawing. The clip is not applied. */
void gfx_big_text(int x, int y, const char *s, int c)
{
    if (!gfx_big_available())
        return;
    struct viewport vp;
    memset(&vp, 0, sizeof vp);
    vp.width = LCD_WIDTH;
    vp.height = LCD_HEIGHT;
    vp.font = big_font;
    vp.drawmode = DRMODE_FG;
    vp.fg_pattern = lcd_level[c & 3];
    vp.bg_pattern = LCD_WHITE;
    lcd_set_viewport(&vp);
    lcd_putsxy(x + origin_x, y - GFX_BIG_DIGIT_TOP, (const unsigned char *)s);
    lcd_set_viewport(NULL);             /* restores the foreground gfx last set */
}

/* ---- bitmaps (album art) ------------------------------------------------ */

/* Draw a bitmap in the LCD's native format (as the buffering thread decodes
 * album art), cropped to the clip. stride is as for lcd_bitmap_part(). */
void gfx_bitmap(int x, int y, const void *data, int bw, int bh, int stride)
{
    const struct clip *k = &clips[clip_top];
    x += origin_x;
    int x0 = imax(x, k->x0), y0 = imax(y, k->y0);
    int x1 = imin(x + bw, k->x1), y1 = imin(y + bh, k->y1);
    if (x1 <= x0 || y1 <= y0)
        return;
    lcd_set_drawmode(DRMODE_SOLID);
    lcd_bitmap_part((const fb_data *)data, x0 - x, y0 - y, stride, x0, y0, x1 - x0, y1 - y0);
}
