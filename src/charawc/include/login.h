#ifndef CHARA_LOGIN_H
#define CHARA_LOGIN_H

#include <stdbool.h>

struct client;

/*
 * The built-in login screen.
 *
 * When `login.enabled` is set, charaWC paints a prompt over the wallpaper it
 * has just loaded and starts nothing else -- no bar, no services, no
 * applications, no key bindings that could start any -- until PAM accepts the
 * user's password. Authentication happens in a child process so a slow PAM
 * stack cannot stall the compositor.
 */
bool chara_login_pending(void);

/* Show the prompt at session start; on_pass runs once, after authentication. */
bool chara_login_begin(void (*on_pass)(void));

/* Lock a running session behind the same prompt. Applications keep running;
 * their windows are hidden and released when the password is accepted. */
bool chara_login_lock(void);

/* Take the keyboard again after returning from another VT. */
void chara_login_resume(void);

/* Tear the prompt down (quit, or a completed login). */
void chara_login_finish(void);

/* Drop a client the prompt was going to refocus, before it is freed. */
void chara_login_forget_client(struct client *);

/* Keep a window that maps before login out of sight, and show those again. */
void chara_login_hold_window(struct client *);
void chara_login_release_windows(void);

#endif /* CHARA_LOGIN_H */
