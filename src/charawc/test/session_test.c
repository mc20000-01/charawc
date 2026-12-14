/*
 * Restart harness. With no arguments it builds a small synthetic session,
 * writes a snapshot with the real chara_session_save, reads it back with
 * chara_session_load, and checks that floating geometry comes back. It then
 * kills the recorded processes and calls chara_session_relaunch, so the spawn
 * stub sees exactly what a restart would start again. VSCode windows share
 * one process and must each get their own launch.
 *
 * With a snapshot path it validates a real snapshot taken from the running
 * compositor: every window is applied to a fresh client and its workspace,
 * geometry and state are compared with the file, then the processes are
 * rewritten to dead PIDs and the relaunch is checked against the process
 * lines. Nothing is started for real.
 *
 * The compositor functions session.c calls are stubbed here; the snapshot
 * format, matching and relaunch decision are the real ones.
 */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <sys/stat.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "config.h"
#include "session.h"

#define TEST_WINDOWS 128

struct wm wm;
struct config config;

static struct swc_screen swc_screens[1];
static struct screen screens[1];
static struct swc_window swc_windows[TEST_WINDOWS];
static struct client clients[TEST_WINDOWS];
static pid_t window_pid[TEST_WINDOWS];
static size_t window_count;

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
	for (size_t i = 0; i < window_count; ++i)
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

static char *spawned[TEST_WINDOWS][16];
static size_t spawned_count;

