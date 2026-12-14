/* newui: entry point, main loop, screen stack and slide transitions.
 *
 * Screens live in a fixed stack. Pushing a screen slides it in from the
 * right; Menu pops it and slides the previous one back in from the left
 * (160 ms, ease-out). The header never slides: its title changes at once.
 * While anything animates the loop redraws about 50 times a second;
 * otherwise it sleeps until a key or a 1 s status refresh.
 */
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "config.h"
#include "kernel.h"
#include "button.h"
#include "backlight.h"
#include "powermgmt.h"
#include "power.h"
#include "audio.h"
#include "misc.h"
#include "settings.h"
#include "playlist.h"
#include "viewport.h"
#include "screen_access.h"
#include "gfx.h"
#include "ui.h"
#include "newui.h"
#include "library.h"
#include "nowplaying.h"
#include "rbunicode.h"
#include "usb_screen.h"
#include "battlog.h"
#include "lock.h"
#include "alarm.h"
#include "timefuncs.h"

#define MAX_DEPTH      8
#define SLIDE_TICKS    (HZ * 16 / 100)    /* 160 ms */
#define MESSAGE_TICKS  (HZ * 14 / 10)     /* 1.4 s  */
#define POWEROFF_HOLD  (2 * HZ)           /* hold Play to switch off */
#define SELECT_HOLD    (HZ * 6 / 10)      /* hold Select: Play Next */
#define FRAME_TICKS    2                  /* ~50 fps while animating */
#define LOCK_TICKS     (5 * HZ)           /* Hold on this long: lock screen */
#define HOLD_POLL      (HZ / 10)          /* watch the Hold switch this often */

static struct ui_screen stack[MAX_DEPTH];
static int depth = 0;

/* slide transition: 'leaving' is the screen sliding out */
static struct {
    bool active;
    int dir;                  /* +1 push, -1 pop */
    long start;
    struct ui_screen *leaving;
    struct ui_screen popped;  /* copy of a popped screen while it slides out */
} slide;

static const char *message = NULL;
static bool message_lock = false;  /* show the lock icon (Hold) */
static long message_until = 0;
static bool motion = true;    /* later: a setting, and off if too slow */

bool ui_motion(void) { return motion; }
void ui_redraw(void) { }      /* every loop pass redraws; kept for clarity */

static struct ui_screen *top(void) { return &stack[depth - 1]; }

void ui_set_title(struct ui_screen *s, const char *title)
{
    /* copy whole UTF-8 characters only */
    size_t n = strlen(title);
    if (n >= sizeof s->title) {
        n = sizeof s->title - 1;
        while (n > 0 && (title[n] & 0xC0) == 0x80)
            n--;
    }
    memcpy(s->title, title, n);
    s->title[n] = '\0';
}

/* Finish any slide at once; a screen that was sliding away is freed. */
static void end_slide(void)
{
    if (!slide.active)
        return;
    slide.active = false;
    if (slide.dir < 0 && slide.popped.destroy)
        slide.popped.destroy(&slide.popped);
    slide.popped.destroy = NULL;
}

void ui_message(const char *text)
{
    message = text;
    message_lock = false;
    message_until = current_tick + MESSAGE_TICKS;
}

static void hold_message(void)
{
    ui_message("Hold is on");
    message_lock = true;
}

#ifdef SIMULATOR
/* One line in the NEWUI_DEBUG_LOG file, if the reviewer asked for one. */
static void debug_log(const char *what)
{
    if (getenv("NEWUI_DEBUG_LOG")) {
        FILE *f = fopen(getenv("NEWUI_DEBUG_LOG"), "a");
        if (f) { fprintf(f, "%ld %s\n", current_tick, what); fclose(f); }
    }
}
#endif

void ui_push(ui_screen_init init, int arg)
{
    if (depth >= MAX_DEPTH)
        return;
    end_slide();
    struct ui_screen *s = &stack[depth];
    memset(s, 0, sizeof *s);
    s->arg = arg;
    init(s, arg);
    if (depth > 0 && motion) {
        slide.active = true;
        slide.dir = +1;
        slide.start = current_tick;
        slide.leaving = &stack[depth - 1];
    }
    depth++;
}

