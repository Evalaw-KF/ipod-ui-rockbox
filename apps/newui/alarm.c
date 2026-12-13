/* newui alarm.
 *
 * Settings: newui_alarm_on, newui_alarm_min (minutes after midnight). The PCF50605
 * RTC compares only hour, minute and second, so one arming repeats daily.
 * Powered off: rtc_enable_alarm(true) sets the "wake on RTC" bit that
 * Rockbox writes to the PMU when it shuts down; at boot rtc_check_alarm_started()
 * tells us the alarm woke the iPod. Powered on: the PMU's alarm interrupt is
 * consumed by the power thread, so the main loop compares the time itself, and
 * re-arms the RTC afterwards for the next day. "Sound" is always resume music
 * (or shuffle everything), starting 25 dB down and ramping up over ~50 s. */
#include <stdio.h>
#include <string.h>
#include "string-extra.h"
#include "config.h"
#include "kernel.h"
#include "button.h"
#include "audio.h"
#include "backlight.h"
#include "settings.h"
#include "sound.h"
#include "timefuncs.h"
#include "rtc.h"
#include "gfx.h"
#include "ui.h"
#include "library.h"
#include "nowplaying.h"
#include "lock.h"
#include "alarm.h"

#define RAMP_DB      25            /* start this far below the set volume */
#define RAMP_TICKS   (2 * HZ)      /* +1 dB this often */

static const char *const bell_rows[] = {
    "...#...", "..###..", ".#####.", ".#####.", ".#####.", "#######", "..###.."
};
const struct ui_icon ICON_ALARM = { 7, 7, bell_rows };

/* ---- time ---------------------------------------------------------------- */

const struct tm *ui_now(void)
{
    static struct tm tm;
    static long at = -HZ;
    if (TIME_AFTER(current_tick, at + HZ) || TIME_BEFORE(current_tick, at)) {
        tm = *get_time();
        at = current_tick;
    }
    return &tm;
}

bool alarm_is_set(void)
{
    return global_settings.newui_alarm_on;
}

static void min_text(char *buf, size_t n, int mins)
{
    struct tm tm;
    memset(&tm, 0, sizeof tm);
    tm.tm_hour = mins / 60;
    tm.tm_min = mins % 60;
    clock_text(buf, n, &tm);
}

const char *alarm_detail(char *buf, size_t n)
{
    if (!global_settings.newui_alarm_on)
        return "Off";
    min_text(buf, n, global_settings.newui_alarm_min);
    return buf;
}

/* Write the alarm to the RTC (or switch it off there). */
static void apply(void)
{
#ifdef HAVE_RTC_ALARM
    if (global_settings.newui_alarm_on) {
        rtc_set_alarm(global_settings.newui_alarm_min / 60,
                      global_settings.newui_alarm_min % 60);
        rtc_enable_alarm(true);
    } else
        rtc_enable_alarm(false);
#endif
}

/* ---- ringing ---------------------------------------------------------------- */

static int fired_stamp = -1;       /* day/minute that has rung already */
static int ramp_target, ramp_last; /* ramp_last = 0 and target = 0: none */
static bool ramping = false;
static long ramp_next;

static int stamp_of(const struct tm *tm)
{
    return (tm->tm_mon * 32 + tm->tm_mday) * 1440 + tm->tm_hour * 60 + tm->tm_min;
}

bool alarm_boot(void)
{
    bool woke = false;
#ifdef HAVE_RTC_ALARM
    woke = rtc_check_alarm_started(true);
#endif
    if (woke) {
        const struct tm *tm = ui_now();
        fired_stamp = stamp_of(tm);       /* alarm_poll must not ring again */
        woke = global_settings.newui_alarm_on;
    }
    apply();                              /* disables a stale alarm too */
    return woke;
}

bool alarm_poll(void)
{
    if (ramping && TIME_AFTER(current_tick, ramp_next)) {
        int cur = sound_current(SOUND_VOLUME);
        if (cur != ramp_last || cur >= ramp_target)
            ramping = false;              /* done, or the user turned it */
        else {
            ramp_last = cur + 1;
            sound_set_volume(ramp_last);
            ramp_next = current_tick + RAMP_TICKS;
        }
    }
    if (!global_settings.newui_alarm_on)
        return false;
    static long checked = 0;
    if (TIME_BEFORE(current_tick, checked + HZ) && checked)
        return false;
    checked = current_tick;
    const struct tm *tm = ui_now();
    if (!clock_is_set(tm))
        return false;
    if (tm->tm_hour * 60 + tm->tm_min != global_settings.newui_alarm_min ||
        stamp_of(tm) == fired_stamp)
        return false;
    fired_stamp = stamp_of(tm);
    apply();                              /* the power thread disabled it: next day */
    return true;
}

