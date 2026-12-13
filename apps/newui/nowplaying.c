/* newui Now Playing (matches drawNP() in design/mockups.html).
 *
 *   wheel   volume (a volume bar replaces the progress bar for 1.5 s)
 *   Select  scrub mode: the wheel moves through the song, 3 s per click;
 *           Select again, or 3 s without input, ends it
 *   hold Select  lyrics view (if a .lrc file sits next to the song); again to leave
 *   Left / Right  previous / next (handled for every screen in newui.c)
 *   Menu    back
 */
#include <stdio.h>
#include <string.h>
#include "string-extra.h"
#include "config.h"
#include "kernel.h"
#include "audio.h"
#include "playback.h"
#include "playlist.h"
#include "settings.h"
#include "sound.h"
#include "misc.h"
#include "button.h"
#include "metadata.h"
#include "gfx.h"
#include "ui.h"
#include "nowplaying.h"
#include "library.h"
#include "lyrics.h"
#include "lcd.h"
#ifdef HAVE_ALBUMART
#include "buffering.h"
#endif

#define L        UI_MARGIN
#define R        (UI_W - UI_MARGIN)
#define CW       (R - L)
#define VOL_TICKS   (HZ * 15 / 10)
#define SCRUB_TICKS (3 * HZ)
#define SEEK_DELAY  (HZ * 3 / 10)    /* seek once the wheel rests this long */

enum np_mode { NP_NORMAL, NP_VOLUME, NP_SCRUB };

static struct {
    enum np_mode mode;
    long mode_until;
    long scrub_ms;           /* scrub position while scrubbing */
    bool seek_pending;
    long last_scrub;
    long track_tick;         /* when the current song appeared (title scroll) */
    unsigned long track_crc; /* to notice a new song */
    bool shuffled;           /* started with Shuffle Songs */
    bool marquee;            /* some line is too long: keep redrawing */
    bool lyrics_view;        /* showing lyrics instead of the song details */
    int  ly_idx;             /* current lyric line (to restart its scrolling) */
    long ly_tick;
    long drawn_at;           /* last np_draw(), for the redraw cadence */
    int  art_slot;           /* albumart slot, -1 = none */
} np = { .art_slot = -1 };

#define ART_W 56
#define ART_H 56

void nowplaying_set_shuffled(bool on) { np.shuffled = on; }

/* ---- icons (copied from the mockup) ---------------------------------- */

static const char *const shuffle_rows[] = { ".......#.", "##...####", "..#.#..#.", "...#.....", "..#.#..#.", "##...####", ".......#." };
static const char *const repeat_rows[]  = { ".....#...", ".######..", "#....#...", "#.......#", "...#....#", "..######.", "...#....." };
static const char *const repeat1_rows[] = { ".....#.....", ".######....", "#....#...#.", "#.......###", "...#....#.#", "..######..#", "...#......." };
static const char *const spklo_rows[]   = { "..#", ".##", "###", "###", "###", ".##", "..#" };
static const char *const spkhi_rows[]   = { "..#..#.", ".##...#", "###.#.#", "###.#.#", "###.#.#", ".##...#", "..#..#." };
static const struct ui_icon IC_SHUFFLE = { 9, 7, shuffle_rows };
static const struct ui_icon IC_REPEAT  = { 9, 7, repeat_rows };
static const struct ui_icon IC_REPEAT1 = { 11, 7, repeat1_rows };
static const struct ui_icon IC_SPKLO   = { 3, 7, spklo_rows };
static const struct ui_icon IC_SPKHI   = { 7, 7, spkhi_rows };

/* ---- helpers ----------------------------------------------------------- */

static bool active(void)
{
    return audio_status() & AUDIO_STATUS_PLAY;     /* playing or paused */
}

static void fmt_time(char *buf, size_t n, long ms)
{
    long s = ms < 0 ? 0 : ms / 1000;
    if (s >= 3600)
        snprintf(buf, n, "%ld:%02ld:%02ld", s / 3600, (s / 60) % 60, s % 60);
    else
        snprintf(buf, n, "%ld:%02ld", s / 60, s % 60);
}

static void line_at(int x, int w, const char *s, int y, int c, bool bold, long now)
{
    if (!s || !*s)
        return;
    if (gfx_text_width(s, bold) > w)
        np.marquee = true;
    gfx_text_marquee(x, y, s, w, c, bold, ui_motion() ? now - np.track_tick : -1);
}

static void line(const char *s, int y, int c, bool bold, long now)
{
    line_at(L, CW, s, y, c, bold, now);
}