void ui_pop(void)
{
    if (depth <= 1)
        return;
    end_slide();
    depth--;
    if (motion) {
        slide.popped = stack[depth];          /* keep it drawable while it leaves */
        slide.active = true;
        slide.dir = -1;
        slide.start = current_tick;
        slide.leaving = &slide.popped;
    } else if (stack[depth].destroy)
        stack[depth].destroy(&stack[depth]);
}

/* Back to the main menu at once (after USB the lists may be out of date). */
static void ui_root(void)
{
    end_slide();
    while (depth > 1) {
        depth--;
        if (stack[depth].destroy)
            stack[depth].destroy(&stack[depth]);
    }
    message = NULL;
}

/* Drawn by Rockbox's USB code while the iPod is connected (mockup design). */
static void draw_connected(void)
{
    gfx_clear();
    gfx_text_centred(50, "Connected", C_BLACK, true);
    gfx_text_wrapped(66, "Eject the iPod on your computer before you unplug it.", 132, C_DARK);
    gfx_update();
}

/* Warn once when the battery gets low (Rockbox itself powers off when empty). */
static void check_battery(void)
{
    static bool warned = false;
    int level = battery_level();
    bool charging = false;
#if CONFIG_CHARGING
    charging = charger_inserted();
#endif
    if (level < 0)
        return;
    if (!warned && level < 10 && !charging) {
        warned = true;
        ui_message("Battery low");
    } else if (warned && (level >= 15 || charging))
        warned = false;
}

/* Rockbox saves the resume position when a song changes and on power-off,
 * but not on pause: keep it current, and flush it to disk, when pausing. */
static void save_position(void)
{
    struct mp3entry *id3 = audio_current_track();
    if (id3 && playlist_update_resume_info(id3) == 0)
        settings_save();
}

/* ---- drawing --------------------------------------------------------- */

/* Percent to draw in the battery icon. While charging the voltage reads high
 * (the charger lifts it), so show Apple-style stepping 0/25/50/75/100 once a
 * second instead; when charged show full; on battery the real level. */
static int header_battery_percent(void)
{
#if CONFIG_CHARGING >= CHARGING_MONITOR
    if (charging_state())
        return (int)((current_tick / HZ) % 5) * 25;
    if (charger_inserted())
        return 100;
#endif
    return battery_level();
}

/* Charging bolt (while charging) and the battery, at the right edge. */
void ui_draw_battery(int y)
{
#if CONFIG_CHARGING >= CHARGING_MONITOR
    if (charging_state())
        gfx_icon(UI_W - 28, y, &ICON_BOLT, C_BLACK);   /* x 132..136, battery at 139 */
#endif
    gfx_battery(UI_W - 21, y, header_battery_percent());
}

/* Settings > Clock: the main menu and Now Playing show the time as their title
 * (like Apple's "Time in Title"). The idle loop redraws every second, so it
 * ticks over by itself; ui_now() reads the RTC once a second at most. */
static const char *header_title(const char *title, char *buf, size_t n)
{
    if (global_settings.newui_clock && (depth == 1 || !strcmp(title, "Now Playing"))) {
        const struct tm *tm = ui_now();
        if (clock_is_set(tm)) {
            clock_text(buf, n, tm);
            return buf;
        }
    }
    return title;
}

static void draw_header(const char *title)
{
    char clk[16];
    title = header_title(title, clk, sizeof clk);
    gfx_rect(0, 0, UI_W, UI_HEADER_H, C_WHITE);
    /* as the mockup: fit to W - 50, then centre what is drawn */
    int max_w = UI_W - 50;
#if CONFIG_CHARGING >= CHARGING_MONITOR
    bool charging = charging_state();
    if (charging)
        max_w = 100;    /* centred: right edge <= 130, clear of the bolt at 132 */
#endif
    int tw = gfx_text_fit_width(title, max_w, true);
    gfx_text_fit((UI_W - tw) / 2, 5, title, max_w, C_BLACK, true);
    if (button_hold())
        gfx_icon(7, 6, &ICON_LOCK, C_BLACK);
    else {
        int st = audio_status();
        if (st & AUDIO_STATUS_PLAY)
            gfx_icon(8, 6, (st & AUDIO_STATUS_PAUSE) ? &ICON_PAUSE : &ICON_PLAY, C_BLACK);
    }
    ui_draw_battery(6);
    gfx_rect(0, UI_HEADER_H, UI_W, 1, C_LIGHT);
}

