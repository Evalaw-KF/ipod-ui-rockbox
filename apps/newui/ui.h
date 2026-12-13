/* newui internal API: list widget, screen stack, messages. */
#ifndef NEWUI_UI_H
#define NEWUI_UI_H

#include <stdbool.h>
#include <stddef.h>

struct ui_screen;

/* ---- list widget (list.c) ------------------------------------------- */

struct ui_list {
    int count;          /* number of rows                                 */
    int sel;            /* selected row                                   */
    int top;            /* first fully visible row (target of scrolling)  */
    int bar_q;          /* bar position,    1/16 px (animated toward sel)  */
    int scroll_q;       /* scroll position, 1/16 px (animated toward top)  */
    long sel_tick;      /* when sel last changed (starts long-title scroll) */
    bool is_static;     /* information list: no selection bar             */
    bool marquee;       /* set while drawing: selected title overflows    */
    const char *empty;  /* shown centred when count == 0 (may be NULL)    */
    long move_t[4];     /* ticks of the last wheel moves (fast-spin test)  */
    int  move_n;        /* moves recorded so far (saturates at 4)          */
    long letter_until;  /* letter overlay shown until this tick (0 = off)  */
    char letter_shown[8]; /* letter last drawn, for the debug log          */

    /* Row content. buf is scratch space the callback may fill and return. */
    const char *(*label)(struct ui_screen *s, int i, char *buf, size_t n);
    const char *(*detail)(struct ui_screen *s, int i, char *buf, size_t n);  /* may be NULL */
    bool (*chevron)(struct ui_screen *s, int i);                               /* may be NULL */
};

#define UI_LIST_VISIBLE 6

void ui_list_init(struct ui_list *l, int count);
void ui_list_move(struct ui_list *l, int delta);           /* wheel */
bool ui_list_step(struct ui_list *l, int ticks, bool motion); /* true = still animating */
void ui_list_draw(struct ui_screen *s, struct ui_list *l, long now);

/* ---- screens (newui.c) ---------------------------------------------- */

#define UI_TITLE_MAX 96

struct ui_screen {
    char title[UI_TITLE_MAX];
    struct ui_list list;
    /* Either a list screen (draw == NULL) or a custom one. */
    void (*draw)(struct ui_screen *s, long now);
    bool (*animating)(struct ui_screen *s);
    /* Called when Select is pressed on a list row. */
    void (*select)(struct ui_screen *s, int i);
    /* Optional: Select held ~0.6 s on a list row ("Play Next"). When set, the
     * short press acts when Select is released, and not after a long press. */
    void (*hold_select)(struct ui_screen *s, int i);
    /* Optional custom key handling; return true if the key was used. */
    bool (*key)(struct ui_screen *s, long key, bool repeat);
    /* Optional: free what the screen holds, after it has slid away. */
    void (*destroy)(struct ui_screen *s);
    void *ctx;
    int arg;
};

typedef void (*ui_screen_init)(struct ui_screen *s, int arg);

void ui_push(ui_screen_init init, int arg);  /* slides in from the right */
void ui_pop(void);                           /* slides back (Menu)       */
void ui_message(const char *text);           /* short black message box  */
void ui_set_title(struct ui_screen *s, const char *title); /* UTF-8 safe copy */
void ui_redraw(void);                        /* request a fresh frame    */
bool ui_motion(void);                        /* motion switched on?      */
int  ui_wheel_steps(bool accel);             /* steps for this wheel event */
void ui_draw_battery(int y);                 /* charging bolt + battery, top right */

/* ---- screens defined elsewhere -------------------------------------- */

void menus_main(struct ui_screen *s, int arg);   /* menus.c */

#endif