void alarm_ring(void)
{
    backlight_on();
    int target = sound_current(SOUND_VOLUME);
    int start = target - RAMP_DB;
    if (start < sound_min(SOUND_VOLUME))
        start = sound_min(SOUND_VOLUME);
    sound_set_volume(start);
    ramp_target = target;
    ramp_last = sound_current(SOUND_VOLUME);
    ramp_next = current_tick + RAMP_TICKS;
    ramping = ramp_last < target;

    int st = audio_status();
    if (st & AUDIO_STATUS_PLAY) {
        if (st & AUDIO_STATUS_PAUSE)
            audio_resume();
        ui_push(nowplaying_screen, 0);
    } else
        library_shuffle_songs();          /* nothing queued: shuffle all, shows Now Playing */
}

/* ---- Settings > Alarm --------------------------------------------------------- */

enum { AL_ON, AL_HOUR, AL_MINUTE, AL_SOUND, AL_COUNT };
static const char *const al_labels[] = { "Alarm", "Hour", "Minute", "Sound" };

static struct {
    int field;        /* AL_HOUR / AL_MINUTE being edited, -1 = none */
    int value;
} al = { -1, 0 };

static const char *al_label(struct ui_screen *s, int i, char *buf, size_t n)
{
    (void)s; (void)buf; (void)n;
    return al_labels[i];
}

static const char *al_detail(struct ui_screen *s, int i, char *buf, size_t n)
{
    (void)s;
    int mins = global_settings.newui_alarm_min;
    int v = al.field == i ? al.value : (i == AL_HOUR ? mins / 60 : mins % 60);
    char val[24];
    switch (i) {
        case AL_ON:
            return global_settings.newui_alarm_on ? "On" : "Off";
        case AL_SOUND:
            return "Resume music";
        case AL_HOUR:
            if (global_settings.timeformat == 1)
                snprintf(val, sizeof val, "%d %s", v % 12 ? v % 12 : 12, v < 12 ? "AM" : "PM");
            else
                snprintf(val, sizeof val, "%02d", v);
            break;
        default:
            snprintf(val, sizeof val, "%02d", v);
            break;
    }
    if (al.field == i)
        snprintf(buf, n, "< %s >", val);
    else
        snprintf(buf, n, "%s", val);
    return buf;
}

static void al_commit(void)
{
    if (al.field < 0)
        return;
    int mins = global_settings.newui_alarm_min;
    if (al.field == AL_HOUR)
        mins = al.value * 60 + mins % 60;
    else
        mins = (mins / 60) * 60 + al.value;
    global_settings.newui_alarm_min = mins;
    al.field = -1;
    fired_stamp = -1;
    apply();
    settings_save();
}

static void al_select(struct ui_screen *s, int i)
{
    (void)s;
    switch (i) {
        case AL_ON:
            global_settings.newui_alarm_on = !global_settings.newui_alarm_on;
            fired_stamp = -1;
            apply();
            settings_save();
            break;
        case AL_HOUR:
        case AL_MINUTE:
            al.field = i;
            al.value = i == AL_HOUR ? global_settings.newui_alarm_min / 60
                                    : global_settings.newui_alarm_min % 60;
            break;
    }
}

static bool al_key(struct ui_screen *s, long key, bool repeat)
{
    (void)s;
    if (al.field < 0)
        return false;
    switch (key) {
        case BUTTON_SCROLL_FWD:
        case BUTTON_SCROLL_BACK: {
            int span = al.field == AL_HOUR ? 24 : 60;
            int v = (al.value + (key == BUTTON_SCROLL_FWD ? 1 : -1) * ui_wheel_steps(true)) % span;
            al.value = v < 0 ? v + span : v;
            return true;
        }
        case BUTTON_SELECT:
        case BUTTON_MENU:
            if (!repeat)
                al_commit();
            return true;
    }
    return true;
}

static void al_destroy(struct ui_screen *s)
{
    (void)s;
    al_commit();
}

void menus_alarm(struct ui_screen *s, int arg)
{
    (void)arg;
    strlcpy(s->title, "Alarm", sizeof s->title);
    ui_list_init(&s->list, AL_COUNT);
    s->list.label = al_label;
    s->list.detail = al_detail;
    s->select = al_select;
    s->key = al_key;
    s->destroy = al_destroy;
    al.field = -1;
}
