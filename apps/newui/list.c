/* newui list widget: 18 px rows, inverted selection bar that glides between
 * rows, smooth scrolling, a scrollbar when needed, and scrolling long titles
 * on the selected row. Matches drawList() in design/mockups.html. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "strcasecmp.h"
#include "config.h"
#include "kernel.h"
#include "rbunicode.h"
#include "gfx.h"
#include "ui.h"

#define Q 16                          /* sub-pixel steps per pixel */

void ui_list_init(struct ui_list *l, int count)
{
    l->count = count;
    l->sel = 0;
    l->top = 0;
    l->bar_q = 0;
    l->scroll_q = 0;
    l->sel_tick = current_tick;
    l->move_n = 0;
    l->letter_until = 0;
    l->letter_shown[0] = '\0';
}

static void keep_visible(struct ui_list *l)
{
    if (l->sel < l->top)
        l->top = l->sel;
    if (l->sel >= l->top + UI_LIST_VISIBLE)
        l->top = l->sel - UI_LIST_VISIBLE + 1;
}

/* ---- letter jump overlay -------------------------------------------------
 * A fast spin through a long list shows the first letter of the selected row
 * in a box, like later iPods; it goes away LETTER_TICKS after the spin slows. */

#define LETTER_MIN_ROWS 30   /* shorter lists never show it                */
#define LETTER_TICKS    60   /* 0.6 s after the last fast step             */
#define FAST_STEPS       4   /* this many steps ...                         */
#define FAST_WINDOW     30   /* ... within 300 ms count as a fast spin      */

static void note_move(struct ui_list *l, int delta)
{
    long now = current_tick;
    bool fast = delta > 1 || delta < -1;      /* wheel acceleration engaged */
    if (l->move_n == FAST_STEPS && now - l->move_t[0] < FAST_WINDOW)
        fast = true;
    for (int i = 0; i < FAST_STEPS - 1; i++)
        l->move_t[i] = l->move_t[i + 1];
    l->move_t[FAST_STEPS - 1] = now;
    if (l->move_n < FAST_STEPS)
        l->move_n++;
    if (fast && l->count > LETTER_MIN_ROWS)
        l->letter_until = now + LETTER_TICKS;
}

void ui_list_move(struct ui_list *l, int delta)
{
    if (l->is_static) {                       /* info lists just scroll */
        int max_top = l->count - UI_LIST_VISIBLE;
        l->top += delta;
        if (l->top > max_top) l->top = max_top;
        if (l->top < 0)       l->top = 0;
        return;
    }
    int n = l->sel + delta;
    if (n < 0) n = 0;
    if (n > l->count - 1) n = l->count - 1;  /* stop at the ends, no wrap */
    if (n != l->sel) {
        l->sel = n;
        l->sel_tick = current_tick;
        keep_visible(l);
        note_move(l, delta);
    }
}

/* Move v toward target: a quarter of the way per 10 ms tick, which is the
 * mockup's ~35 ms time constant. Snaps when within half a pixel. */
static bool ease(int *v, int target, int ticks, bool motion)
{
    if (!motion) { *v = target; return false; }
    while (ticks-- > 0 && *v != target) {
        int d = target - *v;
        if (d > -Q / 2 && d < Q / 2) { *v = target; break; }
        *v += d / 4 ? d / 4 : (d > 0 ? 1 : -1);
    }
    return *v != target;
}

bool ui_list_step(struct ui_list *l, int ticks, bool motion)
{
    bool a = ease(&l->bar_q, l->sel * UI_ROW * Q, ticks, motion);
    bool b = ease(&l->scroll_q, l->top * UI_ROW * Q, ticks, motion);
    bool letter = l->letter_until && TIME_BEFORE(current_tick, l->letter_until);
    return a || b || (motion && l->marquee) || letter;
}

static void draw_row(struct ui_screen *s, struct ui_list *l, int i, int y,
                     int right, bool inverted, long now)
{
    char lbuf[128], dbuf[32];
    int text = inverted ? C_WHITE : C_BLACK;
    int soft = inverted ? C_WHITE : C_DARK;
    int r = right - UI_MARGIN;

    if (l->chevron && l->chevron(s, i)) {
        gfx_icon(r - 3, y + 7, &ICON_CHEV, soft);
        r -= 3 + 6;
    }
    if (l->detail) {
        const char *d = l->detail(s, i, dbuf, sizeof dbuf);
        if (d && *d) {
            int dw = gfx_text_width(d, false);
            gfx_text(r - dw, y + 5, d, soft, false);
            r -= dw + 10;
        }
    }
    const char *label = l->label(s, i, lbuf, sizeof lbuf);
    int max_w = r - UI_MARGIN;
    bool selected = (i == l->sel) && !l->is_static;
    if (selected && gfx_text_width(label, false) > max_w)
        l->marquee = true;
    gfx_text_marquee(UI_MARGIN, y + 5, label, max_w, text, false,
                     selected && ui_motion() ? now - l->sel_tick : -1);
}

