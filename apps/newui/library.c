/* newui library: Artists > Albums > Songs, Albums, Songs and Playlists.
 *
 * Every list screen loads its rows once, when it opens, from Rockbox's music
 * database (tagcache). Rows live in one block of Rockbox's movable memory
 * (core_alloc), pinned so it stays put while the screen is open, and freed
 * when the screen is closed. Sorting ignores case, accents and a leading
 * "The ", the way an iPod does.
 *
 * Artists use Rockbox's "canonical artist": the album artist when a file has
 * one, otherwise the artist. Compilations tagged "Various Artists" therefore
 * appear once, under Various Artists.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "string-extra.h"
#include "config.h"
#include "system.h"
#include "kernel.h"
#include "core_alloc.h"
#include "tagcache.h"
#include "settings.h"
#include "file.h"
#include "dir.h"
#include "rbunicode.h"
#include "rbpaths.h"
#include "misc.h"
#include "gfx.h"
#include "ui.h"
#include "library.h"
#include "playlist.h"
#include "audio.h"
#include "nowplaying.h"

/* ---- database readiness -------------------------------------------------- */

static bool rebuild_requested = false;

/* How long list loads take: the simulator's debug log (NEWUI_DEBUG_LOG), and
 * on the iPod /.rockbox/newui-timing.log (started afresh past 32 KB). */
