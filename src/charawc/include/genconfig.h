#ifndef CHARA_GENCONFIG_H
#define CHARA_GENCONFIG_H

#include <stdbool.h>

/*
 * Write a starter configuration tailored to this machine: the connected
 * monitors from /sys/class/drm and a terminal that is actually installed.
 * Refuses to replace an existing file, setting errno to EEXIST.
 */
bool chara_gen_config_write(const char *path);

#endif /* CHARA_GENCONFIG_H */
