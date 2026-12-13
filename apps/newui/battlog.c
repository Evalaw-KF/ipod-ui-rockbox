/* Battery log (see battlog.h). The file is opened, appended to and closed
 * for every line, so no handle is kept and pulling power loses at most one
 * line. Called from the main loop; a write is a few hundred bytes. */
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

static void write_line(int state)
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
    write(fd, line, len);
    close(fd);
}

void battlog_poll(void)
{
    static int last_state = -1;
    static long last_tick;

    int state = current_state();
    if (last_state < 0 || state != last_state
        || TIME_AFTER(current_tick, last_tick + LOG_INTERVAL)) {
        write_line(state);
        last_state = state;
        last_tick = current_tick;
    }
}
