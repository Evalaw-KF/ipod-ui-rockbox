/* newui alarm: Settings > Alarm, the RTC wake-up and the "iPod is on" trigger. */
#ifndef NEWUI_ALARM_H
#define NEWUI_ALARM_H

#include <stdbool.h>
#include <stddef.h>

#include "gfx.h"

struct ui_screen;
struct tm;

extern const struct ui_icon ICON_ALARM;   /* 7x7 bell */

/* The RTC time, read at most once a second (cheap to call every frame). */
const struct tm *ui_now(void);

/* Row detail in Settings: "Off", or the alarm time ("07:30" / "7:30 AM"). */
const char *alarm_detail(char *buf, size_t n);

bool alarm_is_set(void);                 /* on, and the clock is set */

/* ui_push() entry point: the Alarm screen. */
void menus_alarm(struct ui_screen *s, int arg);

/* Once at start-up, before the main loop: arms the RTC wake-up. Returns true
 * if the iPod was switched on by the alarm. */
bool alarm_boot(void);

/* Call every loop pass: true when the alarm time has just arrived (the iPod
 * is on); also steps the volume ramp of a ringing alarm. */
bool alarm_poll(void);

/* Start the music (gently), and show Now Playing. The caller has gone back to
 * the main menu first. */
void alarm_ring(void);

#endif
