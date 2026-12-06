#ifndef CHARA_SESSION_H
#define CHARA_SESSION_H

#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>

#include "types.h"

/* Save the windows, monitor workspaces and client command lines of the
 * running session. A restart uses this to put windows back where they were
 * and to start clients that cannot reconnect. */
bool chara_session_save(const char *path);
/* Read a snapshot written by chara_session_save or charactl snapshot. */
bool chara_session_load(const char *path, bool legacy);
bool chara_session_active(void);
/* Apply saved monitor workspaces and layouts; call after setup(). */
void chara_session_apply_screens(void);
/* Start processes whose recorded PID is gone, after startup commands have
 * been handled. */
void chara_session_relaunch(void);
/* Match a new window to the next saved record and restore its place. */
void chara_session_apply(struct client *);
void chara_session_finish(void);

#endif /* CHARA_SESSION_H */