static void lib_time(const char *what, long start, int count)
{
    char line[96];
    int len = snprintf(line, sizeof line, "%ld lib %s: %d rows, %ld ms\n", current_tick,
                       what, count, (current_tick - start) * (1000 / HZ));
#ifdef SIMULATOR
    const char *path = getenv("NEWUI_DEBUG_LOG");
    FILE *f = path ? fopen(path, "a") : NULL;
    (void)len;
    if (f) {
        fputs(line, f);
        fclose(f);
    }
#else
    int fd = open(ROCKBOX_DIR "/newui-timing.log", O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (fd < 0)
        return;
    if (lseek(fd, 0, SEEK_END) > 32 * 1024) {
        close(fd);
        fd = open(ROCKBOX_DIR "/newui-timing.log", O_WRONLY | O_CREAT | O_TRUNC, 0666);
        if (fd < 0)
            return;
    }
    write(fd, line, len);
    close(fd);
#endif
}
#define LIB_TIME(what, start, count) lib_time(what, start, count)

static void src_poll(void);
static int lib_gen = 1;        /* changes whenever the database is rebuilt */
int library_gen(void) { return lib_gen; }
static bool was_ready = false;

void library_poll(void)
{
    struct tagcache_stat *st = tagcache_get_stat();
    /* No usable database once Rockbox has finished checking: build one. */
    if (!rebuild_requested && st->initialized && st->readyvalid && !st->ready) {
        rebuild_requested = true;
        tagcache_rebuild();
    }
    /* Lists opened before a rebuild point at old database positions. */
    bool ready = library_ready();
    if (ready && !was_ready)
        lib_gen++;
    was_ready = ready;
    src_poll();
}

void library_after_usb(void)
{
    lib_gen++;
    if (library_ready())
        tagcache_update();       /* look for added, changed and deleted files */
}

int library_progress(char *line, size_t n)
{
    struct tagcache_stat *st = tagcache_get_stat();
    int step = tagcache_get_commit_step();
    if (step > 0) {
        strlcpy(line, "Saving", n);
        return 800 + 200 * step / TAG_COUNT;
    }
    if (st->processed_entries > 0)
        snprintf(line, n, "%d folders checked", st->processed_entries);
    else
        strlcpy(line, "Looking for music", n);
    return st->progress >= 0 ? st->progress * 8 : -1;
}

bool library_ready(void)
{
    return tagcache_is_usable() && tagcache_get_commit_step() == 0;
}

const char *library_status(void)
{
    static char buf[40];
    struct tagcache_stat *st = tagcache_get_stat();
    if (st->processed_entries > 0)
        snprintf(buf, sizeof buf, "Updating library (%d)", st->processed_entries);
    else
        strlcpy(buf, "Updating library", sizeof buf);
    return buf;
}

/* ---- sorting --------------------------------------------------------------- */

/* Base letter for U+00C0..U+017F (Latin-1 Supplement and Latin Extended-A),
 * so "Élan" sorts with E and "Ågård" with A. */
static const char fold_table[] =
    "aaaaaaaceeeeiiiidnoooooxouuuuytsaaaaaaaceeeeiiiidnooooo/ouuuuyty"
    "aaaaaaccccccccddddeeeeeeeeeegggggggghhhhiiiiiiiiiiiijjkkkllllllllllnnnnnnnnnoooooooorrrrrrssssssssttttttuuuuuuuuuuuuwwyyyzzzzzzs";

static unsigned fold(ucschar_t c)
{
    if (c >= 'A' && c <= 'Z') return c + 32;
    if (c >= 0xC0 && c <= 0x17F) return (unsigned char)fold_table[c - 0xC0];
    return c;
}

static const unsigned char *skip_the(const char *s)
{
    if (strncasecmp(s, "the ", 4) == 0 && s[4])
        return (const unsigned char *)s + 4;
    return (const unsigned char *)s;
}

static int name_cmp(const char *a, const char *b)
{
    const unsigned char *pa = skip_the(a), *pb = skip_the(b);
    for (;;) {
        ucschar_t ca, cb;
        pa = utf8decode(pa, &ca);
        pb = utf8decode(pb, &cb);
        unsigned fa = fold(ca), fb = fold(cb);
        if (fa != fb) return fa < fb ? -1 : 1;
        if (!ca) return strcmp(a, b);    /* same letters: keep a stable order */
    }
}

/* ---- row storage ------------------------------------------------------------ */

#define F_UNKNOWN 1          /* "<Untagged>" in the database: sorts last */

struct lib_entry {
    int32_t id;              /* tag seek (artist, album), song's master index id,
                                or -1 for a playlist song not in the database */
    int32_t name;            /* display name: offset in the string pool */
    int32_t path;            /* file path: offset in the pool, or -1 */
    int16_t disc, track;
    uint8_t flags;
    int32_t artist;          /* albums: album artist seek; -1 otherwise */
    int32_t sample;          /* albums: one song's index id; -1 otherwise */
};

struct lib_list {
    int count, cap;
    int pool_used, pool_cap;
    struct lib_entry e[];    /* cap entries, then pool_cap bytes of strings */
};

#define POOL(l) ((char *)&(l)->e[(l)->cap])

static int list_alloc(int cap, int pool_cap, struct lib_list **out)
{
    size_t size = sizeof(struct lib_list) + cap * sizeof(struct lib_entry) + pool_cap;
    int h = core_alloc(size);
    if (h <= 0)
        return -1;
    core_pin(h);
    struct lib_list *l = core_get_data(h);
    l->count = 0;
    l->cap = cap;
    l->pool_used = 0;
    l->pool_cap = pool_cap;
    *out = l;
    return h;
}

static void list_free(int h)
{
    if (h > 0) {
        core_unpin(h);
        core_free(h);
    }
}

/* Copy a string into the pool; returns its offset or -1 if full. */
static int32_t pool_add(struct lib_list *l, const char *s, int len)
{
    if (l->pool_used + len + 1 > l->pool_cap)
        return -1;
    char *p = POOL(l) + l->pool_used;
    memcpy(p, s, len);
    p[len] = '\0';
    l->pool_used += len + 1;
    return p - POOL(l);
}

static struct lib_list *sort_list;   /* qsort comparators need the pool */

static int cmp_name(const void *a, const void *b)
{
    const struct lib_entry *x = a, *y = b;
    if ((x->flags ^ y->flags) & F_UNKNOWN)
        return (x->flags & F_UNKNOWN) ? 1 : -1;
    return name_cmp(POOL(sort_list) + x->name, POOL(sort_list) + y->name);
}

static int cmp_track(const void *a, const void *b)
{
    const struct lib_entry *x = a, *y = b;
    if (x->disc != y->disc)   return x->disc - y->disc;
    if (x->track != y->track) return x->track - y->track;
    return cmp_name(a, b);
}

/* ---- database queries -------------------------------------------------------- */

enum lib_sort { SORT_NAME, SORT_TRACK };

struct lib_query {
    int tag;                  /* what to list: an artist/album tag, or tag_title */
    int nfilters;
    int filter_tag[4];
    int32_t filter_seek[4];
    bool songs;               /* one row per song */
    enum lib_sort sort;
};

static struct tagcache_search tcs;            /* big: keep off the stack */
static char tbuf[TAG_MAXLEN + 32];
static uint32_t uniqbuf[2048];

static const char *unknown_name(int tag)
{
    switch (tag) {
        case tag_album: return "Unknown Album";
        case tag_title: return "Unknown Song";
        case tag_genre: return "Unknown Genre";
        default:        return "Unknown Artist";
    }
}

static bool query_start(const struct lib_query *q)
{
    static struct tagcache_search_clause all_songs;
    if (!tagcache_search(&tcs, q->tag))
        return false;
    for (int i = 0; i < q->nfilters; i++)
        tagcache_search_add_filter(&tcs, q->filter_tag[i], q->filter_seek[i]);
    if (q->songs) {
        /* With no filter, tagcache would return each distinct title once.
         * An always-true clause makes it return every song instead. */
        if (q->nfilters == 0) {
            memset(&all_songs, 0, sizeof all_songs);
            all_songs.tag = tag_length;
            all_songs.type = clause_gteq;
            all_songs.numeric = true;
            all_songs.numeric_data = 0;
            all_songs.source = source_constant;
            tagcache_search_add_clause(&tcs, &all_songs);
        }
    } else
        tagcache_search_set_uniqbuf(&tcs, uniqbuf, sizeof uniqbuf);
    return true;
}

static int query_count(const struct lib_query *q, int *bytes)
{
    int n = 0, b = 0;
    if (!library_ready() || !query_start(q))
        return -1;
    while (tagcache_get_next(&tcs, tbuf, sizeof tbuf)) {
        n++;
        b += tcs.result_len + 16;          /* room for "Unknown Album" etc. */
    }
    tagcache_search_finish(&tcs);
    if (bytes) *bytes = b;
    return n;
}

/* Load the rows of a query. Returns a core_alloc handle (> 0) or -1. */
static int query_load(const struct lib_query *q, struct lib_list **out)
{
    int bytes, n = query_count(q, &bytes);
    if (n < 0)
        return -1;
    struct lib_list *l;
    int h = list_alloc(n + 8, bytes + 64, &l);   /* slack in case it grew */
    if (h < 0)
        return -1;
    if (query_start(q)) {
        while (l->count < l->cap && tagcache_get_next(&tcs, tbuf, sizeof tbuf)) {
            struct lib_entry *e = &l->e[l->count];
            const char *name = tcs.result;
            e->flags = 0;
            if (!strcmp(name, UNTAGGED)) {
                name = unknown_name(q->tag);
                e->flags |= F_UNKNOWN;
            }
            e->name = pool_add(l, name, strlen(name));
            if (e->name < 0)
                break;
            e->id = q->songs ? tcs.idx_id : tcs.result_seek;
            e->path = -1;
            e->artist = e->sample = -1;
            e->disc = e->track = 0;
            if (q->sort == SORT_TRACK) {
                long d = tagcache_get_numeric(&tcs, tag_discnumber);
                long t = tagcache_get_numeric(&tcs, tag_tracknumber);
                e->disc = d > 0 ? d : 0;
                e->track = t > 0 ? t : 0;
            }
            l->count++;
        }
        tagcache_search_finish(&tcs);
    }
    sort_list = l;
    qsort(l->e, l->count, sizeof l->e[0], q->sort == SORT_TRACK ? cmp_track : cmp_name);
    *out = l;
    return h;
}

int library_count_songs(void)
{
    long t0 = current_tick;
    struct lib_query q = { .tag = tag_title, .songs = true };
    int n = query_count(&q, NULL);
    LIB_TIME("count songs", t0, n);
    return n;
}

int library_count_artists(void)
{
    long t0 = current_tick;
    struct lib_query q = { .tag = tag_virt_canonicalartist };
    int n = query_count(&q, NULL);
    LIB_TIME("count artists", t0, n);
    return n;
}

static int load_albums(struct lib_list **out);

int library_count_albums(void)       /* as many as the Albums list shows */
{
    struct lib_list *l;
    int h = load_albums(&l);
    if (h < 0)
        return -1;
    int n = l->count;
    list_free(h);
    return n;
}

/* ---- list screens ------------------------------------------------------------ */

enum view_kind { V_ARTISTS, V_ARTIST, V_GENRES, V_GENRE, V_ALBUMS, V_SONGS, V_PLAYLISTS };

struct lib_view {
    bool used;
    enum view_kind kind;
    int handle;
    struct lib_list *list;    /* pinned while the screen is open */
    int extra;                /* rows above the entries ("All Songs") */
    int32_t artist;           /* filters used to open child screens */
    int32_t genre;            /* -1: not inside a genre */
    int gen;                  /* lib_gen when loaded */
};

#define MAX_VIEWS 12
static struct lib_view views[MAX_VIEWS];

static struct lib_view *view_new(enum view_kind kind)
{
    for (int i = 0; i < MAX_VIEWS; i++)
        if (!views[i].used) {
            memset(&views[i], 0, sizeof views[i]);
            views[i].used = true;
            views[i].kind = kind;
            views[i].handle = -1;
            views[i].genre = -1;
            views[i].gen = lib_gen;
            return &views[i];
        }
    return NULL;
}

static void view_destroy(struct ui_screen *s)
{
    struct lib_view *v = s->ctx;
    if (v) {
        list_free(v->handle);
        v->used = false;
        s->ctx = NULL;
    }
}

/* Smart lists, the first rows of the Playlists screen. */
enum smart_kind { SMART_ADDED, SMART_MOST, SMART_RECENT, SMART_COUNT };
static const char *const smart_names[SMART_COUNT] =
    { "Recently Added", "Most Played", "Recently Played" };

static const char *view_label(struct ui_screen *s, int i, char *buf, size_t n)
{
    (void)buf; (void)n;
    struct lib_view *v = s->ctx;
    if (i < v->extra)
        return v->kind == V_PLAYLISTS ? smart_names[i] : "All Songs";
    return POOL(v->list) + v->list->e[i - v->extra].name;
}

static bool view_chevron(struct ui_screen *s, int i)
{
    (void)i;
    struct lib_view *v = s->ctx;
    return v->kind != V_SONGS;
}

static void open_failed(struct ui_screen *s)
{
    /* Database not ready, or not enough memory: an empty screen that says so. */
    s->list.count = 0;
    s->list.empty = library_ready() ? "Not enough memory" : library_status();
}

static void songs_hold(struct ui_screen *s, int i);
static void albums_hold(struct ui_screen *s, int i);
static void artists_hold(struct ui_screen *s, int i);
static void artist_hold(struct ui_screen *s, int i);
static void genres_hold(struct ui_screen *s, int i);
static void genre_hold(struct ui_screen *s, int i);

/* Set up s as a list screen over view v loaded with query q. */
static void view_open(struct ui_screen *s, struct lib_view *v, const char *title,
                      const struct lib_query *q, int extra,
                      void (*select)(struct ui_screen *, int),
                      void (*hold)(struct ui_screen *, int))
{
    ui_set_title(s, title);
    s->ctx = v;
    s->destroy = view_destroy;
    s->select = select;
    s->hold_select = hold;
    ui_list_init(&s->list, 0);
    s->list.label = view_label;
    s->list.chevron = view_chevron;
    if (!v) {
        open_failed(s);
        return;
    }
    v->extra = extra;
    long t0 = current_tick;
    v->handle = q ? query_load(q, &v->list) : -1;
    if (q)
        LIB_TIME(title, t0, v->handle >= 0 ? v->list->count : -1);
    if (v->handle < 0) {
        open_failed(s);
        v->list = NULL;
        v->extra = 0;
        return;
    }
    s->list.count = v->list->count + extra;
    s->list.empty = "No music";
}

/* What the next screen should show: set just before ui_push(). */
static struct {
    struct lib_query q;
    char title[UI_TITLE_MAX];
    int32_t artist;
    int32_t genre;
} next;

/* A list loaded before the database was rebuilt: its ids are out of date. */
static bool stale(struct ui_screen *s)
{
    struct lib_view *v = s->ctx;
    if (v && v->gen != lib_gen) {
        ui_message("Library updated, go back");
        return true;
    }
    if (!library_ready()) {
        ui_message(library_status());
        return true;
    }
    return false;
}

/* ---- playback ------------------------------------------------------------ */

/* Replace the play queue with the songs of a list, start at row 'start'
 * (shuffled if Shuffle is on, keeping that song first) and show Now Playing.
 * Database songs are added by file name; playlist songs not in the database
 * are added by their path if the file exists, otherwise skipped. */
/* Big lists are queued a little at a time: looking up each song's file is
 * slow on the iPod's CPU (Rockbox measures ~10 s per 2,000 songs), so the
 * first few are added at once and the rest while the music plays. */
#define QUEUE_SMALL  200   /* lists up to this size are queued whole */
#define QUEUE_FIRST   20   /* songs queued before playing starts */
#define QUEUE_LOW     10   /* top up when fewer than this are left */
#define QUEUE_TOPUP   20   /* songs added per top-up */

static struct {
    int handle;            /* core_alloc'd int32_t ids, in play order */
    int count, next;       /* songs in the source, next one to queue */
    int rot;               /* list row of the first song, or -1 if shuffled */
    int gen;               /* lib_gen when made */
    int inserted;          /* songs added by Play Next since: not part of the source */
} src = { .handle = -1 };

static void src_free(void)
{
    if (src.handle > 0)
        core_free(src.handle);
    src.handle = -1;
    src.inserted = 0;
}

/* Queue up to n more songs from the source. Returns how many were added. */
static int src_add(int n)
{
    struct playlist_insert_context ctx;
    int added = 0, max = playlist_get_current()->max_playlist_size;

    if (src.handle < 0 || src.next >= src.count || playlist_amount() >= max)
        return 0;
    if (!library_ready() || !tagcache_search(&tcs, tag_filename))
        return 0;
    if (playlist_insert_context_create(NULL, &ctx, PLAYLIST_INSERT_LAST, false, false) >= 0) {
        while (added < n && src.next < src.count && playlist_amount() < max) {
            int32_t id = ((int32_t *)core_get_data(src.handle))[src.next++];
            if (!tagcache_retrieve(&tcs, id, tag_filename, tbuf, sizeof tbuf))
                continue;
            if (playlist_insert_context_add(&ctx, tbuf) < 0)
                break;
            added++;
        }
    }
    playlist_insert_context_release(&ctx);   /* also after a failed create */
    tagcache_search_finish(&tcs);
    return added;
}

/* Called from library_poll(): keep a few songs queued ahead. */
static void src_poll(void)
{
    if (src.handle < 0)
        return;
    if (src.gen != lib_gen) {                   /* database rebuilt: ids are old */
        src_free();
        return;
    }
    if (src.next < src.count && (audio_status() & AUDIO_STATUS_PLAY) &&
        playlist_amount() - playlist_get_display_index() < QUEUE_LOW)
        src_add(QUEUE_TOPUP);
}

bool library_queue_position(int *pos, int *total)
{
    if (src.handle < 0 || src.gen != lib_gen)
        return false;
    /* Play Next puts extra songs into the queue: they count in both numbers,
     * so the position stays between 1 and the total. */
    int n = src.count + src.inserted;
    int i = playlist_get_display_index() - 1;
    if (i < 0) i = 0;
    *total = n;
    *pos = (src.rot >= 0 ? (i + src.rot) % n : (i < n ? i : n - 1)) + 1;
    return true;
}

/* Boot: bring back the queue and song that were playing when the iPod was
 * switched off, PAUSED at the saved position. Uses Rockbox's own resume data
 * (global_status.resume_* and the playlist control file, which holds file
 * paths, so the database isn't needed). Silent on any failure: nothing plays.
 * After a restart the id array of a big list is gone, so only the songs that
 * were already queued remain; src is empty, which makes src_poll() a no-op and
 * library_queue_position() fall back to the playlist's own index and amount. */
bool library_resume(void)
{
    src_free();
    if (global_status.resume_index < 0 || !file_exists(PLAYLIST_CONTROL_FILE))
        return false;
    if (playlist_resume() < 0) {
        playlist_update_resume_info(NULL);       /* unusable: don't retry every boot */
        return false;
    }

    /* find the saved song (its position may have moved: match by name crc) */
    struct playlist_info *pl = playlist_get_current();
    int amount = playlist_amount(), index = -1;
    for (int i = 0; i < amount && index < 0; i++) {
        int k = (global_status.resume_index + i) % amount;
        if (playlist_get_filename_crc32(pl, k) == global_status.resume_crc32)
            index = k;
    }
    struct playlist_track_info info;
    if (index < 0 || playlist_get_track_info(pl, index, &info) < 0 ||
        !file_exists(info.filename)) {
        playlist_update_resume_info(NULL);       /* song is gone: start clean */
        return false;
    }

    /* Start at the saved place, then pause at once. The pause is handled by
     * the audio thread as soon as playback has been set up, before the codec
     * has decoded enough for the PCM buffer to start, so nothing is heard. */
    playlist_start(index, global_status.resume_elapsed, global_status.resume_offset);
    audio_pause();
    return true;
}

static void shuffle_ids(int32_t *ids, int from, int n)
{
    for (int i = n - 1; i > from; i--) {
        int j = from + rand() % (i - from + 1);
        int32_t t = ids[i]; ids[i] = ids[j]; ids[j] = t;
    }
}

/* Replace the play queue with the songs of a list, start at row 'start'
 * (shuffled if Shuffle is on, keeping that song first) and show Now Playing.
 * Database songs are added by file name; playlist songs not in the database
 * are added by their path if the file exists, otherwise skipped. */
static void play_list(struct lib_list *l, int start, bool shuffle_all)
{
    bool shuffle = shuffle_all || global_settings.playlist_shuffle;
    bool by_path = false;
    long t0 = current_tick;

    src_free();
    for (int i = 0; i < l->count && !by_path; i++)
        by_path = l->e[i].id < 0;
    if (playlist_create(NULL, NULL) < 0) {
        ui_message("Can't start playing");
        return;
    }
    srand(current_tick);

    if (l->count > QUEUE_SMALL && !by_path) {
        /* big list: make a source in play order and queue the first few */
        src.handle = core_alloc(l->count * sizeof(int32_t));
        if (src.handle < 0) {
            ui_message("Not enough memory");
            return;
        }
        int32_t *ids = core_get_data(src.handle);
        int first = shuffle_all ? 0 : start;
        for (int i = 0; i < l->count; i++)
            ids[i] = l->e[(first + i) % l->count].id;
        if (shuffle)
            shuffle_ids(ids, shuffle_all ? 0 : 1, l->count);
        src.count = l->count;
        src.next = 0;
        src.rot = shuffle ? -1 : first;
        src.gen = lib_gen;
        int added = src_add(QUEUE_FIRST);
        LIB_TIME("play (first songs)", t0, added);
        if (added == 0) {
            src_free();
            ui_message("No songs to play");
            return;
        }
        nowplaying_set_shuffled(shuffle_all);
        playlist_start(0, 0, 0);
        ui_push(nowplaying_screen, 0);
        return;
    }

    /* small list or a playlist: queue it whole */
    struct playlist_insert_context ctx;
    int first = 0, added = 0;
    if (playlist_insert_context_create(NULL, &ctx, PLAYLIST_INSERT_LAST, false, false) < 0) {
        playlist_insert_context_release(&ctx);   /* gives back the lock */
        ui_message("Can't start playing");
        return;
    }
    bool searching = library_ready() && tagcache_search(&tcs, tag_filename);
    for (int i = 0; i < l->count; i++) {
        const struct lib_entry *e = &l->e[i];
        const char *path = NULL;
        if (e->id >= 0 && searching &&
            tagcache_retrieve(&tcs, e->id, tag_filename, tbuf, sizeof tbuf))
            path = tbuf;
        else if (e->path >= 0 && file_exists(POOL(l) + e->path))
            path = POOL(l) + e->path;
        if (!path)
            continue;
        if (i == start)
            first = added;
        if (playlist_insert_context_add(&ctx, path) < 0)
            break;
        added++;
    }
    if (searching)
        tagcache_search_finish(&tcs);
    playlist_insert_context_release(&ctx);

    LIB_TIME("play (whole list)", t0, added);
    if (added == 0) {
        ui_message("No songs to play");
        return;
    }
    if (shuffle_all)
        first = playlist_shuffle(current_tick, -1);
    else if (global_settings.playlist_shuffle)
        first = playlist_shuffle(current_tick, first);
    nowplaying_set_shuffled(shuffle_all);
    playlist_start(first, 0, 0);
    ui_push(nowplaying_screen, 0);
}

static void songs_select(struct ui_screen *s, int i)
{
    if (stale(s))
        return;
    struct lib_view *v = s->ctx;
    if (!v || !v->list || i >= v->list->count)
        return;
    const struct lib_entry *e = &v->list->e[i];
    if (e->id < 0 && (e->path < 0 || !file_exists(POOL(v->list) + e->path))) {
        ui_message("Song not found");
        return;
    }
    play_list(v->list, i, false);
}

/* ---- Play Next (hold Select) ------------------------------------------------ */

/* Insert the songs of l, in order, right after the current song. Returns how
 * many were added. The caller holds the insert context. */
static int next_add_list(struct playlist_insert_context *ctx, struct lib_list *l)
{
    int added = 0;
    bool searching = library_ready() && tagcache_search(&tcs, tag_filename);
    for (int i = 0; i < l->count; i++) {
        const struct lib_entry *e = &l->e[i];
        const char *path = NULL;
        if (e->id >= 0 && searching &&
            tagcache_retrieve(&tcs, e->id, tag_filename, tbuf, sizeof tbuf))
            path = tbuf;
        else if (e->path >= 0 && file_exists(POOL(l) + e->path))
            path = POOL(l) + e->path;
        if (!path)
            continue;
        if (playlist_insert_context_add(ctx, path) < 0)
            break;
        added++;
    }
    if (searching)
        tagcache_search_finish(&tcs);
    return added;
}

/* Play the songs of l after the current song; if nothing is playing, play
 * them instead (from the first). Songs from Play Next are not part of a big
 * list's source (src), so its later songs are still topped up after them. */
static void play_next(struct lib_list *l)
{
    if (l->count == 0) {
        ui_message("No songs to play");
        return;
    }
    long t0 = current_tick;
    if (!(audio_status() & AUDIO_STATUS_PLAY) || playlist_amount() == 0) {
        ui_message("Playing");
        play_list(l, 0, false);
        return;
    }
    struct playlist_insert_context ctx;
    int added = 0;
    if (playlist_insert_context_create(NULL, &ctx, PLAYLIST_INSERT_FIRST, false, false) >= 0)
        added = next_add_list(&ctx, l);
    playlist_insert_context_release(&ctx);      /* also after a failed create */
    LIB_TIME("play next", t0, added);
    if (added == 0) {
        ui_message("Can't add songs");
        return;
    }
    if (src.handle >= 0 && src.gen == lib_gen)
        src.inserted += added;
    ui_message("Playing Next");
}

/* A one-song list copied from row i of src. */
static int single_list(const struct lib_list *src, int i, struct lib_list **out)
{
    const struct lib_entry *e = &src->e[i];
    const char *path = e->path >= 0 ? POOL(src) + e->path : NULL;
    struct lib_list *l;
    int h = list_alloc(1, (path ? strlen(path) : 0) + 4, &l);
    if (h < 0)
        return -1;
    l->e[0] = *e;
    l->e[0].name = pool_add(l, "", 0);
    l->e[0].path = path ? pool_add(l, path, strlen(path)) : -1;
    l->count = 1;
    *out = l;
    return h;
}

static void songs_hold(struct ui_screen *s, int i)
{
    if (stale(s))
        return;
    struct lib_view *v = s->ctx;
    if (!v || !v->list || i >= v->list->count)
        return;
    const struct lib_entry *e = &v->list->e[i];
    if (e->id < 0 && (e->path < 0 || !file_exists(POOL(v->list) + e->path))) {
        ui_message("Song not found");
        return;
    }
    struct lib_list *one;
    int h = single_list(v->list, i, &one);
    if (h < 0) {
        ui_message("Not enough memory");
        return;
    }
    play_next(one);
    list_free(h);
}

/* An album's songs in track order (artist, genre < 0: any). */
static int load_album_songs(int32_t album, int32_t artist, int32_t genre, struct lib_list **out)
{
    struct lib_query q;
    memset(&q, 0, sizeof q);
    q.tag = tag_title;
    q.songs = true;
    q.sort = SORT_TRACK;
    q.filter_tag[q.nfilters] = tag_album;  q.filter_seek[q.nfilters++] = album;
    if (artist >= 0) { q.filter_tag[q.nfilters] = tag_virt_canonicalartist; q.filter_seek[q.nfilters++] = artist; }
    if (genre >= 0)  { q.filter_tag[q.nfilters] = tag_genre;                q.filter_seek[q.nfilters++] = genre; }
    return query_load(&q, out);
}

/* All of an artist's songs (within a genre if genre >= 0): album by album
 * (by name), each in track order. */
static int load_artist_songs(int32_t artist, int32_t genre, struct lib_list **out)
{
    struct lib_query sq, aq;
    memset(&sq, 0, sizeof sq);
    sq.tag = tag_title;
    sq.songs = true;
    aq.tag = tag_album; aq.songs = false; aq.sort = SORT_NAME; aq.nfilters = 0;
    sq.filter_tag[0] = aq.filter_tag[0] = tag_virt_canonicalartist;
    sq.filter_seek[0] = aq.filter_seek[0] = artist;
    sq.nfilters = aq.nfilters = 1;
    if (genre >= 0) {
        sq.filter_tag[1] = aq.filter_tag[1] = tag_genre;
        sq.filter_seek[1] = aq.filter_seek[1] = genre;
        sq.nfilters = aq.nfilters = 2;
    }
    int total = query_count(&sq, NULL);
    if (total < 0)
        return -1;
    struct lib_list *albums, *l;
    int ah = query_load(&aq, &albums);
    if (ah < 0)
        return -1;
    int h = list_alloc(total + 8, 8, &l);
    if (h < 0) {
        list_free(ah);
        return -1;
    }
    int blank = pool_add(l, "", 0);
    for (int i = 0; i < albums->count; i++) {
        struct lib_list *songs;
        int sh = load_album_songs(albums->e[i].id, artist, genre, &songs);
        if (sh < 0)
            continue;
        for (int j = 0; j < songs->count && l->count < l->cap; j++) {
            l->e[l->count] = songs->e[j];
            l->e[l->count].name = blank;
            l->count++;
        }
        list_free(sh);
    }
    list_free(ah);
    *out = l;
    return h;
}

/* All of a genre's songs: artist by artist (by name). */
static int load_genre_songs(int32_t genre, struct lib_list **out)
{
    struct lib_query sq, aq;
    memset(&sq, 0, sizeof sq);
    sq.tag = tag_title; sq.songs = true;
    sq.nfilters = 1; sq.filter_tag[0] = tag_genre; sq.filter_seek[0] = genre;
    memset(&aq, 0, sizeof aq);
    aq.tag = tag_virt_canonicalartist; aq.sort = SORT_NAME;
    aq.nfilters = 1; aq.filter_tag[0] = tag_genre; aq.filter_seek[0] = genre;
    int total = query_count(&sq, NULL);
    if (total < 0)
        return -1;
    struct lib_list *artists, *l;
    int ah = query_load(&aq, &artists);
    if (ah < 0)
        return -1;
    int h = list_alloc(total + 8, 8, &l);
    if (h < 0) {
        list_free(ah);
        return -1;
    }
    for (int i = 0; i < artists->count; i++) {
        struct lib_list *songs;
        int sh = load_artist_songs(artists->e[i].id, genre, &songs);
        if (sh < 0)
            continue;
        for (int j = 0; j < songs->count && l->count < l->cap; j++) {
            l->e[l->count] = songs->e[j];
            l->count++;
        }
        list_free(sh);
    }
    list_free(ah);
    *out = l;
    return h;
}

/* Play Next for the songs of an album (album >= 0), an artist (album < 0,
 * artist >= 0) or a whole genre (both < 0). genre >= 0 limits to that genre. */
static void play_next_album(int32_t album, int32_t artist, int32_t genre)
{
    struct lib_list *l;
    int h;
    if (album >= 0)       h = load_album_songs(album, artist, genre, &l);
    else if (artist >= 0) h = load_artist_songs(artist, genre, &l);
    else                  h = load_genre_songs(genre, &l);
    if (h < 0) {
        ui_message("Not enough memory");
        return;
    }
    play_next(l);
    list_free(h);
}

void library_shuffle_songs(void)
{
    if (!library_ready()) {
        ui_message(library_status());
        return;
    }
    struct lib_query q;
    memset(&q, 0, sizeof q);
    q.tag = tag_title;
    q.songs = true;
    struct lib_list *l;
    int h = query_load(&q, &l);
    if (h < 0) {
        ui_message("Can't start playing");
        return;
    }
    if (l->count == 0)
        ui_message("No music");
    else
        play_list(l, 0, true);
    list_free(h);
}

static void songs_init(struct ui_screen *s, int arg)
{
    (void)arg;
    view_open(s, view_new(V_SONGS), next.title, &next.q, 0, songs_select, songs_hold);
}

static void push_songs(const char *title, int nfilters, int t0, int32_t s0,
                       int t1, int32_t s1, int32_t genre, enum lib_sort sort)
{
    memset(&next.q, 0, sizeof next.q);
    next.q.tag = tag_title;
    next.q.songs = true;
    next.q.sort = sort;
    next.q.nfilters = nfilters;
    next.q.filter_tag[0] = t0; next.q.filter_seek[0] = s0;
    next.q.filter_tag[1] = t1; next.q.filter_seek[1] = s1;
    if (genre >= 0) {
        next.q.filter_tag[nfilters] = tag_genre;
        next.q.filter_seek[nfilters] = genre;
        next.q.nfilters++;
    }
    strlcpy(next.title, title, sizeof next.title);
    ui_push(songs_init, 0);
}

static const char *entry_name(struct lib_view *v, int i)
{
    return POOL(v->list) + v->list->e[i].name;
}

/* Artist > (All Songs | album); inside a genre when v->genre >= 0 */
static void artist_select(struct ui_screen *s, int i)
{
    if (stale(s))
        return;
    struct lib_view *v = s->ctx;
    if (i < v->extra)
        push_songs(s->title, 1, tag_virt_canonicalartist, v->artist, 0, 0, v->genre, SORT_NAME);
    else {
        struct lib_entry *e = &v->list->e[i - v->extra];
        push_songs(entry_name(v, i - v->extra), 2, tag_virt_canonicalartist, v->artist,
                   tag_album, e->id, v->genre, SORT_TRACK);
    }
}

static void artist_hold(struct ui_screen *s, int i)
{
    if (stale(s))
        return;
    struct lib_view *v = s->ctx;
    if (i < v->extra)
        play_next_album(-1, v->artist, v->genre);        /* All Songs */
    else
        play_next_album(v->list->e[i - v->extra].id, v->artist, v->genre);
}

static void artist_init(struct ui_screen *s, int arg)
{
    (void)arg;
    struct lib_query q;
    memset(&q, 0, sizeof q);
    q.tag = tag_album;
    q.sort = SORT_NAME;
    q.nfilters = 1;
    q.filter_tag[0] = tag_virt_canonicalartist;
    q.filter_seek[0] = next.artist;
    if (next.genre >= 0) {
        q.nfilters = 2;
        q.filter_tag[1] = tag_genre;
        q.filter_seek[1] = next.genre;
    }
    struct lib_view *v = view_new(V_ARTIST);
    if (v) { v->artist = next.artist; v->genre = next.genre; }
    view_open(s, v, next.title, &q, 1, artist_select, artist_hold);
}

static void artists_select(struct ui_screen *s, int i)
{
    if (stale(s))
        return;
    struct lib_view *v = s->ctx;
    next.artist = v->list->e[i].id;
    next.genre = -1;
    strlcpy(next.title, entry_name(v, i), sizeof next.title);
    ui_push(artist_init, 0);
}

static void artists_hold(struct ui_screen *s, int i)
{
    if (stale(s))
        return;
    struct lib_view *v = s->ctx;
    play_next_album(-1, v->list->e[i].id, -1);
}

void library_artists(struct ui_screen *s, int arg)
{
    (void)arg;
    struct lib_query q = { .tag = tag_virt_canonicalartist, .sort = SORT_NAME };
    view_open(s, view_new(V_ARTISTS), "Artists", &q, 0, artists_select, artists_hold);
}

/* Genres > Genre > (All Songs | artist) > (All Songs | album) > Songs */
static void genre_select(struct ui_screen *s, int i)
{
    if (stale(s))
        return;
    struct lib_view *v = s->ctx;
    if (i < v->extra) {                                   /* All Songs */
        push_songs(s->title, 1, tag_genre, v->genre, 0, 0, -1, SORT_NAME);
        return;
    }
    next.artist = v->list->e[i - v->extra].id;
    next.genre = v->genre;
    strlcpy(next.title, entry_name(v, i - v->extra), sizeof next.title);
    ui_push(artist_init, 0);
}

static void genre_hold(struct ui_screen *s, int i)
{
    if (stale(s))
        return;
    struct lib_view *v = s->ctx;
    if (i < v->extra)
        play_next_album(-1, -1, v->genre);
    else
        play_next_album(-1, v->list->e[i - v->extra].id, v->genre);
}

static void genre_init(struct ui_screen *s, int arg)
{
    (void)arg;
    struct lib_query q;
    memset(&q, 0, sizeof q);
    q.tag = tag_virt_canonicalartist;
    q.sort = SORT_NAME;
    q.nfilters = 1;
    q.filter_tag[0] = tag_genre;
    q.filter_seek[0] = next.genre;
    struct lib_view *v = view_new(V_GENRE);
    if (v) v->genre = next.genre;
    view_open(s, v, next.title, &q, 1, genre_select, genre_hold);
}

static void genres_select(struct ui_screen *s, int i)
{
    if (stale(s))
        return;
    struct lib_view *v = s->ctx;
    next.genre = v->list->e[i].id;
    strlcpy(next.title, entry_name(v, i), sizeof next.title);
    ui_push(genre_init, 0);
}

static void genres_hold(struct ui_screen *s, int i)
{
    if (stale(s))
        return;
    struct lib_view *v = s->ctx;
    play_next_album(-1, -1, v->list->e[i].id);
}

void library_genres(struct ui_screen *s, int arg)
{
    (void)arg;
    struct lib_query q = { .tag = tag_genre, .sort = SORT_NAME };
    view_open(s, view_new(V_GENRES), "Genres", &q, 0, genres_select, genres_hold);
}

/* All albums, one row per album + album artist, so two "Greatest Hits" by
 * different artists stay apart (shown as "Greatest Hits (Artist)").
 * Walks every song once; rows are made when the album or artist changes. */
static int cmp_album(const void *a, const void *b)
{
    const struct lib_entry *x = a, *y = b;
    int c = cmp_name(a, b);
    if (c) return c;
    return x->artist < y->artist ? -1 : x->artist > y->artist;
}

static int load_albums(struct lib_list **out)
{
    /* Songs come one per song only for non-unique tags such as the title;
     * each song's album and album artist are read from its index entry. */
    static char abuf[TAG_MAXLEN + 32];
    struct lib_query q = { .tag = tag_title, .songs = true };
    int n = 0, bytes = 0;
    long last_album = -2, last_artist = -2;

    if (!library_ready() || !query_start(&q))
        return -1;
    while (tagcache_get_next(&tcs, tbuf, sizeof tbuf)) {
        long al = tagcache_get_tag_seek(&tcs, tag_album);
        long ar = tagcache_get_tag_seek(&tcs, tag_virt_canonicalartist);
        if (al != last_album || ar != last_artist) {
            n++;
            if (tagcache_retrieve(&tcs, tcs.idx_id, tag_album, abuf, sizeof abuf))
                bytes += strlen(abuf);
            bytes += 16;                         /* "Unknown Album" etc. */
            last_album = al;
            last_artist = ar;
        }
    }
    tagcache_search_finish(&tcs);

    struct lib_list *l;
    int h = list_alloc(n + 8, bytes + 2048, &l);    /* room for artist names */
    if (h < 0)
        return -1;
    last_album = last_artist = -2;
    if (query_start(&q)) {
        while (l->count < l->cap && tagcache_get_next(&tcs, tbuf, sizeof tbuf)) {
            long al = tagcache_get_tag_seek(&tcs, tag_album);
            long ar = tagcache_get_tag_seek(&tcs, tag_virt_canonicalartist);
            if (al == last_album && ar == last_artist)
                continue;
            last_album = al;
            last_artist = ar;
            if (!tagcache_retrieve(&tcs, tcs.idx_id, tag_album, abuf, sizeof abuf))
                continue;
            struct lib_entry *e = &l->e[l->count];
            const char *name = abuf;
            e->flags = 0;
            if (!strcmp(name, UNTAGGED)) {
                name = unknown_name(tag_album);
                e->flags |= F_UNKNOWN;
            }
            e->name = pool_add(l, name, strlen(name));
            if (e->name < 0)
                break;
            e->id = al;
            e->artist = ar;
            e->sample = tcs.idx_id;
            e->path = -1;
            e->disc = e->track = 0;
            l->count++;
        }
        tagcache_search_finish(&tcs);
    }

    /* sort, then drop repeats of the same album + artist */
    sort_list = l;
    qsort(l->e, l->count, sizeof l->e[0], cmp_album);
    int m = 0;
    for (int i = 0; i < l->count; i++)
        if (m == 0 || l->e[i].id != l->e[m - 1].id || l->e[i].artist != l->e[m - 1].artist)
            l->e[m++] = l->e[i];
    l->count = m;

    /* same name, different artists: add the artist to the name */
    if (tagcache_search(&tcs, tag_title)) {
        for (int i = 0; i < l->count; i++) {
            bool dup = (i > 0 && l->e[i].id == l->e[i - 1].id) ||
                       (i + 1 < l->count && l->e[i].id == l->e[i + 1].id);
            if (!dup || !tagcache_retrieve(&tcs, l->e[i].sample,
                                           tag_virt_canonicalartist, tbuf, sizeof tbuf))
                continue;
            char label[TAG_MAXLEN + 32];
            const char *artist = strcmp(tbuf, UNTAGGED) ? tbuf : "Unknown Artist";
            const char *album = POOL(l) + l->e[i].name;
            size_t al = strlen(album), arl = strlen(artist);
            if (al + arl + 4 > sizeof label)
                continue;
            memcpy(label, album, al);
            memcpy(label + al, " (", 2);
            memcpy(label + al + 2, artist, arl);
            strcpy(label + al + 2 + arl, ")");
            int off = pool_add(l, label, strlen(label));
            if (off >= 0)
                l->e[i].name = off;
        }
        tagcache_search_finish(&tcs);
    }
    *out = l;
    return h;
}

static void albums_select(struct ui_screen *s, int i)
{
    if (stale(s))
        return;
    struct lib_view *v = s->ctx;
    const struct lib_entry *e = &v->list->e[i];
    if (e->artist >= 0)
        push_songs(entry_name(v, i), 2, tag_album, e->id,
                   tag_virt_canonicalartist, e->artist, -1, SORT_TRACK);
    else
        push_songs(entry_name(v, i), 1, tag_album, e->id, 0, 0, -1, SORT_TRACK);
}

static void albums_hold(struct ui_screen *s, int i)
{
    if (stale(s))
        return;
    struct lib_view *v = s->ctx;
    const struct lib_entry *e = &v->list->e[i];
    play_next_album(e->id, e->artist, -1);
}

void library_albums(struct ui_screen *s, int arg)
{
    (void)arg;
    struct lib_view *v = view_new(V_ALBUMS);
    view_open(s, v, "Albums", NULL, 0, albums_select, albums_hold);   /* sets up the screen */
    if (!v)
        return;
    long t0 = current_tick;
    v->handle = load_albums(&v->list);
    LIB_TIME("Albums", t0, v->handle >= 0 ? v->list->count : -1);
    if (v->handle < 0) {
        v->list = NULL;
        return;                       /* open_failed() already set the text */
    }
    s->list.count = v->list->count;
    s->list.empty = "No music";
}

void library_all_songs(struct ui_screen *s, int arg)
{
    (void)arg;
    struct lib_query q = { .tag = tag_title, .songs = true, .sort = SORT_NAME };
    view_open(s, view_new(V_SONGS), "Songs", &q, 0, songs_select, songs_hold);
}

/* ---- playlists (.m3u / .m3u8 files) --------------------------------------------- */

static const char *playlist_dirs[2];

static int find_playlist_dirs(void)
{
    int n = 0;
    playlist_dirs[n++] = "/Playlists";
    const char *cat = global_settings.playlist_catalog_dir[0]
                    ? (const char *)global_settings.playlist_catalog_dir
                    : PLAYLIST_CATALOG_DEFAULT_DIR;
    if (strcasecmp(cat, "/Playlists") && strcasecmp(cat, "/Playlists/"))
        playlist_dirs[n++] = cat;
    return n;
}

static bool is_playlist_file(const char *name)
{
    const char *dot = strrchr(name, '.');
    return dot && (!strcasecmp(dot, ".m3u") || !strcasecmp(dot, ".m3u8"));
}

/* Walk the playlist folders; fill l if given, else just count. */
static int scan_playlists(struct lib_list *l, int *bytes)
{
    int n = 0, b = 0, ndirs = find_playlist_dirs();
    for (int d = 0; d < ndirs; d++) {
        DIR *dir = opendir(playlist_dirs[d]);
        if (!dir)
            continue;
        struct dirent *ent;
        while ((ent = readdir(dir))) {
            struct dirinfo info = dir_get_info(dir, ent);
            if ((info.attribute & ATTR_DIRECTORY) || ent->d_name[0] == '.' ||
                !is_playlist_file(ent->d_name))
                continue;
            int name_len = strrchr(ent->d_name, '.') - ent->d_name;
            char path[MAX_PATH];
            size_t dl = strlen(playlist_dirs[d]);
            if (dl + 1 + strlen(ent->d_name) >= sizeof path)
                continue;                              /* name too long */
            memcpy(path, playlist_dirs[d], dl);
            path[dl] = '/';
            strcpy(path + dl + 1, ent->d_name);
            n++;
            b += name_len + 1 + strlen(path) + 1;
            if (l && l->count < l->cap) {
                struct lib_entry *e = &l->e[l->count];
                e->name = pool_add(l, ent->d_name, name_len);
                e->path = pool_add(l, path, strlen(path));
                if (e->name < 0 || e->path < 0)
                    break;
                e->id = -1;
                e->flags = 0;
                e->artist = e->sample = -1;
                e->disc = e->track = 0;
                l->count++;
            }
        }
        closedir(dir);
    }
    if (bytes) *bytes = b;
    return n;
}

static uint32_t path_hash(const char *s)
{
    uint32_t h = 2166136261u;                  /* FNV-1a, case-insensitive */
    for (; *s; s++) {
        unsigned char c = *s;
        if (c >= 'A' && c <= 'Z') c += 32;
        h = (h ^ c) * 16777619u;
    }
    return h;
}

/* Collapse "//", "/./" and "/dir/../" in an absolute path, in place. */
static void normalise_path(char *path)
{
    char *out = path, *p = path;
    while (*p) {
        while (*p == '/') p++;                     /* one slash per part */
        if (!*p) break;
        char *end = p;
        while (*end && *end != '/') end++;
        int len = end - p;
        if (len == 1 && p[0] == '.') {
            /* skip "." */
        } else if (len == 2 && p[0] == '.' && p[1] == '.') {
            while (out > path && *--out != '/')    /* drop the last part */
                ;
        } else {
            *out++ = '/';
            memmove(out, p, len);
            out += len;
        }
        p = end;
    }
    if (out == path)
        *out++ = '/';
    *out = '\0';
}

/* Turn one m3u line into an absolute path. Returns false for comments. */
static bool playlist_line(char *line, const char *m3u_path, char *out, size_t n)
{
    char *p = line;
    if (!strncmp(p, "\xef\xbb\xbf", 3)) p += 3;          /* UTF-8 BOM */
    while (*p == ' ' || *p == '\t') p++;
    char *end = p + strlen(p);
    while (end > p && (end[-1] == '\r' || end[-1] == '\n' || end[-1] == ' '))
        *--end = '\0';
    if (!*p || *p == '#')
        return false;
    for (char *c = p; *c; c++)
        if (*c == '\\') *c = '/';                          /* Windows paths */
    if (p[1] == ':' && p[2] == '/') p += 2;                /* "C:/..." */
    /* Rockbox's own playlists name the drive: "/<HDD0>/Music/...". The
     * iPod has one drive, so drop a "/<...>" first part. */
    if (p[0] == '/' && p[1] == '<') {
        char *close = strchr(p, '>');
        if (close && close[1] == '/')
            p = close + 1;
    }
    if (*p == '/')
        strlcpy(out, p, n);
    else {                                                 /* relative to the .m3u */
        const char *slash = strrchr(m3u_path, '/');
        int dirlen = slash ? slash - m3u_path : 0;
        if ((size_t)dirlen + 1 + strlen(p) >= n)
            return false;                                  /* path too long */
        memcpy(out, m3u_path, dirlen);
        out[dirlen] = '/';
        strcpy(out + dirlen + 1, p);
    }
    normalise_path(out);
    return true;
}

static int load_playlist(const char *m3u_path, struct lib_list **out)
{
    char line[MAX_PATH + 32], path[MAX_PATH];
    int n = 0, bytes = 0;

    /* 1. count the songs and the bytes their paths need */
    int fd = open(m3u_path, O_RDONLY);
    if (fd < 0)
        return -1;
    while (read_line(fd, line, sizeof line) > 0)
        if (playlist_line(line, m3u_path, path, sizeof path)) {
            n++;
            bytes += strlen(path) + 1;
        }

    /* Titles are nearly always shorter than the full path, so twice the path
     * bytes is enough for both; if not, the rest fall back to file names. */
    struct lib_list *l;
    int h = list_alloc(n, bytes * 2 + n * 8 + 64, &l);
    if (h < 0) {
        close(fd);
        return -1;
    }

    /* 2. store the paths; keep each path's hash in id for matching */
    lseek(fd, 0, SEEK_SET);
    while (l->count < l->cap && read_line(fd, line, sizeof line) > 0) {
        if (!playlist_line(line, m3u_path, path, sizeof path))
            continue;
        struct lib_entry *e = &l->e[l->count];
        e->path = pool_add(l, path, strlen(path));
        if (e->path < 0)
            break;
        e->id = (int32_t)path_hash(path);
        e->flags = F_UNKNOWN;                 /* "not found in the database yet" */
        e->name = -1;
        e->artist = e->sample = -1;
        e->disc = e->track = 0;
        l->count++;
    }
    close(fd);

    /* 3. one pass over every file name in the database to find the songs */
    if (library_ready() && tagcache_search(&tcs, tag_filename)) {
        while (tagcache_get_next(&tcs, tbuf, sizeof tbuf)) {
            uint32_t hh = path_hash(tcs.result);
            for (int i = 0; i < l->count; i++) {
                struct lib_entry *e = &l->e[i];
                if ((e->flags & F_UNKNOWN) && (uint32_t)e->id == hh &&
                    !strcasecmp(POOL(l) + e->path, tcs.result)) {
                    e->id = tcs.idx_id;
                    e->flags = 0;
                }
            }
        }
        tagcache_search_finish(&tcs);
    }

    /* 4. titles from the database; file names for anything not found */
    bool searching = library_ready() && tagcache_search(&tcs, tag_title);
    for (int i = 0; i < l->count; i++) {
        struct lib_entry *e = &l->e[i];
        const char *title = NULL;
        int len = 0;
        if (!(e->flags & F_UNKNOWN) && searching &&
            tagcache_retrieve(&tcs, e->id, tag_title, tbuf, sizeof tbuf) &&
            strcmp(tbuf, UNTAGGED)) {
            title = tbuf;
            len = strlen(tbuf);
        }
        if (!title) {                         /* "Music/A/01 Song.flac" -> "01 Song" */
            if (e->flags & F_UNKNOWN)
                e->id = -1;
            const char *p = POOL(l) + e->path;
            const char *slash = strrchr(p, '/');
            title = slash ? slash + 1 : p;
            const char *dot = strrchr(title, '.');
            len = dot ? dot - title : (int)strlen(title);
        }
        e->name = pool_add(l, title, len);
        if (e->name < 0)
            e->name = e->path;                /* out of room: show the path */
    }
    if (searching)
        tagcache_search_finish(&tcs);

    *out = l;
    return h;
}

static char next_playlist_path[MAX_PATH];

static void playlist_songs_init(struct ui_screen *s, int arg)
{
    (void)arg;
    struct lib_view *v = view_new(V_SONGS);
    ui_set_title(s, next.title);
    s->ctx = v;
    s->destroy = view_destroy;
    s->select = songs_select;
    s->hold_select = songs_hold;
    ui_list_init(&s->list, 0);
    s->list.label = view_label;
    s->list.chevron = view_chevron;
    if (!v) {
        open_failed(s);
        return;
    }
    v->handle = load_playlist(next_playlist_path, &v->list);
    if (v->handle < 0) {
        v->list = NULL;
        s->list.empty = "Can't open playlist";
        return;
    }
    s->list.count = v->list->count;
    s->list.empty = "Empty playlist";
}

/* ---- smart lists (Recently Added, Most Played, Recently Played) ---------------- */

#define SMART_MAX 100

struct smart_item {
    uint32_t k1, k2;          /* sort keys, highest first: k1, then k2 */
    int32_t id;
};
static struct smart_item smart_top[SMART_MAX];   /* the best so far, best first */

static bool smart_better(uint32_t k1, uint32_t k2, const struct smart_item *b)
{
    return k1 > b->k1 || (k1 == b->k1 && k2 > b->k2);
}

static uint32_t smart_num(int tag)
{
    long v = tagcache_get_numeric(&tcs, tag);
    return v < 0 ? 0 : (uint32_t)v;
}

/* One pass over every song keeps the best SMART_MAX in smart_top (an
 * insertion into a sorted array of 100: no sort of the whole library).
 *   Recently Added:  newest commit of the database first, then newest file
 *                    date. A song found when the library was first built has
 *                    commit 0; one found by a later update (after USB) has a
 *                    higher commit, so those come first. The file date breaks
 *                    ties, and orders the first build.
 *   Most Played:     play count, then most recently played.
 *   Recently Played: last played (a counter that rises with every play). */
static int load_smart(int kind, struct lib_list **out)
{
    struct lib_query q = { .tag = tag_title, .songs = true };
    int n = 0;

    if (!library_ready() || !query_start(&q))
        return -1;
    while (tagcache_get_next(&tcs, tbuf, sizeof tbuf)) {
        uint32_t k1, k2 = 0;
        if (kind == SMART_ADDED) {
            k1 = smart_num(tag_commitid);
            k2 = smart_num(tag_mtime);
        } else if (kind == SMART_MOST) {
            k1 = smart_num(tag_playcount);
            if (k1 == 0)
                continue;
            k2 = smart_num(tag_lastplayed);
        } else {
            /* The very first play gets lastplayed 0, so "played" is the count. */
            if (smart_num(tag_playcount) == 0)
                continue;
            k1 = smart_num(tag_lastplayed);
        }
        int pos;
        if (n < SMART_MAX)
            pos = n++;
        else if (smart_better(k1, k2, &smart_top[SMART_MAX - 1]))
            pos = SMART_MAX - 1;                 /* replaces the worst */
        else
            continue;
        while (pos > 0 && smart_better(k1, k2, &smart_top[pos - 1])) {
            smart_top[pos] = smart_top[pos - 1];
            pos--;
        }
        smart_top[pos].k1 = k1;
        smart_top[pos].k2 = k2;
        smart_top[pos].id = tcs.idx_id;
    }
    tagcache_search_finish(&tcs);

    /* titles of the winners: first the bytes they need, then the rows */
    int bytes = 0;
    if (!tagcache_search(&tcs, tag_title))
        return -1;
    for (int i = 0; i < n; i++)
        bytes += tagcache_retrieve(&tcs, smart_top[i].id, tag_title, tbuf, sizeof tbuf)
                 ? strlen(tbuf) + 16 : 0;
    struct lib_list *l;
    int h = list_alloc(n + 1, bytes + 64, &l);
    if (h < 0) {
        tagcache_search_finish(&tcs);
        return -1;
    }
    for (int i = 0; i < n && l->count < l->cap; i++) {
        if (!tagcache_retrieve(&tcs, smart_top[i].id, tag_title, tbuf, sizeof tbuf))
            continue;
        struct lib_entry *e = &l->e[l->count];
        const char *name = tbuf;
        e->flags = 0;
        if (!strcmp(name, UNTAGGED)) {
            name = unknown_name(tag_title);
            e->flags |= F_UNKNOWN;
        }
        e->name = pool_add(l, name, strlen(name));
        if (e->name < 0)
            break;
        e->id = smart_top[i].id;
        e->path = -1;
        e->artist = e->sample = -1;
        e->disc = e->track = 0;
        l->count++;
    }
    tagcache_search_finish(&tcs);
    *out = l;
    return h;
}

/* Opened afresh on every visit, so play counts are always current. */
static void smart_init(struct ui_screen *s, int arg)
{
    struct lib_view *v = view_new(V_SONGS);
    ui_set_title(s, smart_names[arg]);
    s->ctx = v;
    s->destroy = view_destroy;
    s->select = songs_select;
    s->hold_select = songs_hold;
    ui_list_init(&s->list, 0);
    s->list.label = view_label;
    s->list.chevron = view_chevron;
    if (!v) {
        open_failed(s);
        return;
    }
    long t0 = current_tick;
    v->handle = load_smart(arg, &v->list);
    LIB_TIME(smart_names[arg], t0, v->handle >= 0 ? v->list->count : -1);
    if (v->handle < 0) {
        v->list = NULL;
        open_failed(s);
        return;
    }
    s->list.count = v->list->count;
    s->list.empty = arg == SMART_ADDED ? "No music" : "No songs played yet";
}

static void playlists_select(struct ui_screen *s, int i)
{
    struct lib_view *v = s->ctx;
    if (i < v->extra) {                          /* a smart list */
        if (!library_ready())
            ui_message(library_status());
        else
            ui_push(smart_init, i);
        return;
    }
    i -= v->extra;
    strlcpy(next.title, entry_name(v, i), sizeof next.title);
    strlcpy(next_playlist_path, POOL(v->list) + v->list->e[i].path, sizeof next_playlist_path);
    ui_push(playlist_songs_init, 0);
}

void library_playlists(struct ui_screen *s, int arg)
{
    (void)arg;
    struct lib_view *v = view_new(V_PLAYLISTS);
    ui_set_title(s, "Playlists");
    s->ctx = v;
    s->destroy = view_destroy;
    s->select = playlists_select;
    ui_list_init(&s->list, 0);
    s->list.label = view_label;
    s->list.chevron = view_chevron;
    s->list.empty = "No playlists";
    if (!v)
        return;
    v->extra = SMART_COUNT;                      /* the smart lists come first */
    s->list.count = SMART_COUNT;
    int bytes, n = scan_playlists(NULL, &bytes);
    if (n <= 0)
        return;
    v->handle = list_alloc(n, bytes + 64, &v->list);
    if (v->handle < 0) {
        v->list = NULL;
        return;
    }
    scan_playlists(v->list, NULL);
    sort_list = v->list;
    qsort(v->list->e, v->list->count, sizeof v->list->e[0], cmp_name);
    s->list.count = v->list->count + SMART_COUNT;
}
