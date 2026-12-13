/* newui equaliser presets: a choice list over Rockbox's own EQ settings. */
#ifndef NEWUI_EQ_H
#define NEWUI_EQ_H

#include <stddef.h>

struct ui_screen;

/* Name of the active preset ("Off", "Rock", ..., or "Custom"); never NULL. */
const char *eq_preset_name(void);

/* ui_push() entry point: the preset choice screen. */
void menus_eq(struct ui_screen *s, int arg);

#endif
