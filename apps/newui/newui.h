/* newui: the custom interface that replaces Rockbox's menus.
 * main() calls newui_main() instead of root_menu(); it never returns. */
#ifndef NEWUI_H
#define NEWUI_H

void newui_main(void) NORETURN_ATTR;

#endif
