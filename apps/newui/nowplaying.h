/* newui Now Playing screen and transport controls. */
#ifndef NEWUI_NOWPLAYING_H
#define NEWUI_NOWPLAYING_H

#include <stdbool.h>

struct ui_screen;

void nowplaying_screen(struct ui_screen *s, int arg);  /* for ui_push() */
void nowplaying_set_shuffled(bool on);   /* shows the shuffle icon */
void nowplaying_prev(void);              /* Left: restart, or previous song */
void nowplaying_next(void);              /* Right: next song */
/* Left/Right on any screen: tap = previous/next, hold = rewind/fast-forward.
 * Returns true if the key was Left or Right. */
bool nowplaying_skip_key(long key, bool repeat, bool release);

#endif