static void draw_content(struct ui_screen *s, int dx, long now)
{
    gfx_set_origin(dx);
    gfx_push_clip(0, UI_Y0, UI_W, UI_H - UI_Y0);
    if (s->draw)
        s->draw(s, now);
    else
        ui_list_draw(s, &s->list, now);
    gfx_pop_clip();
    gfx_set_origin(0);
}

static void draw_message_box(const char *text, bool lock)
{
    int bw = gfx_text_width(text, false) + 24, bh = 38;
    if (bw < 84) bw = 84;
    int x = (UI_W - bw) / 2, y = UI_Y0 + (UI_H - UI_Y0 - bh) / 2;
    gfx_rrect(x - 1, y - 1, bw + 2, bh + 2, C_WHITE, 2);
    gfx_rrect(x, y, bw, bh, C_BLACK, 2);
    if (lock) {
        gfx_icon((UI_W - ICON_LOCK.w) / 2, y + 7, &ICON_LOCK, C_WHITE);
        gfx_text_centred(y + 21, text, C_WHITE, false);
    } else
        gfx_text_centred(y + 15, text, C_WHITE, false);
}

static void draw_frame(long now)
{
    gfx_clear();
    draw_header(top()->title);
    if (slide.active) {
        long t = now - slide.start;
        /* ease-out cubic: e = 1 - (1 - k)^3, k = t / SLIDE_TICKS */
        long inv = SLIDE_TICKS - t;
        int off = UI_W - (int)(UI_W * inv * inv * inv / ((long)SLIDE_TICKS * SLIDE_TICKS * SLIDE_TICKS));
        if (slide.dir > 0) {
            draw_content(slide.leaving, -off, now);
            draw_content(top(), UI_W - off, now);
        } else {
            draw_content(top(), off - UI_W, now);
            draw_content(slide.leaving, off, now);
        }
    } else
        draw_content(top(), 0, now);

    if (message && TIME_BEFORE(now, message_until))
        draw_message_box(message, message_lock);
    else
        message = NULL;
    gfx_update();
}

/* Advance animations by 'ticks'. Returns true if another frame is needed soon. */
static bool step(int ticks, long now)
{
    bool more = false;
    if (slide.active) {
        if (now - slide.start >= SLIDE_TICKS)
            end_slide();
        else
            more = true;
    }
    struct ui_screen *s = top();
    if (s->draw) {
        if (s->animating && s->animating(s))
            more = true;
    } else if (ui_list_step(&s->list, ticks, motion))
        more = true;
    if (message)
        more = true;          /* so it disappears on time */
    return more;
}

/* ---- input ----------------------------------------------------------- */

static unsigned long btn_data;   /* the driver's data for the last button */

/* Rows (or steps) for one wheel event. The driver may report several
 * clicks at once; with accel, a fast spin moves further, as in Rockbox. */
int ui_wheel_steps(bool accel)
{
    int n = 1;
#ifdef HAVE_WHEEL_ACCELERATION
    n = accel ? button_apply_acceleration(btn_data) : (int)((btn_data >> 24) & 0x7f);
#else
    (void)accel;
#endif
    if (n < 1)  n = 1;
    if (n > 50) n = 50;
    return n;
}

static void handle_key(long key, bool repeat)
{
    struct ui_screen *s = top();
    if (s->key && s->key(s, key, repeat))
        return;
    switch (key) {
        case BUTTON_SCROLL_FWD:  ui_list_move(&s->list, +ui_wheel_steps(true)); break;
        case BUTTON_SCROLL_BACK: ui_list_move(&s->list, -ui_wheel_steps(true)); break;
        case BUTTON_SELECT:
            if (!repeat && !s->list.is_static && s->select && s->list.count > 0)
                s->select(s, s->list.sel);
            break;
        case BUTTON_MENU:
            if (!repeat) {
                if (message) message = NULL;
                else ui_pop();
            }
            break;
        default:
            break;
    }
}

