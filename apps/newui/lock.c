/* newui lock screen. Drawn by the main loop over whatever screen is on top
 * (the screen stack is left alone) once the Hold switch has been on for a few
 * seconds. Layout, top to bottom: a status line (lock icon, battery), the time
 * in the big font, the date, and if a song is queued a rule, its title and
 * artist and a thin progress bar. Without a song the clock is centred. */
#include <stdio.h>
#include <string.h>
#include "string-extra.h"
#include "config.h"
#include "kernel.h"
#include "audio.h"
#include "settings.h"
#include "timefuncs.h"
#include "gfx.h"
#include "ui.h"
#include "lock.h"
#include "alarm.h"

static const char *const day_names[] = {
    "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"
};
static const char *const month_names[] = {
    "January", "February", "March", "April", "May", "June", "July", "August",
    "September", "October", "November", "December"
};

/* ---- clock helpers ---------------------------------------------------- */

bool clock_is_set(const struct tm *tm)
{
    return tm->tm_year + 1900 >= CLOCK_MIN_YEAR;
}

int clock_days_in_month(int year, int month)
{
    static const unsigned char days[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    return month == 2 && leap ? 29 : days[(month - 1) % 12];
}

int clock_weekday(int year, int month, int day)
{
    static const unsigned char t[] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    if (month < 3)
        year--;
    return (year + year / 4 - year / 100 + year / 400 + t[month - 1] + day) % 7;
}

const char *clock_month_name(int month)
{
    return month_names[(month - 1) % 12];
}

/* Hour as shown: 0..23, or 1..12 and the AM/PM suffix when 12-hour. */
static int shown_hour(int hour, const char **suffix)
{
    *suffix = NULL;
    if (global_settings.timeformat != 1)
        return hour;
    *suffix = hour < 12 ? "AM" : "PM";
    return hour % 12 ? hour % 12 : 12;
}

void clock_text(char *buf, size_t n, const struct tm *tm)
{
    const char *sfx;
    int h = shown_hour(tm->tm_hour, &sfx);
    if (sfx)
        snprintf(buf, n, "%d:%02d %s", h, tm->tm_min, sfx);
    else
        snprintf(buf, n, "%02d:%02d", h, tm->tm_min);
}

/* ---- the screen ---------------------------------------------------------- */

#define SIDE 8      /* margin of the status line and the progress bar */

/* The big clock, with a small AM/PM beside it in 12-hour mode; the pair is
 * centred. top = y of the top of the digits. Falls back to the normal font
 * (bold) if the big font file is missing. */
static void draw_clock(int top, const char *digits, const char *suffix)
{
    bool big = gfx_big_available();
    int dw = big ? gfx_big_width(digits) : gfx_text_width(digits, true);
    int sw = suffix ? gfx_text_width(suffix, true) : 0;
    int gap = suffix ? 4 : 0;
    int x = (UI_W - (dw + gap + sw)) / 2;
    if (big)
        gfx_big_text(x, top, digits, C_BLACK);
    else
        gfx_text(x, top + GFX_BIG_DIGIT_H / 2 - 4, digits, C_BLACK, true);
    if (suffix)       /* on the baseline of the digits */
        gfx_text(x + dw + gap, top + GFX_BIG_DIGIT_H - 8, suffix, C_DARK, true);
}

static void draw_centred_fit(int y, const char *s, int c, bool bold)
{
    int w = gfx_text_fit_width(s, UI_W - 2 * UI_MARGIN, bold);
    gfx_text_fit((UI_W - w) / 2, y, s, UI_W - 2 * UI_MARGIN, c, bold);
}

void lock_draw(bool hint)
{
    struct tm *tm = get_time();
    bool set = clock_is_set(tm);
    struct mp3entry *id3 = (audio_status() & AUDIO_STATUS_PLAY) ? audio_current_track() : NULL;

    gfx_clear();

    /* status line: lock icon left, battery right, a hint between */
    gfx_icon(7, 6, &ICON_LOCK, C_BLACK);
    if (alarm_is_set())
        gfx_icon(18, 6, &ICON_ALARM, C_BLACK);
    ui_draw_battery(6);
    if (hint)
        gfx_text_centred(5, "Hold is on", C_DARK, false);

    /* the time */
    char digits[16], date[40];
    const char *sfx = NULL;
    if (set) {
        int h = shown_hour(tm->tm_hour, &sfx);
        snprintf(digits, sizeof digits, global_settings.timeformat == 1 ? "%d:%02d" : "%02d:%02d",
                 h, tm->tm_min);
        snprintf(date, sizeof date, "%s %d %s",
                 day_names[clock_weekday(tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday)],
                 tm->tm_mday, clock_month_name(tm->tm_mon + 1));
    } else {
        strcpy(digits, "--:--");
        strcpy(date, "Set the time in Settings");
    }

    int top = id3 ? 20 : 46;               /* top of the digits */
    draw_clock(top, digits, sfx);
    draw_centred_fit(top + GFX_BIG_DIGIT_H + (id3 ? 10 : 11), date, C_DARK, false);
    if (!id3)
        return;

    /* what is playing: rule, title (the file name if untagged), artist */
    gfx_rect(UI_MARGIN, 72, UI_W - 2 * UI_MARGIN, 1, C_LIGHT);
    char name[64];
    const char *title = id3->title;
    if (!title || !*title) {
        const char *slash = strrchr(id3->path, '/');
        strlcpy(name, slash ? slash + 1 : id3->path, sizeof name);
        char *dot = strrchr(name, '.');
        if (dot) *dot = '\0';
        title = name;
    }
    draw_centred_fit(80, title, C_BLACK, true);
    const char *artist = id3->artist && *id3->artist ? id3->artist : id3->albumartist;
    if (artist && *artist)
        draw_centred_fit(94, artist, C_DARK, false);

    /* play/pause icon and a thin progress bar */
    bool paused = audio_status() & AUDIO_STATUS_PAUSE;
    gfx_icon(SIDE, 108, paused ? &ICON_PAUSE : &ICON_PLAY, C_BLACK);
    gfx_bar(SIDE + 12, 110, UI_W - 2 * SIDE - 12, 3, (long)id3->elapsed, (long)id3->length);
}
