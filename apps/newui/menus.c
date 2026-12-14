/* newui menus: Main, Music, Settings, About.
 * Settings change in place (Select cycles the value) and are saved with
 * Rockbox's own settings, so the playback engine uses them directly. */
#include <stdio.h>
#include <string.h>
#include "string-extra.h"
#include <stdio.h>
#include <stdlib.h>
#include "config.h"
#include "kernel.h"
#include "audio.h"
#include "powermgmt.h"
#include "power.h"
#include "backlight.h"
#include "lcd.h"
#include "settings.h"
#include "timefuncs.h"
#include "playlist.h"
#include "misc.h"
#include "mv.h"
#include "menus/eq_menu.h"
#include "gfx.h"
#include "ui.h"
#include "library.h"
#include "nowplaying.h"
#include "lock.h"
#include "eq.h"
#include "crossfeed.h"
#include "alarm.h"
#include "extras.h"

/* ---- helpers for simple fixed menus ---------------------------------- */

struct menu_def {
    const char *const *labels;
    const bool *chevrons;
};

static const char *def_label(struct ui_screen *s, int i, char *buf, size_t n)
{
    (void)buf; (void)n;
    return ((const struct menu_def *)s->ctx)->labels[i];
}

static bool def_chevron(struct ui_screen *s, int i)
{
    const struct menu_def *d = s->ctx;
    return d->chevrons && d->chevrons[i];
}

static void setup_menu(struct ui_screen *s, const char *title,
                       const struct menu_def *def, int count,
                       void (*select)(struct ui_screen *, int))
{
    strlcpy(s->title, title, sizeof s->title);
    s->ctx = (void *)def;
    ui_list_init(&s->list, count);
    s->list.label = def_label;
    s->list.chevron = def_chevron;
    s->select = select;
}

/* ---- Music ------------------------------------------------------------ */

static const char *const music_labels[] = { "Artists", "Albums", "Genres", "Songs", "Playlists" };
static const bool music_chev[] = { true, true, true, true, true };
static const struct menu_def music_def = { music_labels, music_chev };

static void music_select(struct ui_screen *s, int i)
{
    (void)s;
    if (!library_ready()) {
        ui_message(library_status());
        return;
    }
    switch (i) {
        case 0: ui_push(library_artists, 0);   break;
        case 1: ui_push(library_albums, 0);    break;
        case 2: ui_push(library_genres, 0);    break;
        case 3: ui_push(library_all_songs, 0); break;
        case 4: ui_push(library_playlists, 0); break;
    }
}

static void menus_music(struct ui_screen *s, int arg)
{
    (void)arg;
    setup_menu(s, "Music", &music_def, 5, music_select);
}

/* "Updating Library" (mockup): shown in place of the Music menu while the
 * database is being built, and turns into the menu when it is ready. */
static void updating_draw(struct ui_screen *s, long now)
{
    (void)s; (void)now;
    char line[40];
    int p = library_progress(line, sizeof line);
    gfx_text_centred(48, "Updating Library", C_BLACK, true);
    gfx_text_centred(63, line, C_DARK, false);
    if (p >= 0) {
        if (p > 1000) p = 1000;
        gfx_rrect(28, 82, 104, 4, C_LIGHT, 1);
        int w = 104 * p / 1000;
        if (w > 0) {
            gfx_push_clip(28, 82, w, 4);
            gfx_rrect(28, 82, 104, 4, C_BLACK, 1);
            gfx_pop_clip();
        }
    }
}

static bool updating_animating(struct ui_screen *s)
{
    if (library_ready()) {                 /* done: become the Music menu */
        memset(s, 0, sizeof *s);
        menus_music(s, 0);
    }
    return false;                          /* the loop redraws every second */
}

static void music_or_updating(struct ui_screen *s, int arg)
{
    if (library_ready()) {
        menus_music(s, arg);
        return;
    }
    ui_set_title(s, "Music");
    s->draw = updating_draw;
    s->animating = updating_animating;
}

/* ---- About ------------------------------------------------------------ */

static const char *const about_labels[] = { "Battery", "Charger", "Songs", "Artists", "Albums", "Capacity", "Available", "Version" };
static int about_counts[3];

