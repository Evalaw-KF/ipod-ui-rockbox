/* newui library: browsing the music database and .m3u playlists. */
#ifndef NEWUI_LIBRARY_H
#define NEWUI_LIBRARY_H

#include <stdbool.h>
#include <stddef.h>

struct ui_screen;

/* Call often from the main loop: builds the database the first time. */
void library_poll(void);
/* True when the database can be browsed. */
bool library_ready(void);
/* Short status text while it isn't ready, e.g. "Updating library". */
const char *library_status(void);

/* Screen initialisers for ui_push(). */
void library_artists(struct ui_screen *s, int arg);
void library_albums(struct ui_screen *s, int arg);
void library_genres(struct ui_screen *s, int arg);
void library_all_songs(struct ui_screen *s, int arg);
void library_playlists(struct ui_screen *s, int arg);

/* Counts for About (-1 if the database isn't ready). */
int library_count_songs(void);
int library_count_artists(void);
int library_count_albums(void);

/* Boot: restore the last queue and song, paused. False if nothing to resume. */
bool library_resume(void);
/* Changes whenever the database is rebuilt or updated after USB. */
int library_gen(void);
void library_shuffle_songs(void);
void library_after_usb(void);
/* While a big list plays: the song's position in the whole list. */
bool library_queue_position(int *pos, int *total);         /* rescan the disk for changes */
/* Database build progress: fills a status line, returns 0..1000 or -1. */
int library_progress(char *line, size_t n);   /* play everything shuffled, show Now Playing */

#endif