/* Select held on a list row: the screen's long-press action, if it has one. */
static void do_hold_select(struct ui_screen *s)
{
    if (s->hold_select && (s->draw || (!s->list.is_static && s->list.count > 0)))   /* newui: Now Playing has no list */
        s->hold_select(s, s->list.sel);
}

#ifdef SIMULATOR
/* Scripted input for testing (the simulator only). NEWUI_SIM_SCRIPT names a
 * text file of steps, one per line:  sel menu play left right down up
 * holdsel (hold Select), hold (toggle the Hold switch), wait <ms>, shot
 * (save the screen as dump_NNNN.bmp in the simdisk), log <text>.
 * "down*8" repeats a step quickly (for fast scrolling). Steps are 0.3 s
 * apart, and the script starts 3 s after boot. */
#include "screendump.h"
extern bool hold_button_state;
static char script_buf[4096];
static char *script_pos;
static long script_due, script_release;
static int script_repeat;
static char script_step[32];

static void script_open(void)
{
    const char *path = getenv("NEWUI_SIM_SCRIPT");
    FILE *f = path ? fopen(path, "r") : NULL;
    if (!f)
        return;
    size_t n = fread(script_buf, 1, sizeof script_buf - 1, f);
    fclose(f);
    script_buf[n] = '\0';
    script_pos = script_buf;
    script_due = current_tick + 3 * HZ;
}

/* The next scripted button, or BUTTON_NONE. */
static long script_button(void)
{
    if (script_release) {                 /* the release of the last press */
        long b = script_release;
        script_release = 0;
        return b;
    }
    if (!script_pos || TIME_BEFORE(current_tick, script_due))
        return BUTTON_NONE;
    if (script_repeat <= 0) {             /* read the next line */
        while (*script_pos == '\n' || *script_pos == ' ')
            script_pos++;
        if (!*script_pos) {
            script_pos = NULL;
            debug_log("script done");
            return BUTTON_NONE;
        }
        char *end = strchr(script_pos, '\n');
        size_t len = end ? (size_t)(end - script_pos) : strlen(script_pos);
        if (len >= sizeof script_step)
            len = sizeof script_step - 1;
        memcpy(script_step, script_pos, len);
        script_step[len] = '\0';
        script_pos += len;
        char *star = strchr(script_step, '*');
        script_repeat = star ? atoi(star + 1) : 1;
        if (star)
            *star = '\0';
    }
    script_repeat--;
    script_due = current_tick + (script_repeat > 0 ? 3 : 30);
    const char *st = script_step;
    long b = BUTTON_NONE;
    if (!strcmp(st, "sel"))          b = BUTTON_SELECT;
    else if (!strcmp(st, "menu"))    b = BUTTON_MENU;
    else if (!strcmp(st, "play"))    b = BUTTON_PLAY;
    else if (!strcmp(st, "left"))    b = BUTTON_LEFT;
    else if (!strcmp(st, "right"))   b = BUTTON_RIGHT;
    else if (!strcmp(st, "down"))    return BUTTON_SCROLL_FWD;
    else if (!strcmp(st, "up"))      return BUTTON_SCROLL_BACK;
    else if (!strcmp(st, "holdsel")) return BUTTON_SELECT | BUTTON_MENU;
    else if (!strcmp(st, "hold"))    hold_button_state = !hold_button_state;
    else if (!strcmp(st, "shot"))    screen_dump();
    else if (!strncmp(st, "wait ", 5))
        script_due = current_tick + atoi(st + 5) * HZ / 1000;
    else if (!strncmp(st, "log ", 4))
        debug_log(st + 4);
    if (b != BUTTON_NONE)
        script_release = b | BUTTON_REL;
    return b;
}
#endif