/* ---- album art ------------------------------------------------------------
 * Rockbox's buffering thread decodes the art (embedded JPEG, or cover.jpg /
 * folder.jpg / <album>.jpg / cover.bmp in the folder, as chosen by the
 * "album art" setting) already dithered to the LCD format, and scaled to fit
 * ART_W x ART_H. We claim one slot of that size, once, and ask for the
 * current track's handle when drawing. */

void nowplaying_init(void)
{
#ifdef HAVE_ALBUMART
    if (np.art_slot >= 0)
        return;
    struct dim d = { ART_W, ART_H };
    np.art_slot = playback_claim_aa_slot(&d);
    if (np.art_slot >= 0 && active())
        playback_update_aa_dims();      /* something is already playing */
#endif
}

/* Draws the art box at (x, y); false if the song has none (yet). */
static bool draw_art(int x, int y)
{
#ifdef HAVE_ALBUMART
    if (np.art_slot < 0)
        return false;
    int hid = playback_current_aa_hid(np.art_slot);
    struct bitmap *bmp;
    if (hid < 0 || bufgetdata(hid, 0, (void *)&bmp) <= 0 || !bmp->data)
        return false;
    int w = bmp->width < ART_W ? bmp->width : ART_W;
    int h = bmp->height < ART_H ? bmp->height : ART_H;
    gfx_bitmap(x + (ART_W - w) / 2, y + (ART_H - h) / 2, bmp->data, w, h,
               STRIDE_MAIN(bmp->width, bmp->height));
    return true;
#else
    (void)x; (void)y;
    return false;
#endif
}

/* ---- lyrics ------------------------------------------------------------------ */

static void ly_centred(int y, const char *s, int c, bool bold, long now, bool scroll)
{
    if (!s || !*s)
        return;
    int w = gfx_text_width(s, bold);
    if (w > CW) {
        if (scroll) {
            np.marquee = true;
            gfx_text_marquee(L, y, s, CW, c, bold, ui_motion() ? now - np.ly_tick : -1);
        } else
            gfx_text_fit(L, y, s, CW, c, bold);
    } else
        gfx_text(L + (CW - w) / 2, y, s, c, bold);
}

static void draw_lyrics(long elapsed, long now)
{
    if (lyrics_synced()) {
        int i = lyrics_index_at(elapsed);
        if (i != np.ly_idx) {
            np.ly_idx = i;
            np.ly_tick = now;
        }
        ly_centred(26, lyrics_line(i - 1), C_DARK, false, now, false);
        ly_centred(44, lyrics_line(i), C_BLACK, true, now, true);
        ly_centred(62, lyrics_line(i + 1), C_DARK, false, now, false);
        ly_centred(80, lyrics_line(i + 2), C_LIGHT, false, now, false);
    } else {                                   /* plain text: first lines, static */
        for (int k = 0; k < 4 && k < lyrics_count(); k++)
            ly_centred(26 + 18 * k, lyrics_line(k), C_DARK, false, now, false);
    }
}

bool nowplaying_poll_ticks(long *ticks)
{
    /* the lyrics view needs ~4 frames a second while playing */
    if (np.lyrics_view && lyrics_available() && TIME_BEFORE(current_tick, np.drawn_at + HZ) &&
        (audio_status() & AUDIO_STATUS_PLAY) && !(audio_status() & AUDIO_STATUS_PAUSE)) {
        *ticks = HZ / 4;
        return true;
    }
    return false;
}

static int volume_min(void)  { return sound_min(SOUND_VOLUME); }
static int volume_max(void)  { return sound_max(SOUND_VOLUME); }

static void change_volume(int clicks)
{
    adjust_volume(clicks);       /* Rockbox's own step size; saves it too */
}

/* ---- the screen ----------------------------------------------------------- */

