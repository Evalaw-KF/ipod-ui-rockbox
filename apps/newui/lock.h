/* newui lock screen (Hold switch) and the clock helpers it shares with
 * Settings > Date & Time. */
#ifndef NEWUI_LOCK_H
#define NEWUI_LOCK_H

#include <stdbool.h>
#include <stddef.h>

struct tm;

/* Full-screen lock screen: clock, date and what is playing. 'hint' shows a
 * small "Hold is on" after a key was pressed. Draws one frame. */
void lock_draw(bool hint);

/* ---- clock helpers ---------------------------------------------------- */

#define CLOCK_MIN_YEAR 2020                    /* earlier: the RTC is not set */
#define CLOCK_MAX_YEAR 2099                    /* the RTC driver's limit is 2099 */

bool clock_is_set(const struct tm *tm);        /* year >= CLOCK_MIN_YEAR */
int  clock_days_in_month(int year, int month); /* month 1..12 */
int  clock_weekday(int year, int month, int day);  /* 0 = Sunday */
const char *clock_month_name(int month);       /* month 1..12 */
/* "14:05", or "2:05 PM" when the clock is set to 12-hour. */
void clock_text(char *buf, size_t n, const struct tm *tm);

#endif
