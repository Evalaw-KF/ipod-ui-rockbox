/* Battery log for calibrating the voltage table: one CSV line a minute and
 * on every battery/charging/charged change, in ROCKBOX_DIR/battery-log.csv. */
#ifndef NEWUI_BATTLOG_H
#define NEWUI_BATTLOG_H

/* Cheap; call on every pass of the main loop. */
void battlog_poll(void);
/* Write any readings held in memory: call before powering off. */
void battlog_flush(void);

#endif