static void np_draw(struct ui_screen *s, long now)
{
    (void)s;
    struct mp3entry *id3 = active() ? audio_current_track() : NULL;
    np.marquee = false;

    if (!id3) {
        gfx_text_centred(52, "Nothing playing", C_BLACK, true);
        gfx_text_wrapped(68, "Choose something in Music, or pick Shuffle Songs.", 128, C_DARK);
        return;
    }

    /* a new song: restart title scrolling, drop any scrub */
    unsigned long crc = playlist_get_display_index() * 2654435761u ^ (unsigned long)id3->length;
    if (crc != np.track_crc) {
        np.track_crc = crc;
        np.track_tick = now;
        if (np.mode == NP_SCRUB) np.mode = NP_NORMAL;
        np.seek_pending = false;
    }

    char buf[48];
    np.drawn_at = now;
    lyrics_load(id3->path);
    bool show_lyrics = np.lyrics_view && lyrics_available();

    if (show_lyrics)
        draw_lyrics(np.mode == NP_SCRUB ? np.scrub_ms : (long)id3->elapsed, now);
    else {
        /* title (file name if untagged), artist, album */
        const char *title = id3->title;
        char name[64];
        if (!title || !*title) {
            const char *slash = strrchr(id3->path, '/');
            strlcpy(name, slash ? slash + 1 : id3->path, sizeof name);
            char *dot = strrchr(name, '.');
            if (dot) *dot = '\0';
            title = name;
        }
        const char *artist = id3->artist && *id3->artist ? id3->artist : id3->albumartist;

        /* with art: picture on the left, text on the right */
        bool art = draw_art(L, 26);
        int tx = art ? L + ART_W + 6 : L;
        int tw = R - tx;
        int ty1 = art ? 30 : 45, ty2 = art ? 44 : 59, ty3 = art ? 58 : 73;
        int qy = art ? 71 : 28;                  /* "n of m" row and icons */

        /* queue position, with shuffle / repeat icons on the right */
        int ix = R;
        if (global_settings.repeat_mode != REPEAT_OFF) {
            const struct ui_icon *ic = global_settings.repeat_mode == REPEAT_ONE ? &IC_REPEAT1 : &IC_REPEAT;
            ix -= ic->w;
            gfx_icon(ix, qy + 1, ic, C_DARK);
            ix -= 5;
        }
        if (np.shuffled || global_settings.playlist_shuffle) {
            ix -= IC_SHUFFLE.w;
            gfx_icon(ix, qy + 1, &IC_SHUFFLE, C_DARK);
        }
        int qpos, qtotal;
        if (!library_queue_position(&qpos, &qtotal)) {
            qpos = playlist_get_display_index();
            qtotal = playlist_amount();
        }
        snprintf(buf, sizeof buf, "%d of %d", qpos, qtotal);
        gfx_text(tx, qy, buf, C_DARK, false);

        line_at(tx, tw, title, ty1, C_BLACK, true, now);
        line_at(tx, tw, artist, ty2, C_BLACK, false, now);
        line_at(tx, tw, id3->album, ty3, C_DARK, false, now);
    }

    if (np.mode == NP_VOLUME) {
        gfx_icon(L, 94, &IC_SPKLO, C_BLACK);
        gfx_icon(R - 7, 94, &IC_SPKHI, C_BLACK);
        gfx_bar(L + 8, 96, CW - 19, 4, global_status.volume - volume_min(),
            volume_max() - volume_min());
        return;
    }

    long len = id3->length;
    long pos = np.mode == NP_SCRUB ? np.scrub_ms : (long)id3->elapsed;
    if (pos > len) pos = len;
    int kx = gfx_bar(L, 96, CW, 4, pos, len);
    if (np.mode == NP_SCRUB) {                       /* the scrub knob */
        int x = kx < L + 1 ? L + 1 : (kx > R - 2 ? R - 2 : kx);
        gfx_rect(x - 1, 93, 3, 10, C_WHITE);
        gfx_rect(x, 94, 1, 8, C_BLACK);
        gfx_rect(x - 1, 95, 3, 6, C_BLACK);
    }
    fmt_time(buf, sizeof buf, pos);
    gfx_text(L, 105, buf, C_DARK, false);
    buf[0] = '-';
    fmt_time(buf + 1, sizeof buf - 1, len - pos);
    gfx_text(R - gfx_text_width(buf, false), 105, buf, C_DARK, false);
    if (lyrics_available() && !show_lyrics)       /* hold Select to read them */
        gfx_text((UI_W - gfx_text_width("Lyrics", false)) / 2, 105, "Lyrics", C_DARK, false);
}

static void finish_seek(void)
{
    if (np.seek_pending && active()) {
        audio_pre_ff_rewind();
        audio_ff_rewind(np.scrub_ms);
    }
    np.seek_pending = false;
}

static bool np_animating(struct ui_screen *s)
{
    (void)s;
    long now = current_tick;
    if (np.seek_pending && TIME_AFTER(now, np.last_scrub + SEEK_DELAY))
        finish_seek();
    if (np.mode != NP_NORMAL && TIME_AFTER(now, np.mode_until)) {
        finish_seek();
        np.mode = NP_NORMAL;
    }
    /* frames are needed while a title scrolls or a mode times out */
    return (np.marquee && ui_motion()) || np.mode != NP_NORMAL;
}

