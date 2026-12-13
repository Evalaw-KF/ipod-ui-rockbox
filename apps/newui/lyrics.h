/* newui lyrics: reads the .lrc file next to the playing song. */
#ifndef NEWUI_LYRICS_H
#define NEWUI_LYRICS_H

#include <stdbool.h>

/* Load the .lrc for this audio file (once per path; cheap to call each frame).
 * Passing NULL or a file without lyrics leaves nothing loaded. */
void lyrics_load(const char *audio_path);
bool lyrics_available(void);
bool lyrics_synced(void);              /* has [mm:ss.xx] time tags */
int  lyrics_count(void);
const char *lyrics_line(int i);        /* "" for an instrumental gap */
/* Index of the line being sung at position ms (-1 before the first line;
 * for unsynced lyrics always -1). */
int  lyrics_index_at(long ms);

#endif