/* Base letters for U+00C0..U+017F, as the library sort uses (library.c). */
static const char fold_table[] =
    "aaaaaaaceeeeiiiidnoooooxouuuuytsaaaaaaaceeeeiiiidnooooo/ouuuuyty"
    "aaaaaaccccccccddddeeeeeeeeeegggggggghhhhiiiiiiiiiiiijjkkkllllllllllnnnnnnnnnoooooooorrrrrrssssssssttttttuuuuuuuuuuuuwwyyyzzzzzzs";

/* Index letter of a label: ignores a leading "The ", folds accents, digits
 * and symbols become '#'. Writes a NUL-terminated UTF-8 string into out. */
static void index_letter(const char *label, char *out)
{
    if (strncasecmp(label, "the ", 4) == 0 && label[4])
        label += 4;
    ucschar_t c = 0;
    utf8decode((const unsigned char *)label, &c);
    if (c >= 0xC0 && c <= 0x17F)
        c = (unsigned char)fold_table[c - 0xC0];
    if (c >= 'a' && c <= 'z')
        c -= 32;
    if (!(c >= 'A' && c <= 'Z') && c < 0x80)
        c = '#';
    if (c < 0x80) { out[0] = (char)c; out[1] = '\0'; }
    else {                                   /* other scripts: as is */
        unsigned char *e = utf8encode(c, (unsigned char *)out);
        *e = '\0';
    }
}

static void letter_log(const char *letter)
{
#ifdef SIMULATOR
    const char *path = getenv("NEWUI_DEBUG_LOG");
    FILE *f = path ? fopen(path, "a") : NULL;
    if (f) { fprintf(f, "%ld letter %s\n", current_tick, letter); fclose(f); }
#else
    (void)letter;
#endif
}

static void draw_letter(struct ui_screen *s, struct ui_list *l)
{
    char lbuf[128], letter[8];
    index_letter(l->label(s, l->sel, lbuf, sizeof lbuf), letter);
    if (strcmp(letter, l->letter_shown) != 0) {
        strcpy(l->letter_shown, letter);
        letter_log(letter);
    }
    bool big = gfx_big_available();
    int tw = big ? gfx_big_width(letter) : gfx_text_width(letter, true);
    int bw = tw + 24, bh = big ? 42 : 30;
    if (bw < 44) bw = 44;
    int x = (UI_W - bw) / 2, y = UI_Y0 + (UI_H - UI_Y0 - bh) / 2;
    gfx_rrect(x - 1, y - 1, bw + 2, bh + 2, C_WHITE, 3);
    gfx_rrect(x, y, bw, bh, C_BLACK, 3);
    if (big)
        gfx_big_text(x + (bw - tw) / 2, y + (bh - GFX_BIG_DIGIT_H) / 2, letter, C_WHITE);
    else
        gfx_text(x + (bw - tw) / 2, y + (bh - 10) / 2, letter, C_WHITE, true);
}

void ui_list_draw(struct ui_screen *s, struct ui_list *l, long now)
{
    const int bottom = UI_H;
    int n = l->count;
    bool sb = n > UI_LIST_VISIBLE;
    int right = UI_W - (sb ? 6 : 0);
    int off = (l->scroll_q + Q / 2) / Q;
    int first = off / UI_ROW;
    int last = (off + bottom - UI_Y0) / UI_ROW;
    if (last > n - 1) last = n - 1;

    l->marquee = false;
    if (n == 0) {                                      /* empty list */
        if (l->empty)
            gfx_text_centred(UI_Y0 + (bottom - UI_Y0) / 2 - 5, l->empty, C_DARK, false);
        return;
    }
    gfx_push_clip(0, UI_Y0, UI_W, bottom - UI_Y0);

    for (int i = first; i <= last; i++)
        draw_row(s, l, i, UI_Y0 + i * UI_ROW - off, right, false, now);

    if (!l->is_static && n > 0) {
        int by = UI_Y0 + (l->bar_q + Q / 2) / Q - off;
        gfx_rect(0, by, right, UI_ROW, C_BLACK);       /* inverted bar */
        gfx_push_clip(0, by, right, UI_ROW);
        for (int i = first; i <= last; i++)
            draw_row(s, l, i, UI_Y0 + i * UI_ROW - off, right, true, now);
        gfx_pop_clip();
    }
    gfx_pop_clip();

    if (sb) {                                          /* scrollbar */
        int ty0 = UI_Y0 + 3, th0 = bottom - UI_Y0 - 6;
        gfx_rect(UI_W - 3, ty0, 1, th0, C_LIGHT);
        int th = th0 * UI_LIST_VISIBLE / n;
        if (th < 10) th = 10;
        int max_off = (n - UI_LIST_VISIBLE) * UI_ROW;
        int ty = ty0 + (th0 - th) * (off < max_off ? off : max_off) / max_off;
        gfx_rrect(UI_W - 4, ty, 3, th, C_BLACK, 1);
    }

    if (!l->is_static && n > LETTER_MIN_ROWS && l->letter_until
        && TIME_BEFORE(now, l->letter_until))
        draw_letter(s, l);
    else
        l->letter_shown[0] = '\0';
}
