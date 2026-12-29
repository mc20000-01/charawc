#ifndef CHARA_MENU_H
#define CHARA_MENU_H

#include <stdbool.h>

struct screen;

/* Built-in application menu, drawn over the active monitor. */
bool chara_menu_begin(void);
bool chara_menu_active(void);
bool chara_menu_on_screen(const struct screen *screen);
void chara_menu_cancel(void);

#endif /* CHARA_MENU_H */
