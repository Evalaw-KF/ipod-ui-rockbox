/* newui equaliser presets.
 *
 * Presets are gain tables for Rockbox's 10 EQ bands. Nothing new is saved:
 * selecting one writes eq_enabled, eq_precut and the band gains/cutoffs/Qs
 * (all existing settings), and the active preset is found again by matching
 * them against the table ("Custom" if nothing matches).
 * Bands with gain 0 are skipped by the DSP (eq.c), so presets leave most
 * bands at 0 where the curve allows it. */

#include <stdio.h>
#include <string.h>
#include "string-extra.h"
#include "config.h"
#include "settings.h"
#include "dsp_proc_settings.h"
#include "gfx.h"
#include "ui.h"
#include "eq.h"

#define NBANDS EQ_NUM_BANDS
#define N_PRESETS (int)(sizeof presets / sizeof presets[0])

/* Rockbox's default layout (settings_list.c eq_defaults), gains in 0.1 dB */
static const struct { int type, cutoff, q; } layout[NBANDS] = {
    { EQ_FILTER_LOW_SHELF, 32, 7 },   { EQ_FILTER_PEAK, 64, 10 },
    { EQ_FILTER_PEAK, 125, 10 },      { EQ_FILTER_PEAK, 250, 10 },
    { EQ_FILTER_PEAK, 500, 10 },      { EQ_FILTER_PEAK, 1000, 10 },
    { EQ_FILTER_PEAK, 2000, 10 },     { EQ_FILTER_PEAK, 4000, 10 },
    { EQ_FILTER_PEAK, 8000, 10 },     { EQ_FILTER_HIGH_SHELF, 16000, 7 },
};

struct preset {
    const char *name;
    signed char gain[NBANDS];     /* 0.1 dB; precut is derived (max boost) */
};

/* entry 0 is "Off" (gains unused) */
static const struct preset presets[] = {
    { "Off",             {   0,   0,   0,   0,   0,   0,   0,   0,   0,   0 } },
    { "Bass Booster",    {  60,  50,  40,  20,   0,   0,   0,   0,   0,   0 } },
    { "Bass Reducer",    { -60, -50, -40, -20,   0,   0,   0,   0,   0,   0 } },
    { "Treble Booster",  {   0,   0,   0,   0,   0,   0,  20,  40,  50,  60 } },
    { "Treble Reducer",  {   0,   0,   0,   0,   0,   0, -20, -40, -50, -60 } },
    { "Vocal Booster",   { -20, -20, -10,   0,  20,  40,  40,  20,   0, -10 } },
    { "Loudness",        {  50,  40,   0,   0, -10,   0,   0,  20,  40,  50 } },
    { "Acoustic",        {  30,  30,  20,   0,  10,  10,  20,  30,  30,  20 } },
    { "Rock",            {  40,  30,  20, -10, -20,   0,  20,  30,  40,  40 } },
    { "Pop",             { -10,  10,  20,  30,  30,  20,   0, -10, -10, -20 } },
    { "Classical",       {   0,   0,   0,   0,   0,   0, -30, -30, -30, -40 } },
    { "Dance",           {  60,  40,  10,   0,   0, -20, -30, -30,   0,   0 } },
    { "Electronic",      {  40,  30,  10,   0, -20,  20,  10,  10,  30,  40 } },
    { "Jazz",            {  30,  20,  10,  20, -20, -20,   0,  10,  20,  30 } },
};

static int max_boost(const struct preset *p)
{
    int m = 0;
    for (int b = 0; b < NBANDS; b++)
        if (p->gain[b] > m) m = p->gain[b];
    return m;
}

/* Push preset i to the DSP only (no settings change): used for live preview. */
static void dsp_apply(int i)
{
    const struct preset *p = &presets[i];
    dsp_eq_enable(i != 0);
    if (i == 0) return;
    dsp_set_eq_precut(max_boost(p));
    for (int b = 0; b < NBANDS; b++) {
        struct eq_band_setting bs = { layout[b].type, layout[b].cutoff,
                                      layout[b].q, p->gain[b] };
        dsp_set_eq_coefs(b, &bs);
    }
}

/* Push the stored settings back to the DSP (revert after a preview). */
static void dsp_apply_settings(void)
{
    dsp_eq_enable(global_settings.eq_enabled);
    dsp_set_eq_precut(global_settings.eq_precut);
    for (int b = 0; b < NBANDS; b++)
        dsp_set_eq_coefs(b, &global_settings.eq_band_settings[b]);
}

/* Index of the preset matching the stored settings, or -1 for Custom. */
static int current_preset(void)
{
    if (!global_settings.eq_enabled)
        return 0;
    for (int i = 1; i < N_PRESETS; i++) {
        const struct preset *p = &presets[i];
        if ((int)global_settings.eq_precut != max_boost(p))
            continue;
        int b;
        for (b = 0; b < NBANDS; b++) {
            const struct eq_band_setting *s = &global_settings.eq_band_settings[b];
            if (s->gain != p->gain[b] || s->cutoff != layout[b].cutoff ||
                s->q != layout[b].q || (int)s->type != layout[b].type)
                break;
        }
        if (b == NBANDS)
            return i;
    }
    return -1;
}

const char *eq_preset_name(void)
{
    int i = current_preset();
    return i < 0 ? "Custom" : presets[i].name;
}

static const char *eq_label(struct ui_screen *s, int i, char *buf, size_t n)
{
    (void)s; (void)buf; (void)n;
    return presets[i].name;
}

static void eq_select(struct ui_screen *s, int i)
{
    (void)s;
    if (i == 0) {
        global_settings.eq_enabled = false;     /* keep the user's bands */
    } else {
        const struct preset *p = &presets[i];
        global_settings.eq_enabled = true;
        global_settings.eq_precut = max_boost(p);
        for (int b = 0; b < NBANDS; b++) {
            struct eq_band_setting *bs = &global_settings.eq_band_settings[b];
            bs->type = layout[b].type;
            bs->cutoff = layout[b].cutoff;
            bs->q = layout[b].q;
            bs->gain = p->gain[b];
        }
    }
    dsp_apply_settings();
    settings_save();
    ui_pop();
}

static bool eq_key(struct ui_screen *s, long key, bool repeat)
{
    switch (key) {
        case BUTTON_SCROLL_FWD:
        case BUTTON_SCROLL_BACK:
            ui_list_move(&s->list, (key == BUTTON_SCROLL_FWD ? 1 : -1) * ui_wheel_steps(true));
            dsp_apply(s->list.sel);                 /* live preview */
            return true;
        case BUTTON_MENU:
            if (!repeat)
                dsp_apply_settings();               /* back to the saved EQ */
            return false;                           /* normal handler pops */
    }
    return false;
}

void menus_eq(struct ui_screen *s, int arg)
{
    (void)arg;
    strlcpy(s->title, "EQ", sizeof s->title);
    ui_list_init(&s->list, N_PRESETS);
    int sel = current_preset();
    if (sel < 0) sel = 0;
    s->list.sel = sel;
    s->list.top = sel >= UI_LIST_VISIBLE ? sel - UI_LIST_VISIBLE + 1 : 0;
    s->list.bar_q = sel * UI_ROW * 16;
    s->list.scroll_q = s->list.top * UI_ROW * 16;
    s->list.label = eq_label;
    s->select = eq_select;
    s->key = eq_key;
}
