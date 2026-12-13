/* newui Extras: Clock, Stopwatch, Calculator and a Games list.
 *
 * Each entry is a Rockbox plugin (.rock) started with plugin_load(), the same
 * call the file browser uses. Only plugins whose file exists are listed, so a
 * missing plugin never produces an error. plugin_load() saves and restores the
 * theme/viewport stack, font and draw mode itself; newui redraws every frame
 * from scratch, so when the plugin returns the next loop pass repaints the list.
 * Playback keeps running (none of these plugins stops audio). */
#include <stdio.h>
#include <string.h>
#include "string-extra.h"
#include "config.h"
#include "button.h"
#include "kernel.h"
#include "backlight.h"
#include "file.h"
#include "rbpaths.h"
#include "plugin.h"
#include "gfx.h"
#include "ui.h"
#include "library.h"
#include "nowplaying.h"
#include "extras.h"

struct x_entry {
    const char *label;
    const char *path;
};

static const struct x_entry app_entries[] = {
    { "Clock",      PLUGIN_APPS_DIR  "/clock.rock"      },
    { "Stopwatch",  PLUGIN_APPS_DIR  "/stopwatch.rock"  },
    { "Calculator", PLUGIN_APPS_DIR  "/calculator.rock" },
};

static const struct x_entry game_entries[] = {
    { "Rockblox",    PLUGIN_GAMES_DIR "/rockblox.rock"    },
    { "Brickmania",  PLUGIN_GAMES_DIR "/brickmania.rock"  },
    { "Solitaire",   PLUGIN_GAMES_DIR "/solitaire.rock"   },
    { "Minesweeper", PLUGIN_GAMES_DIR "/minesweeper.rock" },
    { "Sudoku",      PLUGIN_GAMES_DIR "/sudoku.rock"      },
    { "Chessbox",    PLUGIN_GAMES_DIR "/chessbox.rock"    },
};

#define MAX_ROWS 16

struct extras_ctx {
    int n;
    const struct x_entry *row[MAX_ROWS];  /* NULL = the Games row */
};

static struct extras_ctx ctx_extras, ctx_games;

static bool present(const struct x_entry *e)
{
    return file_exists(e->path);
}

static const char *x_label(struct ui_screen *s, int i, char *buf, size_t n)
{
    (void)buf; (void)n;
    const struct extras_ctx *c = s->ctx;
    return c->row[i] ? c->row[i]->label : "Games";
}

static bool x_chevron(struct ui_screen *s, int i)
{
    const struct extras_ctx *c = s->ctx;
    return !c->row[i];
}

static void launch(const struct x_entry *e)
{
    int rc = plugin_load(e->path, NULL);
    button_clear_queue();               /* keys the plugin left behind */
    switch (rc) {
        case PLUGIN_USB_CONNECTED:      /* USB was used inside the plugin */
            library_after_usb();
            break;
        case PLUGIN_GOTO_WPS:
            ui_push(nowplaying_screen, 0);
            break;
        default:                        /* back on the list; redrawn next frame */
            break;
    }
}

static void games_select(struct ui_screen *s, int i)
{
    const struct extras_ctx *c = s->ctx;
    if (c->row[i])
        launch(c->row[i]);
}

static void menus_games(struct ui_screen *s, int arg)
{
    (void)arg;
    struct extras_ctx *c = &ctx_games;
    c->n = 0;
    for (size_t k = 0; k < sizeof game_entries / sizeof game_entries[0]; k++)
        if (present(&game_entries[k]))
            c->row[c->n++] = &game_entries[k];
    strlcpy(s->title, "Games", sizeof s->title);
    s->ctx = c;
    ui_list_init(&s->list, c->n);
    s->list.empty = "No games";
    s->list.label = x_label;
    s->list.chevron = NULL;
    s->select = games_select;
}

static void extras_select(struct ui_screen *s, int i)
{
    const struct extras_ctx *c = s->ctx;
    if (c->row[i])
        launch(c->row[i]);
    else
        ui_push(menus_games, 0);
}

void menus_extras(struct ui_screen *s, int arg)
{
    (void)arg;
    struct extras_ctx *c = &ctx_extras;
    c->n = 0;
    for (size_t k = 0; k < sizeof app_entries / sizeof app_entries[0]; k++)
        if (present(&app_entries[k]))
            c->row[c->n++] = &app_entries[k];
    for (size_t k = 0; k < sizeof game_entries / sizeof game_entries[0]; k++)
        if (present(&game_entries[k])) {
            c->row[c->n++] = NULL;      /* one Games row if any game exists */
            break;
        }
    strlcpy(s->title, "Extras", sizeof s->title);
    s->ctx = c;
    ui_list_init(&s->list, c->n);
    s->list.empty = "No extras";
    s->list.label = x_label;
    s->list.chevron = x_chevron;
    s->select = extras_select;
}
