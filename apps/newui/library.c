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

static int lib_gen = 1;        /* changes whenever the database is rebuilt */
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
    int filter_tag[2];
    int32_t filter_seek[2];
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
    struct lib_query q = { .tag = tag_title, .songs = true };
    return query_count(&q, NULL);
}

int library_count_artists(void)
{
    struct lib_query q = { .tag = tag_virt_canonicalartist };
    return query_count(&q, NULL);
}

int library_count_albums(void)
{
    struct lib_query q = { .tag = tag_album };
    return query_count(&q, NULL);
}

/* ---- list screens ------------------------------------------------------------ */

enum view_kind { V_ARTISTS, V_ARTIST, V_ALBUMS, V_SONGS, V_PLAYLISTS };

struct lib_view {
    bool used;
    enum view_kind kind;
    int handle;
    struct lib_list *list;    /* pinned while the screen is open */
    int extra;                /* rows above the entries ("All Songs") */
    int32_t artist;           /* filters used to open child screens */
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

static const char *view_label(struct ui_screen *s, int i, char *buf, size_t n)
{
    (void)buf; (void)n;
    struct lib_view *v = s->ctx;
    if (i < v->extra)
        return "All Songs";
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

/* Set up s as a list screen over view v loaded with query q. */
static void view_open(struct ui_screen *s, struct lib_view *v, const char *title,
                      const struct lib_query *q, int extra,
                      void (*select)(struct ui_screen *, int))
{
    ui_set_title(s, title);
    s->ctx = v;
    s->destroy = view_destroy;
    s->select = select;
    ui_list_init(&s->list, 0);
    s->list.label = view_label;
    s->list.chevron = view_chevron;
    if (!v) {
        open_failed(s);
        return;
    }
    v->extra = extra;
    v->handle = q ? query_load(q, &v->list) : -1;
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
static void play_list(struct lib_list *l, int start, bool shuffle_all)
{
    struct playlist_insert_context ctx;
    int first = 0, added = 0;

    if (playlist_create(NULL, NULL) < 0) {
        ui_message("Can't start playing");
        return;
    }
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
    view_open(s, view_new(V_SONGS), next.title, &next.q, 0, songs_select);
}

static void push_songs(const char *title, int nfilters, int t0, int32_t s0,
                       int t1, int32_t s1, enum lib_sort sort)
{
    memset(&next.q, 0, sizeof next.q);
    next.q.tag = tag_title;
    next.q.songs = true;
    next.q.sort = sort;
    next.q.nfilters = nfilters;
    next.q.filter_tag[0] = t0; next.q.filter_seek[0] = s0;
    next.q.filter_tag[1] = t1; next.q.filter_seek[1] = s1;
    strlcpy(next.title, title, sizeof next.title);
    ui_push(songs_init, 0);
}

static const char *entry_name(struct lib_view *v, int i)
{
    return POOL(v->list) + v->list->e[i].name;
}

/* Artist > (All Songs | album) */
static void artist_select(struct ui_screen *s, int i)
{
    if (stale(s))
        return;
    struct lib_view *v = s->ctx;
    if (i < v->extra)
        push_songs(s->title, 1, tag_virt_canonicalartist, v->artist, 0, 0, SORT_NAME);
    else {
        struct lib_entry *e = &v->list->e[i - v->extra];
        push_songs(entry_name(v, i - v->extra), 2, tag_virt_canonicalartist, v->artist,
                   tag_album, e->id, SORT_TRACK);
    }
}

static void artist_init(struct ui_screen *s, int arg)
{
    (void)arg;
    struct lib_query q = { .tag = tag_album, .nfilters = 1,
                           .filter_tag = { tag_virt_canonicalartist },
                           .filter_seek = { next.artist }, .sort = SORT_NAME };
    struct lib_view *v = view_new(V_ARTIST);
    if (v) v->artist = next.artist;
    view_open(s, v, next.title, &q, 1, artist_select);
}

static void artists_select(struct ui_screen *s, int i)
{
    if (stale(s))
        return;
    struct lib_view *v = s->ctx;
    next.artist = v->list->e[i].id;
    strlcpy(next.title, entry_name(v, i), sizeof next.title);
    ui_push(artist_init, 0);
}

void library_artists(struct ui_screen *s, int arg)
{
    (void)arg;
    struct lib_query q = { .tag = tag_virt_canonicalartist, .sort = SORT_NAME };
    view_open(s, view_new(V_ARTISTS), "Artists", &q, 0, artists_select);
}

static void albums_select(struct ui_screen *s, int i)
{
    if (stale(s))
        return;
    struct lib_view *v = s->ctx;
    push_songs(entry_name(v, i), 1, tag_album, v->list->e[i].id, 0, 0, SORT_TRACK);
}

void library_albums(struct ui_screen *s, int arg)
{
    (void)arg;
    struct lib_query q = { .tag = tag_album, .sort = SORT_NAME };
    view_open(s, view_new(V_ALBUMS), "Albums", &q, 0, albums_select);
}

void library_all_songs(struct ui_screen *s, int arg)
{
    (void)arg;
    struct lib_query q = { .tag = tag_title, .songs = true, .sort = SORT_NAME };
    view_open(s, view_new(V_SONGS), "Songs", &q, 0, songs_select);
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

static void playlists_select(struct ui_screen *s, int i)
{
    struct lib_view *v = s->ctx;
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
    int bytes, n = scan_playlists(NULL, &bytes);
    if (n <= 0)
        return;
    v->handle = list_alloc(n, bytes + 64, &v->list);
    if (v->handle < 0) {
        v->list = NULL;
        s->list.empty = "Not enough memory";
        return;
    }
    scan_playlists(v->list, NULL);
    sort_list = v->list;
    qsort(v->list->e, v->list->count, sizeof v->list->e[0], cmp_name);
    s->list.count = v->list->count;
}
