#ifndef CHARA_SHOT_H
#define CHARA_SHOT_H

#include <stdbool.h>
#include <stddef.h>

struct screen;

/* Built-in screenshot. Full captures the active monitor. Region asks for a
 * two-click selection and writes once the second click lands. */
bool chara_shot_full(char *path, size_t size);
bool chara_shot_region_begin(void);
bool chara_shot_region_active(void);
bool chara_shot_on_screen(const struct screen *screen);
void chara_shot_finish(void);

#endif /* CHARA_SHOT_H */
