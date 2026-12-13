/* newui: entry point and main loop.
 *
 * Stage 1 (skeleton): we own the screen and the buttons. Draws the header
 * and the main menu in the approved design; the wheel moves the selection,
 * Select shows a placeholder message, Menu goes back, holding Play powers off.
 * Later stages replace the placeholder with real screens.
 */
#include "config.h"
#include "kernel.h"
#include "button.h"
#include "backlight.h"
#include "powermgmt.h"
#include "audio.h"
#include "misc.h"
#include "settings.h"
#include "viewport.h"
#include "screen_access.h"
#include "gfx.h"
#include "newui.h"

#define POWEROFF_HOLD (2 * HZ)       /* hold Play this long to switch off */

static const char *const main_items[] = { "Music", "Now Playing", "Shuffle Songs", "Settings" };
static const bool main_chevron[]      = { true,    true,          false,           true };
#define MAIN_COUNT 4

static int  sel = 0;
static long message_until = 0;       /* tick until which the placeholder shows */
static const char *message = NULL;

/* ---- drawing --------------------------------------------------------- */

static void draw_header(const char *title)
{
    gfx_rect(0, 0, UI_W, UI_HEADER_H, C_WHITE);
    gfx_text_centred(5, title, C_BLACK, true);

    if (button_hold())
        gfx_icon(7, 6, &ICON_LOCK, C_BLACK);
    else {
        int st = audio_status();
        if (st & AUDIO_STATUS_PLAY)
            gfx_icon(8, 6, (st & AUDIO_STATUS_PAUSE) ? &ICON_PAUSE : &ICON_PLAY, C_BLACK);
    }
    gfx_battery(UI_W - 21, 6, battery_level());
    gfx_rect(0, UI_HEADER_H, UI_W, 1, C_LIGHT);           /* hairline */
}

static void draw_row(int i, int y, bool selected)
{
    int text = selected ? C_WHITE : C_BLACK;
    int soft = selected ? C_WHITE : C_DARK;
    int right = UI_W - UI_MARGIN;
    if (main_chevron[i]) {
        gfx_icon(right - 3, y + 7, &ICON_CHEV, soft);
        right -= 3 + 6;
    }
    gfx_text_fit(UI_MARGIN, y + 5, main_items[i], right - UI_MARGIN, text, false);
}

static void draw_message_box(const char *text)
{
    int bw = gfx_text_width(text, false) + 24, bh = 38;
    if (bw < 84) bw = 84;
    int x = (UI_W - bw) / 2, y = UI_Y0 + (UI_H - UI_Y0 - bh) / 2;
    gfx_rrect(x - 1, y - 1, bw + 2, bh + 2, C_WHITE, 2);
    gfx_rrect(x, y, bw, bh, C_BLACK, 2);
    gfx_text_centred(y + 15, text, C_WHITE, false);
}

static void draw(void)
{
    gfx_clear();
    draw_header("iPod");
    for (int i = 0; i < MAIN_COUNT; i++) {
        int y = UI_Y0 + i * UI_ROW;
        if (i == sel)
            gfx_rect(0, y, UI_W, UI_ROW, C_BLACK);         /* inverted bar */
        draw_row(i, y, i == sel);
    }
    if (message && TIME_BEFORE(current_tick, message_until))
        draw_message_box(message);
    gfx_update();
}

/* ---- input ----------------------------------------------------------- */

static void show_message(const char *text)
{
    message = text;
    message_until = current_tick + 3 * HZ / 2;
}

void newui_main(void)
{
    long play_down_tick = 0;
    bool play_down = false;

    /* Take the whole screen: no Rockbox status bar or theme. */
    FOR_NB_SCREENS(i)
        viewportmanager_theme_enable(i, false, NULL);

    /* When the backlight is off, the first press only wakes the screen. */
    global_settings.bl_filter_first_keypress = true;
    set_backlight_filter_keypress(true);

    while (true) {
        draw();
        /* Wake at least once a second to refresh battery, hold and play state. */
        long btn = button_get_w_tmo(HZ);

        if (btn == BUTTON_NONE)
            continue;

        if (IS_SYSEVENT(btn)) {          /* USB, power-off and other system events */
            default_event_handler(btn);
            continue;
        }

        if (button_hold()) {             /* Hold switch on: show the message, ignore keys */
            if (!(btn & BUTTON_REL))
                show_message("Hold is on");
            continue;
        }

        long key = btn & ~(BUTTON_REPEAT | BUTTON_REL);
        bool rel = btn & BUTTON_REL, rep = btn & BUTTON_REPEAT;

        if (key == BUTTON_PLAY) {        /* tap = play/pause, hold = power off */
            if (!rel && !rep) { play_down = true; play_down_tick = current_tick; }
            else if (rep && play_down && TIME_AFTER(current_tick, play_down_tick + POWEROFF_HOLD)) {
                play_down = false;
                sys_poweroff();
            }
            else if (rel && play_down) {
                play_down = false;
                int st = audio_status();
                if (st & AUDIO_STATUS_PAUSE)     audio_resume();
                else if (st & AUDIO_STATUS_PLAY) audio_pause();
            }
            continue;
        }
        if (rel)
            continue;

        switch (key) {
            case BUTTON_SCROLL_FWD:
                if (sel < MAIN_COUNT - 1) sel++;
                break;
            case BUTTON_SCROLL_BACK:
                if (sel > 0) sel--;
                break;
            case BUTTON_SELECT:
                if (!rep)
                    show_message("Coming in stage 2");
                break;
            case BUTTON_MENU:
                message = NULL;
                break;
            default:
                break;
        }
    }
}