/* KiB -> "119.1 GB" (or MB for small sizes) */
static void format_size(char *buf, size_t n, unsigned long long kib)
{
    unsigned long long mb10 = kib * 10 / 1024;               /* tenths of MB */
    if (mb10 >= 10240) {
        unsigned long long gb10 = kib * 10 / (1024 * 1024);  /* tenths of GB */
        snprintf(buf, n, "%u.%u GB", (unsigned)(gb10 / 10), (unsigned)(gb10 % 10));
    } else
        snprintf(buf, n, "%u MB", (unsigned)(mb10 / 10));
}

/* "87%  4.05 V" and the charger state: read on every draw so they stay live. */
static const char *battery_text(char *buf, size_t n)
{
    int cv = (battery_voltage() + 5) / 10;     /* centivolts, rounded */
#if CONFIG_CHARGING >= CHARGING_MONITOR
    if (charging_state()) {     /* the percentage is meaningless while charging */
        snprintf(buf, n, "%d.%02d V", cv / 100, cv % 100);
        return buf;
    }
#endif
    snprintf(buf, n, "%d%%  %d.%02d V", battery_level(), cv / 100, cv % 100);
    return buf;
}

static const char *charger_text(void)
{
#if CONFIG_CHARGING >= CHARGING_MONITOR
    if (charging_state())
        return "Charging";
    if (charger_inserted())
        return "Charged";
#endif
    return "Not connected";
}

static const char *about_detail(struct ui_screen *s, int i, char *buf, size_t n)
{
    (void)s;
    sector_t size = 0, free = 0;
    switch (i) {
        case 0:
            return battery_text(buf, n);
        case 1:
            return charger_text();
        case 2: case 3: case 4:
            if (about_counts[i - 2] < 0)
                return "-";
            snprintf(buf, n, "%d", about_counts[i - 2]);
            return buf;
        case 5:
        case 6:
            volume_size(IF_MV(0,) &size, &free);
            format_size(buf, n, i == 5 ? size : free);
            return buf;
        case 7:
            return "0.1";
    }
    return "";
}

static const char *about_label(struct ui_screen *s, int i, char *buf, size_t n)
{
    (void)s; (void)buf; (void)n;
    return about_labels[i];
}

static void menus_about(struct ui_screen *s, int arg)
{
    (void)arg;
    strlcpy(s->title, "About", sizeof s->title);
    /* Counting walks the whole database, so do it once per library state. */
    static int counted_gen = -1;
    if (counted_gen != library_gen() || about_counts[0] < 0) {
        about_counts[0] = library_count_songs();
        about_counts[1] = library_count_artists();
        about_counts[2] = library_count_albums();
        counted_gen = library_gen();
    }
    ui_list_init(&s->list, 8);
    s->list.is_static = true;
    s->list.label = about_label;
    s->list.detail = about_detail;
}

/* ---- Settings --------------------------------------------------------- */

enum {
    SET_SHUFFLE, SET_REPEAT, SET_BACKLIGHT, SET_EQ, SET_SOUNDCHECK, SET_CROSSFEED, SET_SLEEP, SET_AUTOOFF,
#ifdef HAVE_HARDWARE_CLICK
    SET_CLICKER,
#endif
#ifdef HAVE_LCD_CONTRAST
    SET_CONTRAST,
#endif
    SET_DATETIME, SET_CLOCK, SET_ALARM, SET_ABOUT, SET_COUNT
};
static const char *const settings_labels[] = {
    "Shuffle", "Repeat", "Backlight", "EQ", "Sound Check", "Crossfeed", "Sleep Timer", "Auto Off",
#ifdef HAVE_HARDWARE_CLICK
    "Clicker",
#endif
#ifdef HAVE_LCD_CONTRAST
    "Contrast",
#endif
    "Date & Time", "Clock", "Alarm", "About"
};
static const bool settings_chev[] = {
    false, false, false, true, false, false, false, false,
#ifdef HAVE_HARDWARE_CLICK
    false,
#endif
#ifdef HAVE_LCD_CONTRAST
    true,
#endif
    true, false, true, true
};
static const struct menu_def settings_def = { settings_labels, settings_chev };

/* Sleep timer: minutes; 0 = off. Rockbox's own timer (powermgmt.c) powers the
 * player off through the normal shutdown path when it runs out. */
