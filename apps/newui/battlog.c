/* Battery log (see battlog.h). A reading is taken every minute and on every
 * state change. Rockbox only powers off after the card has been idle for the
 * whole "idle poweroff" time, so while the iPod sits idle on battery the
 * readings are kept in memory and written when the card is next used anyway,
 * or at shutdown (storage idle callback). While playing or on the charger,
 * when it cannot power off, each reading is written at once. */
#include <stdio.h>
#include <string.h>
#include "config.h"
#include "kernel.h"
#include "file.h"
#include "rbpaths.h"
#include "powermgmt.h"
#include "power.h"
#include "timefuncs.h"
#include "battlog.h"
#include "audio.h"
#include "ata_idle_notify.h"

#define LOG_PATH      ROCKBOX_DIR "/battery-log.csv"
#define LOG_OLD_PATH  ROCKBOX_DIR "/battery-log.old.csv"
#define LOG_MAX_BYTES (512 * 1024)
#define LOG_INTERVAL  (60 * HZ)

enum { ST_BATTERY, ST_CHARGING, ST_CHARGED };
static const char *const state_name[] = { "battery", "charging", "charged" };

static int current_state(void)
{
#if CONFIG_CHARGING >= CHARGING_MONITOR
    if (charging_state())
        return ST_CHARGING;
    if (charger_inserted())
        return ST_CHARGED;
#endif
    return ST_BATTERY;
}

static char pending[2048];          /* readings not yet written */
static int pending_len;
static bool flush_registered;

/* Append everything pending to the log file. */
static void flush(void)
{
    static char buf[sizeof pending];
    int len = pending_len;            /* copy first: the main thread may add */
    if (len <= 0)                     /* more while the write below yields */
        return;
    memcpy(buf, pending, len);
    pending_len = 0;

    int fd = open(LOG_PATH, O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (fd < 0)
        return;
    off_t size = lseek(fd, 0, SEEK_END);
    if (size > LOG_MAX_BYTES) {
        close(fd);
        remove(LOG_OLD_PATH);
        rename(LOG_PATH, LOG_OLD_PATH);
        fd = open(LOG_PATH, O_WRONLY | O_CREAT | O_APPEND, 0666);
        if (fd < 0)
            return;
        size = 0;
    }
    if (size <= 0) {
        static const char header[] = "date_time,uptime_s,millivolts,percent,state\n";
        write(fd, header, sizeof(header) - 1);
    }
    write(fd, buf, len);
    close(fd);
}

/* Storage idle callback: the card is busy anyway, or Rockbox is shutting down. */
static void flush_when_idle(void)
{
    flush_registered = false;
    flush();
}

static void add_line(int state)
{
    char line[96];
    int len;

#if CONFIG_RTC
    struct tm *tm = get_time();
    len = snprintf(line, sizeof(line), "%04d-%02d-%02d %02d:%02d:%02d,",
                   tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday,
                   tm->tm_hour, tm->tm_min, tm->tm_sec);
#else
    len = snprintf(line, sizeof(line), "-,");
#endif
    len += snprintf(line + len, sizeof(line) - len, "%ld,%d,%d,%s\n",
                    (long)(current_tick / HZ), battery_voltage(),
                    battery_level(), state_name[state]);
    if (pending_len + len > (int)sizeof pending)
        flush();                      /* about 30 readings: write them now */
    memcpy(pending + pending_len, line, len);
    pending_len += len;
}

void battlog_flush(void)
{
    add_line(current_state());        /* the last reading before power-off */
    flush();
}

void battlog_poll(void)
{
    static int last_state = -1;
    static long last_tick;

    int state = current_state();
    if (last_state < 0 || state != last_state
        || TIME_AFTER(current_tick, last_tick + LOG_INTERVAL)) {
        add_line(state);
        last_state = state;
        last_tick = current_tick;

        /* Rockbox cannot power off while playing or on the charger. */
        bool busy = (audio_status() == AUDIO_STATUS_PLAY) || state != ST_BATTERY;
        if (busy) {
            if (flush_registered) {
                unregister_storage_idle_func(flush_when_idle, false);
                flush_registered = false;
            }
            flush();
        } else if (!flush_registered) {
            flush_registered = true;
            register_storage_idle_func(flush_when_idle);
        }
    }
}