void
chara_spawn(char *const *argv)
{
	if (spawned_count >= TEST_WINDOWS)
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
start_process_in(const char *directory, const char *seconds)
{
	/* Wait for the exec before returning: the snapshot reads the process's
	 * exe and cwd, and a child that has not exec'd yet looks like the test
	 * binary and the wrong directory. O_CLOEXEC closes the pipe at the exec
	 * (or at the _exit), so the read ends exactly when the image is in
	 * place. */
	int ready[2];
	pid_t pid;

	if (pipe2(ready, O_CLOEXEC) < 0)
		return -1;
	pid = fork();
	if (pid == 0) {
		close(ready[0]);
		if (directory && chdir(directory) != 0)
			_exit(127);
		execl("/bin/sleep", "sleep", seconds, (char *)NULL);
		_exit(127);
	}
	close(ready[1]);
	while (read(ready[0], &(char){0}, 1) < 0 && errno == EINTR)
		;
	close(ready[0]);
	return pid;
}

static pid_t
start_process(const char *seconds)
{
	return start_process_in(NULL, seconds);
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
	window_count = 0;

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
	if (window_count <= n)
		window_count = n + 1;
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

/* ------------------------------------------------------ live snapshot */

struct live_window {
	pid_t pid;
	uint8_t ws;
	int32_t x, y;
	uint32_t width, height;
	bool tiled, fullscreen, maximized, minimized, hidden, pinned, focused;
	unsigned order;
	double main, cross;
	char app_id[CHARA_APP_ID_MAX];
	char title[512];
};

static bool
decode_hex(const char *token, char *out, size_t size)
{
	size_t length;

	if (!token)
		return false;
	if (!strcmp(token, "-")) {
		if (!size)
			return false;
		out[0] = '\0';
		return true;
	}
	length = strlen(token);
	if (length % 2 || length / 2 >= size)
		return false;
	for (size_t i = 0; i < length / 2; ++i) {
		unsigned value;
		if (sscanf(token + i * 2, "%2x", &value) != 1)
			return false;
		out[i] = (char)value;
	}
	out[length / 2] = '\0';
	return true;
}

static bool
next_long(char **save, long *out)
{
	char *token = strtok_r(NULL, " \t\r\n", save);
	char *end;

	if (!token)
		return false;
	*out = strtol(token, &end, 10);
	return end != token && !*end;
}

static bool
next_text(char **save, char *out, size_t size)
{
	return decode_hex(strtok_r(NULL, " \t\r\n", save), out, size);
}

static size_t
parse_snapshot(const char *path, struct live_window *out, size_t max,
               size_t *processes, size_t *vscode_processes)
{
	FILE *file = fopen(path, "r");
	char *line = NULL;
	size_t capacity = 0, count = 0;
	bool header = false;

	*processes = *vscode_processes = 0;
	if (!file)
		return 0;
	while (getline(&line, &capacity, file) > 0) {
		char *save = NULL;
		char *kind = strtok_r(line, " \t\r\n", &save);
		if (!kind)
			continue;
		if (!header) {
			char *version = strtok_r(NULL, " \t\r\n", &save);
			header = version && !strcmp(kind, "charaWC-session");
			continue;
		}
		if (!strcmp(kind, "process")) {
			++*processes;
			if (strstr(save, "2d2d6e65772d77696e646f77"))
				++*vscode_processes;
			continue;
		}
		if (strcmp(kind, "window") || count >= max)
			continue;

		struct live_window *w = &out[count];
		long pid, ws, x, y, width, height, tiled, fullscreen, maximized;
		long minimized, hidden, pinned, focused, order;
		char monitor[64];
		memset(w, 0, sizeof(*w));
		if (!next_long(&save, &pid) || !next_long(&save, &ws) ||
		    !next_long(&save, &x) || !next_long(&save, &y) ||
		    !next_long(&save, &width) || !next_long(&save, &height) ||
		    !next_long(&save, &tiled) ||
		    !next_long(&save, &fullscreen) ||
		    !next_long(&save, &maximized) ||
		    !next_long(&save, &minimized) ||
		    !next_long(&save, &hidden) || !next_long(&save, &pinned) ||
		    !next_long(&save, &focused) ||
		    !next_text(&save, monitor, sizeof(monitor)) ||
		    !next_text(&save, w->app_id, sizeof(w->app_id)) ||
		    !next_text(&save, w->title, sizeof(w->title)) ||
		    !next_long(&save, &order) || ws < 1 || ws > CHARA_WORKSPACES ||
		    width <= 0 || height <= 0)
			continue;

		w->pid = (pid_t)pid;
		w->ws = (uint8_t)ws;
		w->x = (int32_t)x;
		w->y = (int32_t)y;
		w->width = (uint32_t)width;
		w->height = (uint32_t)height;
		w->tiled = tiled != 0;
		w->fullscreen = fullscreen != 0;
		w->maximized = maximized != 0;
		w->minimized = minimized != 0;
		w->hidden = hidden != 0;
		w->pinned = pinned != 0;
		w->focused = focused != 0;
		w->order = (unsigned)order;
		char *main = strtok_r(NULL, " \t\r\n", &save);
		char *cross = strtok_r(NULL, " \t\r\n", &save);
		w->main = main ? strtod(main, NULL) : 1.0;
		w->cross = cross ? strtod(cross, NULL) : 1.0;
		++count;
	}
	free(line);
	fclose(file);
	return count;
}

static bool
write_dead_snapshot(const char *path, const char *out, pid_t dead)
{
	FILE *in = fopen(path, "r");
	FILE *file = fopen(out, "w");
	char *line = NULL;
	size_t capacity = 0;
	bool ok = in && file;

	if (!in || !file)
		goto done;
	while (getline(&line, &capacity, in) > 0) {
		if (!strncmp(line, "process ", 8)) {
			char *rest = strchr(line + 8, ' ');
			fprintf(file, "process %ld%s", (long)dead,
			        rest ? rest : "\n");
		} else {
			fputs(line, file);
		}
	}
done:
	free(line);
	if (in)
		fclose(in);
	if (file && fclose(file) != 0)
		ok = false;
	return ok;
}

static void
test_live_snapshot(const char *path)
{
	static struct live_window saved[TEST_WINDOWS];
	char dead_path[1024];
	size_t processes, vscode_processes;
	size_t count = parse_snapshot(path, saved, TEST_WINDOWS, &processes,
	                              &vscode_processes);
	pid_t dead = 2000000;

	while (kill(dead, 0) == 0)
		++dead;

	printf("live snapshot: %zu windows, %zu processes\n", count, processes);
	check("the running compositor's snapshot parses",
	      count > 0 && processes > 0);
	check("the running compositor's snapshot loads",
	      chara_session_load(path, false));

	setup();
	for (size_t i = 0; i < count; ++i)
		add_client(i, saved[i].pid, saved[i].app_id, saved[i].title);
	for (size_t i = 0; i < count; ++i)
		chara_session_apply(&clients[i]);

	bool placed = true, stated = true;
	struct client *focused = NULL;
	for (size_t i = 0; i < count; ++i) {
		struct client *c = &clients[i];
		if (c->ws != saved[i].ws)
			placed = false;
		if (!saved[i].tiled &&
		    (c->x != saved[i].x || c->y != saved[i].y ||
		     c->width != saved[i].width || c->height != saved[i].height))
			placed = false;
		if (c->tiled != saved[i].tiled ||
		    c->fullscreen != saved[i].fullscreen ||
		    c->maximized != saved[i].maximized ||
		    (c->minimized != 0) != saved[i].minimized ||
		    c->hidden != saved[i].hidden || c->pinned != saved[i].pinned)
			stated = false;
		if (saved[i].tiled &&
		    (c->tile_order != saved[i].order ||
		     c->tile_main != saved[i].main ||
		     c->tile_cross != saved[i].cross))
			stated = false;
		if (saved[i].focused && !saved[i].minimized)
			focused = c;
	}
	check("every live window keeps its workspace and floating geometry",
	      placed);
	check("every live window keeps its tiled and mode state", stated);
	check("the live focus comes back", wm.cur == focused);

	check("a copy with dead process IDs is written",
	      write_dead_snapshot(path, dead_path, dead));
	check("the dead copy loads", chara_session_load(dead_path, false));
	spawned_count = 0;
	chara_session_relaunch();
	check("a restart starts every recorded process",
	      spawned_count == processes);
	size_t new_windows = 0;
	for (size_t i = 0; i < spawned_count; ++i)
		if (spawn_has(i, "--new-window"))
			++new_windows;
	check("each saved VSCode window keeps its own launch",
	      new_windows == vscode_processes);
	unlink(dead_path);
}

/* -------------------------------------------------------------- tests */

static void
test_restore_geometry_and_relaunch(void)
{
	const char *path = "/tmp/chara-session-test.state";
	char workspace[256], links[512], main_file[512];
	pid_t terminal, vscode;
	struct client *client;
	char line[1024];
	unsigned windows = 0, processes = 0, vscode_processes = 0;
	FILE *file;

	snprintf(workspace, sizeof(workspace), "/tmp/chara-session-work-%ld",
	         (long)getpid());
	snprintf(links, sizeof(links), "%s/links.js", workspace);
	snprintf(main_file, sizeof(main_file), "%s/main.c", workspace);
	mkdir(workspace, 0700);
	file = fopen(links, "w");
	if (file)
		fclose(file);
	file = fopen(main_file, "w");
	if (file)
		fclose(file);

	setup();
	terminal = start_process("60");
	vscode = start_process_in(workspace, "60");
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
	check("and reopens the file named in its title",
	      spawn_has(1, links) && spawn_has(2, main_file));

	chara_session_finish();
	unlink(path);
	unlink(links);
	unlink(main_file);
	rmdir(workspace);
}

int
main(int argc, char **argv)
{
	if (argc > 1)
		test_live_snapshot(argv[1]);
	else
		test_restore_geometry_and_relaunch();
	printf("\n%s\n", failures ? "FAILURES" : "all ok");
	return failures ? 1 : 0;
}
