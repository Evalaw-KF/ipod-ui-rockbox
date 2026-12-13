/* newui lyrics: parse a .lrc file (plain file I/O, capped at 16 KB).
 *
 *  [mm:ss.xx]text        one or more time tags in front of a line
 *  [ar:..] [ti:..] ...   other tags are ignored, except [offset:+/-ms]
 *  no time tags at all   shown as plain static text
 */
#include <stdlib.h>
#include <string.h>
#include "config.h"
#include "file.h"
#include "string-extra.h"
#include "lyrics.h"

#define LRC_MAX_BYTES 16384
#define LRC_MAX_LINES 320

static struct {
    char path[MAX_PATH];     /* audio file we last looked for lyrics of */
    bool loaded, synced;
    int n;
    long offset_ms;
    char text[LRC_MAX_BYTES + 1];
    long t[LRC_MAX_LINES];   /* time in ms (synced) */
    short off[LRC_MAX_LINES];/* start of each line's text in text[] */
} ly;

/* "[12:34.56]" or "[1:02]" at p? Returns the time and the chars used, or 0. */
static int parse_time(const char *p, long *ms)
{
    if (*p != '[' || p[1] < '0' || p[1] > '9')
        return 0;
    const char *q = p + 1;
    long m = 0, s = 0, frac = 0;
    while (*q >= '0' && *q <= '9') m = m * 10 + (*q++ - '0');
    if (*q != ':') return 0;
    q++;
    if (*q < '0' || *q > '9') return 0;
    while (*q >= '0' && *q <= '9') s = s * 10 + (*q++ - '0');
    if (*q == '.' || *q == ':') {
        q++;
        int digits = 0;
        long scale = 100;                 /* .5 = 500 ms, .05 = 50, .055 = 55 */
        while (*q >= '0' && *q <= '9') {
            if (digits < 3) { frac += (*q - '0') * scale; scale /= 10; }
            digits++; q++;
        }
    }
    if (*q != ']') return 0;
    *ms = (m * 60 + s) * 1000 + frac;
    return (int)(q + 1 - p);
}

static void add(long t, const char *text_start)
{
    if (ly.n < LRC_MAX_LINES) {
        ly.t[ly.n] = t;
        ly.off[ly.n] = (short)(text_start - ly.text);
        ly.n++;
    }
}

static void parse(void)
{
    char *p = ly.text;
    if ((unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF)
        p += 3;
    ly.n = 0;
    ly.synced = false;
    ly.offset_ms = 0;
    while (*p) {
        char *eol = p + strcspn(p, "\r\n");
        char *next = eol;
        while (*next == '\r' || *next == '\n') next++;
        *eol = '\0';

        long times[8];
        int nt = 0;
        char *q = p;
        long ms;
        int used;
        while (nt < 8 && (used = parse_time(q, &ms)) > 0) {
            times[nt++] = ms;
            q += used;
        }
        if (nt > 0) {
            if (!ly.synced)
                ly.n = 0;                 /* drop plain lines seen so far */
            ly.synced = true;
            while (*q == ' ') q++;
            for (int i = 0; i < nt; i++)
                add(times[i], q);
        } else if (strncasecmp(p, "[offset:", 8) == 0) {
            ly.offset_ms = strtol(p + 8, NULL, 10);
        } else if (*p == '[' && strchr(p, ']') && strchr(p, ':') &&
                   strchr(p, ':') < strchr(p, ']') && *(strchr(p, ']') + 1) == '\0') {
            /* [ar:..] [ti:..] [al:..] [by:..] ... : ignored */
        } else if (!ly.synced) {
            add(0, p);                    /* plain text */
        }
        p = next;
    }

    if (ly.synced) {                      /* sort by time (stable insertion sort) */
        for (int i = 1; i < ly.n; i++) {
            long t = ly.t[i];
            short o = ly.off[i];
            int j = i - 1;
            while (j >= 0 && ly.t[j] > t) {
                ly.t[j + 1] = ly.t[j];
                ly.off[j + 1] = ly.off[j];
                j--;
            }
            ly.t[j + 1] = t;
            ly.off[j + 1] = o;
        }
    }
}

void lyrics_load(const char *audio_path)
{
    if (!audio_path)
        audio_path = "";
    if (ly.path[0] && strcmp(ly.path, audio_path) == 0)
        return;                           /* already looked for this song */
    strlcpy(ly.path, audio_path, sizeof ly.path);
    ly.loaded = false;
    ly.n = 0;
    ly.synced = false;
    if (!*audio_path)
        return;

    char lrc[MAX_PATH];
    strlcpy(lrc, audio_path, sizeof lrc);
    char *dot = strrchr(lrc, '.');
    char *slash = strrchr(lrc, '/');
    if (dot && (!slash || dot > slash))
        *dot = '\0';
    strlcat(lrc, ".lrc", sizeof lrc);

    int fd = open(lrc, O_RDONLY);
    if (fd < 0)
        return;
    ssize_t got = read(fd, ly.text, LRC_MAX_BYTES);
    close(fd);
    if (got <= 0)
        return;
    ly.text[got] = '\0';
    parse();
    ly.loaded = ly.n > 0;
}

bool lyrics_available(void) { return ly.loaded; }
bool lyrics_synced(void)    { return ly.loaded && ly.synced; }
int  lyrics_count(void)     { return ly.loaded ? ly.n : 0; }

const char *lyrics_line(int i)
{
    if (!ly.loaded || i < 0 || i >= ly.n)
        return "";
    return ly.text + ly.off[i];
}

int lyrics_index_at(long ms)
{
    if (!lyrics_synced())
        return -1;
    ms += ly.offset_ms;                   /* [offset:+500] shows lines 500 ms earlier */
    int idx = -1;
    for (int i = 0; i < ly.n && ly.t[i] <= ms; i++)
        idx = i;
    return idx;
}