static const int sleep_choices[] = { 0, 15, 30, 45, 60, 90, 120 };
#define N_SLEEP (int)(sizeof sleep_choices / sizeof sleep_choices[0])
/* Auto Off: Rockbox's "idle poweroff", minutes idle (paused or stopped) */
static const int autooff_choices[] = { 0, 5, 10, 15, 30, 60 };
#define N_AUTOOFF (int)(sizeof autooff_choices / sizeof autooff_choices[0])
static int sleep_idx;          /* what was last chosen (valid while active) */

#ifdef HAVE_LCD_CONTRAST
#define CONTRAST_STEP    3     /* raw units per row: the full range is 5..63 */
#define CONTRAST_ROWS    9
#define CONTRAST_CENTRE  (CONTRAST_ROWS / 2)
#endif

static const int backlight_choices[] = { 5, 10, 20, 30, 0 };   /* 0 = always on */
#define N_BACKLIGHT (int)(sizeof backlight_choices / sizeof backlight_choices[0])

static const char *settings_detail(struct ui_screen *s, int i, char *buf, size_t n)
{
    (void)s;
    switch (i) {
        case SET_SHUFFLE:
            return global_settings.playlist_shuffle ? "On" : "Off";
        case SET_REPEAT:
            switch (global_settings.repeat_mode) {
                case REPEAT_ALL: return "All";
                case REPEAT_ONE: return "One";
                default:         return "Off";
            }
        case SET_BACKLIGHT: {
            int t = global_settings.backlight_timeout;
            if (t == 0)  return "Always";
            if (t < 0)   return "Off";
            snprintf(buf, n, "%d s", t);
            return buf;
        }
        case SET_EQ:
            return eq_preset_name();
        case SET_SOUNDCHECK:
            return global_settings.replaygain_settings.type != REPLAYGAIN_OFF ? "On" : "Off";
        case SET_CROSSFEED:
            return global_settings.crossfeed ? "On" : "Off";
        case SET_AUTOOFF:
            if (global_settings.poweroff <= 0)
                return "Off";
            snprintf(buf, n, "%d min", global_settings.poweroff);
            return buf;
        case SET_SLEEP: {
            if (!get_sleep_timer_active())
                return "Off";
            int mins = (get_sleep_timer() + 59) / 60;     /* recomputed per draw */
            snprintf(buf, n, "%d min", mins);
            return buf;
        }
#ifdef HAVE_HARDWARE_CLICK
        case SET_CLICKER:
            return global_settings.keyclick_hardware ? "On" : "Off";
#endif
#ifdef HAVE_LCD_CONTRAST
        case SET_CONTRAST: {
            int d = global_settings.contrast - lcd_default_contrast();
            if (d == 0)
                return "Default";
            if (d % CONTRAST_STEP)
                return "Custom";
            snprintf(buf, n, "%+d", d / CONTRAST_STEP);
            return buf;
        }
#endif
        case SET_CLOCK:
            return global_settings.newui_clock ? "On" : "Off";
        case SET_ALARM:
            return alarm_detail(buf, n);
        case SET_DATETIME: {
            struct tm *tm = get_time();
            if (!clock_is_set(tm))
                return "Not set";
            clock_text(buf, n, tm);
            return buf;
        }
    }
    return NULL;
}

static bool playing(void)
{
    return (audio_status() & AUDIO_STATUS_PLAY) == AUDIO_STATUS_PLAY;
}

/* Same effect as Rockbox's own shuffle setting callback. */
static void apply_shuffle(bool on)
{
    struct playlist_info *pl = playlist_get_current();
    if (pl->started && playing()) {
        replaygain_update();
        if (on) playlist_randomise(pl, current_tick, true);
        else    playlist_sort(pl, true);
    }
}

static int next_backlight(int current)
{
    for (int i = 0; i < N_BACKLIGHT; i++)
        if (backlight_choices[i] == current)
            return backlight_choices[(i + 1) % N_BACKLIGHT];
    for (int i = 0; i < N_BACKLIGHT - 1; i++)   /* unusual value: next larger one */
        if (current < backlight_choices[i])
            return backlight_choices[i];
    return backlight_choices[N_BACKLIGHT - 1];
}

#ifdef HAVE_LCD_CONTRAST
/* ---- Contrast: a list of steps, applied live as the wheel moves ------- */

static int contrast_value(int row)
{
    int v = lcd_default_contrast() + (row - CONTRAST_CENTRE) * CONTRAST_STEP;
    if (v < MIN_CONTRAST_SETTING) v = MIN_CONTRAST_SETTING;
    if (v > MAX_CONTRAST_SETTING) v = MAX_CONTRAST_SETTING;
    return v;
}