void newui_main(void)
{
    long play_down_tick = 0, last = current_tick;
    bool play_down = false, animating = false;
    bool sel_down = false, sel_long = false;   /* Select on a screen with hold_select */
    long sel_down_tick = 0;
    /* Lock screen: shown over whatever screen is on top once Hold has been on
     * for LOCK_TICKS without a key; the screen stack is not touched. */
    bool hold_was = false, locked = false, poll_only = false;
    long hold_tick = current_tick, last_draw = 0, hint_until = 0;
#ifdef SIMULATOR
    script_open();
#endif
    nowplaying_init();               /* album art slot, before anything plays */

    /* Take the whole screen: no Rockbox status bar or theme. */
    FOR_NB_SCREENS(i)
        viewportmanager_theme_enable(i, false, NULL);

    /* When the backlight is off, the first press only wakes the screen. */
    global_settings.bl_filter_first_keypress = true;
    set_backlight_filter_keypress(true);

    usb_screen_draw_override = draw_connected;
    ui_push(menus_main, 0);
    draw_frame(current_tick);        /* show the menu before the (slower) resume */
    bool resumed = library_resume(); /* last song comes back paused, if any */
    long boot_tick = current_tick;
    bool alarm_pending = alarm_boot();   /* woken by the alarm: start the music */

    while (true) {
        if (alarm_poll())                /* the alarm time has arrived */
            alarm_pending = true;
        /* ring once music can start (a shuffle needs the library loaded) */
        if (alarm_pending && ((audio_status() & AUDIO_STATUS_PLAY) || library_ready())) {
            alarm_pending = false;
            ui_root();
            alarm_ring();
        }
        library_poll();
        check_battery();
        battlog_poll();
#ifdef SIMULATOR
        if (boot_tick && TIME_AFTER(current_tick, boot_tick + 3 * HZ)) {
            if (getenv("NEWUI_DEBUG_LOG")) {           /* resume check */
                FILE *f = fopen(getenv("NEWUI_DEBUG_LOG"), "a");
                if (f) {
                    struct mp3entry *id3 = audio_current_track();
                    fprintf(f, "%ld resume=%d audio_status=%x song=%s elapsed=%lu saved_elapsed=%lu\n",
                            current_tick, resumed, audio_status(),
                            id3 && id3->title ? id3->title : "-",
                            id3 ? id3->elapsed : 0, (unsigned long)global_status.resume_elapsed);
                    fclose(f);
                }
            }
            boot_tick = 0;
        }
#else
        (void)resumed; (void)boot_tick;
#endif
        bool hold = button_hold();
        if (hold != hold_was) {          /* the Hold switch moved */
            hold_was = hold;
            hold_tick = current_tick;
            poll_only = false;
        }
        if (locked && !hold) {           /* Hold off: back to the screen underneath */
            locked = false;
            poll_only = false;
#ifdef SIMULATOR
            debug_log("lock hide");
#endif
        } else if (!locked && hold && TIME_AFTER(current_tick, hold_tick + LOCK_TICKS)) {
            locked = true;
            poll_only = false;
#ifdef SIMULATOR
            debug_log("lock show");
#endif
        }

        long now = current_tick;
        animating = step((int)(now - last), now);
        last = now;
        if (locked)
            animating = false;           /* it only needs a redraw every second */
        if (!poll_only || TIME_AFTER(now, last_draw + HZ)) {
            if (locked) {
                lock_draw(TIME_BEFORE(now, hint_until));
                gfx_update();
            } else
                draw_frame(now);
            last_draw = now;
        }
        poll_only = false;

        /* While Hold is on, look at the switch often so that turning it off
         * is seen at once; the screen is still only redrawn once a second. */
        long tmo = animating ? FRAME_TICKS : (hold ? HOLD_POLL : HZ);
        { long np_t; if (!animating && nowplaying_poll_ticks(&np_t) && np_t < tmo) tmo = np_t; }  /* newui: lyrics view ~4 fps */
#ifdef SIMULATOR
        if (script_pos || script_release)
            tmo = 2;                     /* a test script is running */
#endif
        long btn = button_get_w_tmo(tmo);
        btn_data = button_get_data();
#ifdef SIMULATOR
        if (btn == BUTTON_NONE) {
            btn = script_button();
            if (btn != BUTTON_NONE)
                btn_data = 1;
        }
#endif
#ifdef SIMULATOR
        if (btn != BUTTON_NONE && getenv("NEWUI_DEBUG_LOG")) {  /* simulator key log */
            FILE *f = fopen(getenv("NEWUI_DEBUG_LOG"), "a");
            if (f) {
                fprintf(f, "%ld ui btn=%lx hold=%d depth=%d ready=%d\n", current_tick,
                        btn, button_hold(), depth, library_ready());
                fclose(f);
            }
        }
#endif
        if (btn == BUTTON_NONE) {
            poll_only = (tmo == HOLD_POLL);
            continue;
        }

        if (IS_SYSEVENT(btn)) {          /* USB, power-off and other system events */
            if (btn == SYS_POWEROFF || btn == SYS_REBOOT)
                battlog_flush();         /* readings held while idle */
            if (default_event_handler(btn) == SYS_USB_CONNECTED) {
                /* USB has finished: files may have changed */
                ui_root();
                library_after_usb();
            }
            continue;
        }

        if (button_hold()) {             /* Hold switch on: say so, ignore keys */
            if (!(btn & BUTTON_REL)) {
                if (locked)              /* the lock screen shows a small hint */
                    hint_until = current_tick + MESSAGE_TICKS;
                else {
                    hold_message();
                    hold_tick = current_tick;   /* lock 5 s after the last key */
                }
            }
            continue;
        }

        long key = btn & ~(BUTTON_REPEAT | BUTTON_REL);
        bool rel = btn & BUTTON_REL, rep = btn & BUTTON_REPEAT;

#ifdef HAVE_HARDWARE_CLICK
        if (!rel) {                      /* the piezo click, if Clicker is on */
            long click = btn;
            if (btn & (BUTTON_SCROLL_FWD | BUTTON_SCROLL_BACK))
                click &= ~BUTTON_REPEAT; /* click on every wheel step, like Apple */
            keyclick_click(true, click);
        }
#endif
        if (key == BUTTON_PLAY) {        /* tap = play/pause, hold = power off */
            if (!rel && !rep) { play_down = true; play_down_tick = current_tick; }
            else if (rep && play_down && TIME_AFTER(current_tick, play_down_tick + POWEROFF_HOLD)) {
                play_down = false;
                sys_poweroff();
            }
            else if (rel && play_down) {
                play_down = false;
                int st = audio_status();
                if (st & AUDIO_STATUS_PAUSE)     audio_resume();
                else if (st & AUDIO_STATUS_PLAY) {
                    audio_pause();
                    save_position();
                }
            }
            continue;
        }
#ifdef SIMULATOR
        /* The reviewer's tools cannot hold a key: 'n' stands for "hold Select"
         * (key_to_button() in uisimulator/buttonmap/ipod.c gives Select+Menu). */
        if (key == (BUTTON_SELECT | BUTTON_MENU)) {
            if (!rel && !rep)
                do_hold_select(top());
            continue;
        }
#endif
        if (key == BUTTON_SELECT) {      /* tap = select (on release), hold = hold_select */
            struct ui_screen *s = top();
            if (!rel && !rep && s->hold_select) {
                sel_down = true;
                sel_long = false;
                sel_down_tick = current_tick;
                continue;
            }
            if (!rel && !rep)
                sel_down = false;        /* a fresh press on another screen */
            if (sel_down) {
                if (rep) {
                    if (!sel_long && TIME_AFTER(current_tick, sel_down_tick + SELECT_HOLD)) {
                        sel_long = true;
                        do_hold_select(s);
                    }
                } else if (rel) {
                    sel_down = false;
                    if (!sel_long)
                        handle_key(BUTTON_SELECT, false);
                }
                continue;
            }
        }
        if (nowplaying_skip_key(key, rep, rel))   /* Left / Right */
            continue;
        if (!rel)
            handle_key(key, rep);
    }
}
