/* newui menus: Main, Music, Settings, About.
 * Settings change in place (Select cycles the value) and are saved with
 * Rockbox's own settings, so the playback engine uses them directly. */
#include <stdio.h>
#include <string.h>
#include "string-extra.h"
#include "config.h"
#include "kernel.h"
#include "audio.h"
#include "powermgmt.h"
#include "power.h"
#include "backlight.h"
#include "settings.h"
#include "playlist.h"
#include "misc.h"
#include "mv.h"
#include "menus/eq_menu.h"
#include "gfx.h"
#include "ui.h"
#include "library.h"
#include "nowplaying.h"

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

static const char *const music_labels[] = { "Artists", "Albums", "Songs", "Playlists" };
static const bool music_chev[] = { true, true, true, true };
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
        case 2: ui_push(library_all_songs, 0); break;
        case 3: ui_push(library_playlists, 0); break;
    }
}

static void menus_music(struct ui_screen *s, int arg)
{
    (void)arg;
    setup_menu(s, "Music", &music_def, 4, music_select);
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
    about_counts[0] = library_count_songs();
    about_counts[1] = library_count_artists();
    about_counts[2] = library_count_albums();
    ui_list_init(&s->list, 8);
    s->list.is_static = true;
    s->list.label = about_label;
    s->list.detail = about_detail;
}

/* ---- Settings --------------------------------------------------------- */

enum { SET_SHUFFLE, SET_REPEAT, SET_BACKLIGHT, SET_EQ, SET_ABOUT, SET_COUNT };
static const char *const settings_labels[] = { "Shuffle", "Repeat", "Backlight", "Equalizer", "About" };
static const bool settings_chev[] = { false, false, false, false, true };
static const struct menu_def settings_def = { settings_labels, settings_chev };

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
            return global_settings.eq_enabled ? "On" : "Off";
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
            global_settings.eq_enabled = !global_settings.eq_enabled;
            eq_enabled_option_callback(global_settings.eq_enabled);
            break;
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

static const char *const main_labels[] = { "Music", "Now Playing", "Shuffle Songs", "Settings" };
static const bool main_chev[] = { true, true, false, true };
static const struct menu_def main_def = { main_labels, main_chev };

static void main_select(struct ui_screen *s, int i)
{
    (void)s;
    switch (i) {
        case 0: ui_push(music_or_updating, 0);     break;
        case 1: ui_push(nowplaying_screen, 0);     break;
        case 2: library_shuffle_songs();           break;
        case 3: ui_push(menus_settings, 0);        break;
    }
}

void menus_main(struct ui_screen *s, int arg)
{
    (void)arg;
    setup_menu(s, "iPod", &main_def, 4, main_select);
}
