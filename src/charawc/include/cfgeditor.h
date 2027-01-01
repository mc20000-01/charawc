#ifndef CHARA_CFGEDITOR_H
#define CHARA_CFGEDITOR_H

#include <stdbool.h>

struct screen;

/* Built-in configuration editor, drawn over the active monitor. */
bool chara_cfg_begin(void);
bool chara_cfg_active(void);
bool chara_cfg_on_screen(const struct screen *screen);
void chara_cfg_cancel(void);

#endif /* CHARA_CFGEDITOR_H */