static const char *contrast_label(struct ui_screen *s, int i, char *buf, size_t n)
{
    (void)s;
    if (i == CONTRAST_CENTRE)
        return "0 (Default)";
    snprintf(buf, n, "%+d", i - CONTRAST_CENTRE);
    return buf;
}

static void contrast_select(struct ui_screen *s, int i)
{
    (void)s;
    global_settings.contrast = contrast_value(i);
    lcd_set_contrast(global_settings.contrast);
    settings_save();
    ui_pop();
}

static bool contrast_key(struct ui_screen *s, long key, bool repeat)
{
    switch (key) {
        case BUTTON_SCROLL_FWD:
        case BUTTON_SCROLL_BACK:
            ui_list_move(&s->list, (key == BUTTON_SCROLL_FWD ? 1 : -1) * ui_wheel_steps(true));
            lcd_set_contrast(contrast_value(s->list.sel));   /* live preview */
            return true;
        case BUTTON_MENU:
            if (!repeat)       /* leaving without Select: back to the saved value */
                lcd_set_contrast(global_settings.contrast);
            return false;      /* the normal handler pops the screen */
    }
    return false;
}

static void menus_contrast(struct ui_screen *s, int arg)
{
    (void)arg;
    strlcpy(s->title, "Contrast", sizeof s->title);
    ui_list_init(&s->list, CONTRAST_ROWS);
    /* Start on the current value if it is one of the rows, else on the
     * default, so there is always a safe reference to go back to. */
    int sel = CONTRAST_CENTRE;
    for (int r = 0; r < CONTRAST_ROWS; r++)
        if (contrast_value(r) == global_settings.contrast)
            sel = r;
#ifdef SIMULATOR
    if (getenv("NEWUI_DEBUG_LOG")) {
        FILE *f = fopen(getenv("NEWUI_DEBUG_LOG"), "a");
        if (f) { fprintf(f, "contrast open: setting=%d sel=%d\n", global_settings.contrast, sel); fclose(f); }
    }
#endif
    s->list.sel = sel;
    s->list.top = sel >= UI_LIST_VISIBLE ? sel - UI_LIST_VISIBLE + 1 : 0;
    s->list.bar_q = sel * UI_ROW * 16;            /* list.c: 16 steps per px */
    s->list.scroll_q = s->list.top * UI_ROW * 16;
    s->list.label = contrast_label;
    s->select = contrast_select;
    s->key = contrast_key;
}
#endif

/* ---- Date & Time -------------------------------------------------------- */

/* A list of the fields. Select on Hour..Year edits it: the wheel changes the
 * value (it wraps), Select or Menu ends the edit and writes the clock. The
 * rows show the live clock until an edit starts. The last row, Clock, toggles
 * 24-hour / 12-hour at once. */
enum { DT_HOUR, DT_MINUTE, DT_DAY, DT_MONTH, DT_YEAR, DT_FORMAT, DT_COUNT };
static const char *const dt_labels[] = { "Hour", "Minute", "Day", "Month", "Year", "Clock" };
static const struct menu_def dt_def = { dt_labels, NULL };

static struct {
    int field;        /* row being edited, -1 = none */
    int value;        /* its new value (Month 1..12, Year 2020..2099) */
} dt = { -1, 0 };

/* The RTC, or a starting point if it has never been set. */
static void dt_now(struct tm *tm)
{
    *tm = *get_time();
    if (!clock_is_set(tm)) {
        tm->tm_year = 2026 - 1900;
        tm->tm_mon = 0;
        tm->tm_mday = 1;
        tm->tm_hour = tm->tm_min = tm->tm_sec = 0;
    }
}

static int dt_value(const struct tm *tm, int field)
{
    switch (field) {
        case DT_HOUR:   return tm->tm_hour;
        case DT_MINUTE: return tm->tm_min;
        case DT_DAY:    return tm->tm_mday;
        case DT_MONTH:  return tm->tm_mon + 1;
        default:        return tm->tm_year + 1900;
    }
}

