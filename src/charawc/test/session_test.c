/*
 * Restart harness. It builds a small session, writes a snapshot with the real
 * chara_session_save, reads it back with chara_session_load, and checks that
 * floating geometry comes back. It then kills the recorded processes and
 * calls chara_session_relaunch, so the spawn stub sees exactly what a restart
 * would start again. VSCode windows share one process and must each get their
 * own launch.
 *
 * The compositor functions session.c calls are stubbed here; the snapshot
 * format, matching and relaunch decision are the real ones.
 */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "config.h"
#include "session.h"

struct wm wm;
struct config config;

static struct swc_screen swc_screens[1];
static struct screen screens[1];
static struct swc_window swc_windows[3];
static struct client clients[3];
static pid_t window_pid[3];

static int failures;

static void
check(const char *what, bool ok)
{
	printf("%-58s %s\n", what, ok ? "ok" : "FAILED");
	if (!ok)
		++failures;
}

const char *
swc_screen_get_name(const struct swc_screen *screen)
{
	return "HEAD-1";
}

pid_t
swc_window_get_pid(struct swc_window *window)
{
	for (size_t i = 0; i < 3; ++i)
		if (&swc_windows[i] == window)
			return window_pid[i];
	return 0;
}

/* ------------------------------------------------ compositor stubs */

bool
chara_startup_has_pid(pid_t pid)
{
	return false;
}

static char *spawned[8][16];
static size_t spawned_count;

void
chara_spawn(char *const *argv)
{
	if (spawned_count >= 8)
		return;
	size_t argc = 0;
	while (argv[argc] && argc < 15) {
		spawned[spawned_count][argc] = strdup(argv[argc]);
		++argc;
	}
	spawned[spawned_count][argc] = NULL;
	++spawned_count;
}

void
chara_ws_go_to(struct screen *screen, uint8_t ws)
{
	screen->ws = ws;
}

void
chara_ws_move_to(uint8_t ws, struct client *client)
{
	client->ws = ws;
}

void
chara_migrate(struct client *client, struct screen *screen, bool translate_saved)
{
	client->scr = screen;
}

bool
chara_tiling_set(struct client *client, bool tiled)
{
	client->tiled = tiled;
	return true;
}

void
chara_tiling_dirty_client(const struct client *client)
{
}

void
chara_place(struct client *client, struct swc_rectangle geometry)
{
	client->x = geometry.x;
	client->y = geometry.y;
	client->width = geometry.width;
	client->height = geometry.height;
}

bool
chara_set_maximized(struct client *client, bool maximized)
{
	client->maximized = maximized;
	return true;
}

bool
chara_set_fullscreen(struct client *client, bool fullscreen,
                     struct swc_screen *screen)
{
	client->fullscreen = fullscreen;
	return true;
}

void
chara_minimize(struct client *client)
{
	client->minimized = 1;
}

void
chara_set_hidden(struct client *client, bool hidden)
{
	client->hidden = hidden;
}

bool
chara_set_pinned(struct client *client, bool pinned)
{
	client->pinned = pinned;
	return true;
}

void
chara_focus(struct client *client)
{
	wm.cur = client;
}

/* ------------------------------------------------------------ helpers */

static pid_t
start_process(const char *seconds)
{
	pid_t pid = fork();
	if (pid == 0) {
		execl("/bin/sleep", "sleep", seconds, (char *)NULL);
		_exit(127);
	}
	return pid;
}

static void
stop_process(pid_t pid)
{
	if (pid <= 0)
		return;
	kill(pid, SIGTERM);
	waitpid(pid, NULL, 0);
}

static void
setup(void)
{
	wm.running = true;
	wl_list_init(&wm.clients);
	wl_list_init(&wm.screens);
	wm.cur = NULL;

	memset(screens, 0, sizeof(screens));
	memset(swc_screens, 0, sizeof(swc_screens));
	memset(clients, 0, sizeof(clients));
	memset(swc_windows, 0, sizeof(swc_windows));
	memset(window_pid, 0, sizeof(window_pid));

	screens[0].scr = &swc_screens[0];
	screens[0].x = 0;
	screens[0].y = 0;
	screens[0].width = 1920;
	screens[0].height = 1080;
	screens[0].ws = 1;
	wl_list_insert(wm.screens.prev, &screens[0].link);
	wm.scr = &screens[0];
}