static bool np_key(struct ui_screen *s, long key, bool repeat)
{
    (void)s;
    struct mp3entry *id3 = active() ? audio_current_track() : NULL;
    switch (key) {
        case BUTTON_SCROLL_FWD:
        case BUTTON_SCROLL_BACK: {
            int d = (key == BUTTON_SCROLL_FWD ? 1 : -1) * ui_wheel_steps(false);
            if (np.mode == NP_SCRUB && id3) {
                long len = id3->length;
                np.scrub_ms += d * 3000L;
                if (np.scrub_ms < 0) np.scrub_ms = 0;
                if (np.scrub_ms > len - 1000) np.scrub_ms = len > 1000 ? len - 1000 : 0;
                np.seek_pending = true;
                np.last_scrub = current_tick;
                np.mode_until = current_tick + SCRUB_TICKS;
            } else {
                change_volume(d);
                np.mode = NP_VOLUME;
                np.mode_until = current_tick + VOL_TICKS;
            }
            return true;
        }
        case BUTTON_SELECT:
            if (repeat || !id3)
                return true;
            if (np.mode == NP_SCRUB) {
                finish_seek();
                np.mode = NP_NORMAL;
            } else {
                np.mode = NP_SCRUB;
                np.scrub_ms = id3->elapsed;
                np.mode_until = current_tick + SCRUB_TICKS;
            }
            return true;
        case BUTTON_MENU:
            finish_seek();
            np.mode = NP_NORMAL;
            return false;                /* let newui go back */
    }
    return false;
}

/* Hold Select: lyrics view on / off */
static void np_hold_select(struct ui_screen *s, int i)
{
    (void)s; (void)i;
    if (np.lyrics_view)
        np.lyrics_view = false;
    else if (lyrics_available())
        np.lyrics_view = true;
    else
        ui_message("No lyrics");
}

void nowplaying_screen(struct ui_screen *s, int arg)
{
    (void)arg;
    nowplaying_init();
    s->hold_select = np_hold_select;
    np.lyrics_view = false;
    np.ly_idx = -2;
    ui_set_title(s, "Now Playing");
    s->draw = np_draw;
    s->animating = np_animating;
    s->key = np_key;
    np.mode = NP_NORMAL;
    np.track_crc = 0;
}

/* ---- transport controls used by every screen ------------------------------- */

static void cancel_scrub(void)
{
    np.seek_pending = false;
    np.mode = NP_NORMAL;
}

void nowplaying_prev(void)
{
    cancel_scrub();
    struct mp3entry *id3 = active() ? audio_current_track() : NULL;
    if (!id3)
        return;
    if (id3->elapsed > 3000) {               /* restart the song first */
        audio_pre_ff_rewind();
        audio_ff_rewind(0);
    } else
        audio_prev();
}

void nowplaying_next(void)
{
    cancel_scrub();
    if (active())
        audio_next();
}

/* Hold to seek: after SEEK_HOLD the song moves at 4x, after 3 s at 16x;
 * the bar shows the scrub marker and playback jumps there on release. */
#define SEEK_HOLD (HZ / 2)
static struct {
    long key, down, last;
    bool seeking;
} sk;

bool nowplaying_skip_key(long key, bool repeat, bool release)
{
    if (key != BUTTON_LEFT && key != BUTTON_RIGHT)
        return false;
    if (!repeat && !release) {                 /* pressed */
        sk.key = key;
        sk.down = sk.last = current_tick;
        sk.seeking = false;
        return true;
    }
    if (key != sk.key)
        return true;
    struct mp3entry *id3 = active() ? audio_current_track() : NULL;

    if (repeat) {                              /* held */
        if (!id3)
            return true;
        if (!sk.seeking) {
            if (TIME_BEFORE(current_tick, sk.down + SEEK_HOLD))
                return true;
            sk.seeking = true;
            sk.last = current_tick;
            np.seek_pending = false;
            np.scrub_ms = id3->elapsed;
            np.mode = NP_SCRUB;
            audio_pre_ff_rewind();
        }
        long rate = TIME_AFTER(current_tick, sk.down + 3 * HZ) ? 16 : 4;
        long step = (current_tick - sk.last) * (1000 / HZ) * rate;
        sk.last = current_tick;
        np.scrub_ms += key == BUTTON_RIGHT ? step : -step;
        long len = id3->length;
        if (np.scrub_ms > len - 1000) np.scrub_ms = len > 1000 ? len - 1000 : 0;
        if (np.scrub_ms < 0)          np.scrub_ms = 0;
        np.mode_until = current_tick + SCRUB_TICKS;
        return true;
    }

    sk.key = 0;                                /* released */
    if (sk.seeking) {
        sk.seeking = false;
        np.mode = NP_NORMAL;
        if (active())
            audio_ff_rewind(np.scrub_ms);
    } else if (key == BUTTON_LEFT)
        nowplaying_prev();
    else
        nowplaying_next();
    return true;
}