static void dt_range(const struct tm *tm, int field, int *lo, int *hi)
{
    switch (field) {
        case DT_HOUR:   *lo = 0;  *hi = 23; break;
        case DT_MINUTE: *lo = 0;  *hi = 59; break;
        case DT_DAY:    *lo = 1;  *hi = clock_days_in_month(tm->tm_year + 1900, tm->tm_mon + 1); break;
        case DT_MONTH:  *lo = 1;  *hi = 12; break;
        default:        *lo = CLOCK_MIN_YEAR; *hi = CLOCK_MAX_YEAR; break;
    }
}

/* End an edit: apply the field to the clock as it is now (so the seconds
 * go on counting while editing) and write it. Hour and minute restart the
 * seconds at 0. */
static void dt_commit(void)
{
    if (dt.field < 0)
        return;
    struct tm tm;
    dt_now(&tm);
    switch (dt.field) {
        case DT_HOUR:   tm.tm_hour = dt.value; tm.tm_sec = 0; break;
        case DT_MINUTE: tm.tm_min = dt.value;  tm.tm_sec = 0; break;
        case DT_DAY:    tm.tm_mday = dt.value; break;
        case DT_MONTH:  tm.tm_mon = dt.value - 1; break;
        case DT_YEAR:   tm.tm_year = dt.value - 1900; break;
    }
    int dim = clock_days_in_month(tm.tm_year + 1900, tm.tm_mon + 1);
    if (tm.tm_mday > dim)                /* 31 Jan -> Feb, or 29 Feb -> a common year */
        tm.tm_mday = dim;
    tm.tm_wday = clock_weekday(tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
    tm.tm_yday = 0;                      /* not used by the RTC */
    tm.tm_isdst = -1;
    set_time(&tm);                       /* fails only for values we do not produce */
    dt.field = -1;
}

static const char *dt_detail(struct ui_screen *s, int i, char *buf, size_t n)
{
    (void)s;
    struct tm tm;
    dt_now(&tm);
    if (i == DT_FORMAT)
        return global_settings.timeformat == 1 ? "12-hour" : "24-hour";
    bool editing = dt.field == i;
    int v = editing ? dt.value : dt_value(&tm, i);
    char val[24];
    switch (i) {
        case DT_HOUR:
            if (global_settings.timeformat == 1)
                snprintf(val, sizeof val, "%d %s", v % 12 ? v % 12 : 12, v < 12 ? "AM" : "PM");
            else
                snprintf(val, sizeof val, "%02d", v);
            break;
        case DT_MINUTE: snprintf(val, sizeof val, "%02d", v); break;
        case DT_MONTH:  snprintf(val, sizeof val, "%s", clock_month_name(v)); break;
        default:        snprintf(val, sizeof val, "%d", v); break;
    }
    if (editing)
        snprintf(buf, n, "< %s >", val);     /* the wheel changes it */
    else
        snprintf(buf, n, "%s", val);
    return buf;
}

static void dt_select(struct ui_screen *s, int i)
{
    (void)s;
    if (i == DT_FORMAT) {
        global_settings.timeformat = global_settings.timeformat == 1 ? 0 : 1;
        settings_save();
        return;
    }
    struct tm tm;
    dt_now(&tm);
    dt.field = i;
    dt.value = dt_value(&tm, i);
}

static bool dt_key(struct ui_screen *s, long key, bool repeat)
{
    (void)s;
    if (dt.field < 0)
        return false;                        /* normal list handling */
    switch (key) {
        case BUTTON_SCROLL_FWD:
        case BUTTON_SCROLL_BACK: {
            struct tm tm;
            dt_now(&tm);
            int lo, hi;
            dt_range(&tm, dt.field, &lo, &hi);
            int span = hi - lo + 1;
            int v = (dt.value - lo + (key == BUTTON_SCROLL_FWD ? 1 : -1) * ui_wheel_steps(true)) % span;
            dt.value = lo + (v < 0 ? v + span : v);        /* wraps around */
            return true;
        }
        case BUTTON_SELECT:
        case BUTTON_MENU:
            if (!repeat)
                dt_commit();                 /* leave edit mode, stay on this screen */
            return true;
    }
    return true;                             /* other keys do nothing while editing */
}

static void dt_destroy(struct ui_screen *s)
{
    (void)s;
    dt_commit();                             /* e.g. USB connected mid-edit */
}

static void menus_datetime(struct ui_screen *s, int arg)
{
    (void)arg;
    setup_menu(s, "Date & Time", &dt_def, DT_COUNT, dt_select);
    s->list.detail = dt_detail;
    s->key = dt_key;
    s->destroy = dt_destroy;
    dt.field = -1;
}

static void settings_select(struct ui_screen *s, int i)
{
    (void)s;
    switch (i) {
        case SET_SHUFFLE:
            global_settings.playlist_shuffle = !global_settings.playlist_shuffle;
            apply_shuffle(global_settings.playlist_shuffle);
            break;
        case SET_REPEAT: {
            int r = global_settings.repeat_mode;
            /* Off -> One -> All -> Off (same order as the mockup) */
            global_settings.repeat_mode = r == REPEAT_OFF ? REPEAT_ONE
                                        : r == REPEAT_ONE ? REPEAT_ALL : REPEAT_OFF;
            if (playing())
                audio_flush_and_reload_tracks();
            break;
        }
        case SET_BACKLIGHT:
            global_settings.backlight_timeout = next_backlight(global_settings.backlight_timeout);
            backlight_set_timeout(global_settings.backlight_timeout);
            break;
        case SET_EQ:
            ui_push(menus_eq, 0);
            return;
        case SET_SOUNDCHECK:
            /* On = album gain, or track gain when shuffling (REPLAYGAIN_SHUFFLE) */
            global_settings.replaygain_settings.type =
                global_settings.replaygain_settings.type == REPLAYGAIN_OFF
                ? REPLAYGAIN_SHUFFLE : REPLAYGAIN_OFF;
            replaygain_update();       /* applies it to the DSP at once */
            break;
        case SET_CROSSFEED:
            /* On = Rockbox's Meier crossfeed: a little of each channel into
             * the other, so hard-panned recordings are easier on headphones */
            global_settings.crossfeed = global_settings.crossfeed ? 0 : 1;
            dsp_set_crossfeed_type(global_settings.crossfeed);
            break;
        case SET_AUTOOFF: {
            int k = 0;                 /* the next choice after the current one */
            while (k < N_AUTOOFF && autooff_choices[k] <= global_settings.poweroff)
                k++;
            global_settings.poweroff = autooff_choices[k % N_AUTOOFF];
            set_poweroff_timeout(global_settings.poweroff);
            break;
        }
        case SET_SLEEP:
            /* the timer is not a saved setting: it is a one-shot */
            sleep_idx = get_sleep_timer_active() ? (sleep_idx + 1) % N_SLEEP : 1;
            set_sleeptimer_duration(sleep_choices[sleep_idx]);   /* 0 cancels */
            return;
#ifdef HAVE_HARDWARE_CLICK
        case SET_CLICKER:
            /* newui calls keyclick_click() for every key press, which reads this */
            global_settings.keyclick_hardware = !global_settings.keyclick_hardware;
            if (!global_settings.keyclick_hardware)
                global_settings.keyclick = 0;     /* nothing else may click either */
            break;
#endif
#ifdef HAVE_LCD_CONTRAST
        case SET_CONTRAST:
            ui_push(menus_contrast, 0);
            return;
#endif
        case SET_DATETIME:
            ui_push(menus_datetime, 0);
            return;
        case SET_CLOCK:
            global_settings.newui_clock = !global_settings.newui_clock;
            break;
        case SET_ALARM:
            ui_push(menus_alarm, 0);
            return;
        case SET_ABOUT:
            ui_push(menus_about, 0);
            return;
    }
    settings_save();
}

static void menus_settings(struct ui_screen *s, int arg)
{
    (void)arg;
    setup_menu(s, "Settings", &settings_def, SET_COUNT, settings_select);
    s->list.detail = settings_detail;
}

/* ---- Main ------------------------------------------------------------- */

static const char *const main_labels[] = { "Music", "Now Playing", "Shuffle Songs", "Extras", "Settings" };
static const bool main_chev[] = { true, true, false, true, true };
static const struct menu_def main_def = { main_labels, main_chev };

static void main_select(struct ui_screen *s, int i)
{
    (void)s;
    switch (i) {
        case 0: ui_push(music_or_updating, 0);     break;
        case 1: ui_push(nowplaying_screen, 0);     break;
        case 2: library_shuffle_songs();           break;
        case 3: ui_push(menus_extras, 0);          break;
        case 4: ui_push(menus_settings, 0);        break;
    }
}

void menus_main(struct ui_screen *s, int arg)
{
    (void)arg;
    setup_menu(s, "iPod", &main_def, 5, main_select);
}