static struct client *
add_client(unsigned n, pid_t pid, const char *app_id, const char *title)
{
	struct client *c = &clients[n];

	c->win = &swc_windows[n];
	c->win->app_id = (char *)app_id;
	c->win->title = (char *)title;
	c->scr = &screens[0];
	c->ws = 1;
	c->visible = true;
	c->width = 1;
	c->height = 1;
	window_pid[n] = pid;
	wl_list_insert(wm.clients.prev, &c->link);
	return c;
}

static bool
spawn_has(unsigned index, const char *arg)
{
	for (size_t i = 0; spawned[index][i]; ++i)
		if (!strcmp(spawned[index][i], arg))
			return true;
	return false;
}

/* -------------------------------------------------------------- tests */

static void
test_restore_geometry_and_relaunch(void)
{
	const char *path = "/tmp/chara-session-test.state";
	pid_t terminal, vscode;
	struct client *client;
	char line[1024];
	unsigned windows = 0, processes = 0, vscode_processes = 0;
	FILE *file;

	setup();
	terminal = start_process("60");
	vscode = start_process("60");
	check("the test processes are running", terminal > 0 && vscode > 0);

	client = add_client(0, terminal, "kitty", "shell");
	client->x = 100;
	client->y = 80;
	client->width = 900;
	client->height = 700;
	client->ws = 2;

	client = add_client(1, vscode, "code",
	                    "links.js - portfolio - Visual Studio Code");
	client->x = 10;
	client->y = 20;
	client->width = 800;
	client->height = 600;
	client->ws = 3;

	client = add_client(2, vscode, "code",
	                    "main.c - portfolio - Visual Studio Code");
	client->x = 900;
	client->y = 40;
	client->width = 1000;
	client->height = 700;
	client->ws = 4;

	unlink(path);
	check("the session is saved", chara_session_save(path));

	file = fopen(path, "r");
	check("the snapshot can be read back", file != NULL);
	if (file) {
		while (fgets(line, sizeof(line), file)) {
			if (!strncmp(line, "window ", 7))
				++windows;
			if (!strncmp(line, "process ", 8)) {
				++processes;
				if (strstr(line, "2d2d6e65772d77696e646f77"))
					++vscode_processes;
			}
		}
		fclose(file);
	}
	check("every window is in the snapshot", windows == 3);
	check("one process per application, one per VSCode window",
	      processes == 3 && vscode_processes == 2);

	/* A new session, with the same windows arriving again. */
	check("the snapshot loads", chara_session_load(path, false));
	check("and the session is active", chara_session_active());

	setup();
	window_pid[0] = terminal;
	window_pid[1] = vscode;
	window_pid[2] = vscode;
	add_client(0, terminal, "kitty", "shell");
	add_client(1, vscode, "code",
	           "links.js - portfolio - Visual Studio Code");
	add_client(2, vscode, "code",
	           "main.c - portfolio - Visual Studio Code");

	chara_session_apply(&clients[0]);
	check("the terminal comes back on its workspace", clients[0].ws == 2);
	check("with its floating geometry",
	      clients[0].x == 100 && clients[0].y == 80 &&
	      clients[0].width == 900 && clients[0].height == 700);

	chara_session_apply(&clients[1]);
	chara_session_apply(&clients[2]);
	check("the first VSCode window comes back on its workspace",
	      clients[1].ws == 3);
	check("with its own geometry",
	      clients[1].x == 10 && clients[1].y == 20 &&
	      clients[1].width == 800 && clients[1].height == 600);
	check("the second VSCode window keeps its workspace", clients[2].ws == 4);
	check("and its own geometry",
	      clients[2].x == 900 && clients[2].y == 40 &&
	      clients[2].width == 1000 && clients[2].height == 700);

	/* Nothing recorded is running any more, so a restart must start it. */
	stop_process(terminal);
	stop_process(vscode);
	spawned_count = 0;
	chara_session_relaunch();
	check("every dead application is started again", spawned_count == 3);
	check("the terminal is started once", spawned_count > 0 &&
	      spawn_has(0, "60") && !spawn_has(0, "--new-window"));
	check("each VSCode window gets its own launch",
	      spawned_count > 2 && spawn_has(1, "--new-window") &&
	      spawn_has(2, "--new-window"));

	chara_session_finish();
	unlink(path);
}

int
main(void)
{
	test_restore_geometry_and_relaunch();
	printf("\n%s\n", failures ? "FAILURES" : "all ok");
	return failures ? 1 : 0;
}
