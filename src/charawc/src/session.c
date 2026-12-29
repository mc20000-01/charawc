#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>

#include <sys/stat.h>

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "config.h"
#include "session.h"
#include "chara_blood.h"

#define SESSION_WINDOWS 128
#define SESSION_SCREENS 16
#define SESSION_PROCESSES 128
#define SESSION_ARGS 64
#define SESSION_TEXT 512

struct session_screen {
	char name[64];
	uint8_t ws;
	int32_t x, y;
	uint32_t width, height;
};

struct session_window {
	pid_t pid;
	uint8_t ws;
	int32_t x, y;
	uint32_t width, height;
	bool tiled, fullscreen, maximized, minimized, hidden, pinned, focused;
	unsigned tile_order;
	double tile_main, tile_cross;
	char monitor[64];
	char app_id[CHARA_APP_ID_MAX];
	char title[SESSION_TEXT];
	bool used;
};

struct session_process {
	pid_t pid;
	char **argv;
	size_t argc;
};

static struct session_screen screens[SESSION_SCREENS];
static size_t screen_count;
static struct session_window windows[SESSION_WINDOWS];
static size_t window_count;
static struct session_process processes[SESSION_PROCESSES];
static size_t process_count;
static bool active;
static bool legacy_mode;

static void
check_blood(const char *fn)
{
	int32_t code = blood_last_trap_code();
	if (code != 0) {
		fprintf(stderr, "chara_blood: trap %d in %s: %s\n",
		        code, fn, blood_last_trap_msg());
		abort();
	}
}

static void
free_processes(void)
{
	for (size_t i = 0; i < process_count; ++i) {
		for (size_t j = 0; j < processes[i].argc; ++j)
			free(processes[i].argv[j]);
		free(processes[i].argv);
	}
	process_count = 0;
}

void
chara_session_finish(void)
{
	free_processes();
	memset(windows, 0, sizeof(windows));
	screen_count = window_count = 0;
	active = legacy_mode = false;
}

bool
chara_session_active(void)
{
	return active;
}

static void
write_hex(FILE *file, const char *text)
{
	uint8_t encoded[1024];

	if (!text || !*text) {
		fputc('-', file);
		return;
	}
	size_t length = strlen(text);
	for (size_t at = 0; at < length;) {
		size_t chunk = length - at;

		if (chunk > sizeof(encoded) / 2)
			chunk = sizeof(encoded) / 2;
		int64_t n = blood_buf_hex_encode((const uint8_t *)text + at,
		                                 chunk, encoded,
		                                 sizeof(encoded));
		check_blood("write_hex");
		if (n > 0)
			fwrite(encoded, 1, (size_t)n, file);
		at += chunk;
	}
}

static bool
decode_hex(const char *token, char *out, size_t size)
{
	if (!token || !size)
		return false;
	bool ok = blood_buf_hex_decode((const uint8_t *)token,
	                               strlen(token), (uint8_t *)out, size);
	check_blood("decode_hex");
	return ok;
}

static bool
read_cmdline(pid_t pid, char ***argv_out, size_t *argc_out)
{
	char path[64], buffer[4096];
	int fd;
	ssize_t length;

	snprintf(path, sizeof(path), "/proc/%ld/cmdline", (long)pid);
	fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return false;
	do
		length = read(fd, buffer, sizeof(buffer));
	while (length < 0 && errno == EINTR);
	close(fd);
	if (length <= 0 || length == (ssize_t)sizeof(buffer))
		return false;

	uint32_t offsets[SESSION_ARGS], lengths[SESSION_ARGS];
	int32_t count = blood_buf_cmdline_split((const uint8_t *)buffer,
	                                        (size_t)length, offsets,
	                                        SESSION_ARGS, lengths,
	                                        SESSION_ARGS, SESSION_ARGS);
	check_blood("read_cmdline");
	if (count <= 0)
		return false;
	size_t argc = (size_t)count;
	char **argv = calloc(argc + 1, sizeof(*argv));
	if (!argv)
		return false;
	for (size_t i = 0; i < argc; ++i) {
		argv[i] = strndup(buffer + offsets[i], lengths[i]);
		if (!argv[i]) {
			for (size_t j = 0; j < i; ++j)
				free(argv[j]);
			free(argv);
			return false;
		}
	}
	*argv_out = argv;
	*argc_out = argc;
	return true;
}

static const char *
base_name(const char *path)
{
	const char *slash = strrchr(path, '/');
	return slash ? slash + 1 : path;
}

static bool
ignored_process(char *const *argv)
{
	if (!argv || !argv[0])
		return true;
	const char *name = base_name(argv[0]);
	return !strcmp(name, "charabar") || !strcmp(name, "Xwayland") ||
	       !strcmp(name, "charawc") || !strcmp(name, "swc-launch") ||
	       !strcmp(name, "charactl");
}

/* VSCode keeps every window in one process, so recording the process once
 * brings back one window for all of them. Each window gets its own record
 * and a --new-window flag instead. */
static bool
vscode_window(const struct session_window *w)
{
	static const char *const ids[] = {
		"code", "code-oss", "code-insiders", "codium", "vscodium",
	};

	for (size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); ++i)
		if (!strcmp(w->app_id, ids[i]))
			return true;
	return strstr(w->title, "Visual Studio Code") != NULL;
}

static bool
regular_file(const char *path)
{
	struct stat st;
	return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static bool
directory(const char *path)
{
	struct stat st;
	return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

/* A VSCode title is "file - workspace - Visual Studio Code", or just
 * "workspace - ..." when a folder is open. The process working directory is
 * where the user started code, so a file or workspace below it is a good
 * reopening target. Return the most specific one that exists. */
static bool
vscode_target(pid_t pid, const char *title, char *out, size_t size)
{
	static const char suffix[] = " - Visual Studio Code";
	char path[64], cwd[PATH_MAX];
	ssize_t length;
	const char *base = title, *end, *separator = NULL;

	snprintf(path, sizeof(path), "/proc/%ld/cwd", (long)pid);
	length = readlink(path, cwd, sizeof(cwd) - 1);
	if (length <= 0)
		return false;
	cwd[length] = '\0';

	/* A dirty buffer is marked with a leading dot. */
	if (!strncmp(base, "\xe2\x97\x8f ", 4))
		base += 4;
	end = base + strlen(base);
	if (end - base > (ssize_t)strlen(suffix) &&
	    !strcmp(end - strlen(suffix), suffix))
		end -= strlen(suffix);
	for (const char *p = base; p + 3 <= end; ++p)
		if (!strncmp(p, " - ", 3))
			separator = p;

	if (separator) {
		int written = snprintf(out, size, "%s/%.*s", cwd,
		                       (int)(separator - base), base);
		if (written > 0 && (size_t)written < size && regular_file(out))
			return true;
	}

	const char *workspace = separator ? separator + 3 : base;
	size_t workspace_length = (size_t)(end - workspace);
	if (workspace_length) {
		int written = snprintf(out, size, "%s/%.*s", cwd,
		                       (int)workspace_length, workspace);
		if (written > 0 && (size_t)written < size && directory(out))
			return true;
	}

	const char *slash = strrchr(cwd, '/');
	const char *name = slash ? slash + 1 : cwd;
	const char *home = getenv("HOME");
	if (workspace_length == strlen(name) &&
	    !strncmp(workspace, name, workspace_length) &&
	    strcmp(cwd, "/") && (!home || strcmp(cwd, home))) {
		snprintf(out, size, "%s", cwd);
		return true;
	}
	return false;
}

static void
append_argument(struct session_process *p, const char *argument)
{
	if (p->argc >= SESSION_ARGS)
		return;
	char **argv = realloc(p->argv, (p->argc + 2) * sizeof(*argv));
	if (!argv)
		return;
	p->argv = argv;
	p->argv[p->argc] = strdup(argument);
	if (!p->argv[p->argc])
		return;
	++p->argc;
	p->argv[p->argc] = NULL;
}

static unsigned long
x11_cardinal(Display *dpy, Window window, const char *name)
{
	Atom atom = XInternAtom(dpy, name, False);
	Atom type;
	int format;
	unsigned long items, after;
	unsigned char *data = NULL;
	unsigned long value = 0;
	if (XGetWindowProperty(dpy, window, atom, 0, 1, False, XA_CARDINAL,
	                       &type, &format, &items, &after, &data) == Success &&
	    data) {
		value = *(unsigned long *)data;
		XFree(data);
	}
	return value;
}

static char *
x11_title(Display *dpy, Window window)
{
	Atom utf8 = XInternAtom(dpy, "UTF8_STRING", False);
	Atom net_name = XInternAtom(dpy, "_NET_WM_NAME", False);
	Atom type;
	int format;
	unsigned long items, after;
	unsigned char *data = NULL;
	char *title = NULL;

	if (XGetWindowProperty(dpy, window, net_name, 0, 1024, False, utf8,
	                       &type, &format, &items, &after, &data) == Success &&
	    data) {
		title = strdup((char *)data);
		XFree(data);
	} else {
		char *name = NULL;
		if (XFetchName(dpy, window, &name) && name) {
			title = strdup(name);
			XFree(name);
		}
	}
	return title;
}

/* Xwayland windows report the compositor's PID through the Wayland client.
 * The X11 property has the real application PID, which is what a restart
 * needs to start the same program again. */
static pid_t
x11_pid_for(Display *dpy, const char *title)
{
	Window root = DefaultRootWindow(dpy);
	Window r, parent, *children = NULL;
	unsigned count = 0;
	pid_t found = 0;
	if (!dpy || !title || !*title ||
	    !XQueryTree(dpy, root, &r, &parent, &children, &count))
		return 0;
	for (unsigned i = 0; i < count && !found; ++i) {
		char *name = x11_title(dpy, children[i]);
		if (name && !strcmp(name, title)) {
			unsigned long pid = x11_cardinal(dpy, children[i], "_NET_WM_PID");
			if (pid > 0)
				found = (pid_t)pid;
		}
		if (name)
			free(name);
	}
	if (children)
		XFree(children);
	return found;
}

static void
write_process(FILE *file, const struct session_process *p)
{
	fprintf(file, "process %ld", (long)p->pid);
	for (size_t i = 0; i < p->argc; ++i) {
		fputc(' ', file);
		write_hex(file, p->argv[i]);
	}
	fputc('\n', file);
}

bool
chara_session_save(const char *path)
{
	struct session_process saved[SESSION_PROCESSES];
	struct session_window saved_windows[SESSION_WINDOWS];
	size_t saved_count = 0, saved_windows_count = 0;
	size_t screen_total = 0;
	int fd;
	bool ok = true;

	if (!path || !*path)
		return false;
	memset(saved, 0, sizeof(saved));
	memset(saved_windows, 0, sizeof(saved_windows));

	struct screen *s;
	wl_list_for_each(s, &wm.screens, link) {
		if (screen_total >= SESSION_SCREENS)
			break;
		struct session_screen *out = &screens[screen_total++];
		memset(out, 0, sizeof(*out));
		const char *name = s->scr ? swc_screen_get_name(s->scr) : NULL;
		snprintf(out->name, sizeof(out->name), "%s", name ? name : "");
		out->ws = s->ws;
		out->x = s->x;
		out->y = s->y;
		out->width = s->width;
		out->height = s->height;
	}

	Display *x11 = XOpenDisplay(NULL);
	struct client *c;
	wl_list_for_each(c, &wm.clients, link) {
		if (saved_windows_count >= SESSION_WINDOWS)
			break;
		struct session_window *out = &saved_windows[saved_windows_count++];
		memset(out, 0, sizeof(*out));
		out->pid = swc_window_get_pid(c->win);
		/* Xwayland windows can report the compositor's own PID. */
		if (out->pid == getpid() || out->pid <= 0)
			out->pid = x11_pid_for(x11, c->win->title);
		if (out->pid == getpid())
			out->pid = 0;
		out->ws = c->ws;
		out->x = c->x;
		out->y = c->y;
		out->width = c->width;
		out->height = c->height;
		out->tiled = c->tiled;
		out->fullscreen = c->fullscreen;
		out->maximized = c->maximized;
		out->minimized = c->minimized != 0;
		out->hidden = c->hidden;
		out->pinned = c->pinned;
		out->focused = wm.cur == c;
		out->tile_order = c->tile_order;
		out->tile_main = c->tile_main;
		out->tile_cross = c->tile_cross;
		if (c->scr && c->scr->scr)
			snprintf(out->monitor, sizeof(out->monitor), "%s",
			         swc_screen_get_name(c->scr->scr));
		snprintf(out->app_id, sizeof(out->app_id), "%s",
		         c->win->app_id ? c->win->app_id : "");
		snprintf(out->title, sizeof(out->title), "%s",
		         c->win->title ? c->win->title : "");

		/* Services started by exec_once have their own restart records.
		 * A window from one of them must not be started twice. */
		if (out->pid > 0 && saved_count < SESSION_PROCESSES &&
		    !chara_startup_has_pid(out->pid)) {
			bool vscode = vscode_window(out);
			bool seen = false;
			if (!vscode)
				for (size_t i = 0; i < saved_count; ++i)
					if (saved[i].pid == out->pid)
						seen = true;
			if (!seen) {
				struct session_process *p = &saved[saved_count];
				p->pid = out->pid;
				if (read_cmdline(p->pid, &p->argv, &p->argc) &&
				    !ignored_process(p->argv)) {
					/* One launch per saved window, each asking for a
					 * window of its own and reopening its file or
					 * workspace when the title still points at one. */
					if (vscode) {
						char target[PATH_MAX];
						append_argument(p, "--new-window");
						if (vscode_target(out->pid, out->title,
						                  target, sizeof(target)))
							append_argument(p, target);
					}
					++saved_count;
				} else {
					for (size_t i = 0; i < p->argc; ++i)
						free(p->argv[i]);
					free(p->argv);
					memset(p, 0, sizeof(*p));
				}
			}
		}
	}
	if (x11)
		XCloseDisplay(x11);

	unlink(path);
	fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW,
	          0600);
	if (fd < 0)
		goto fail;
	FILE *file = fdopen(fd, "w");
	if (!file) {
		close(fd);
		goto fail;
	}
	fprintf(file, "charaWC-session 1\n");
	for (size_t i = 0; i < screen_total; ++i) {
		struct session_screen *out = &screens[i];
		fprintf(file, "screen ");
		write_hex(file, out->name);
		fprintf(file, " %u %d %d %u %u\n", out->ws, out->x, out->y,
		        out->width, out->height);
	}
	for (size_t i = 0; i < saved_count; ++i)
		write_process(file, &saved[i]);
	for (size_t i = 0; i < saved_windows_count; ++i) {
		struct session_window *out = &saved_windows[i];
		fprintf(file, "window %ld %u %d %d %u %u %d %d %d %d %d %d %d ",
		        (long)out->pid, out->ws, out->x, out->y, out->width,
		        out->height, out->tiled, out->fullscreen, out->maximized,
		        out->minimized, out->hidden, out->pinned, out->focused);
		write_hex(file, out->monitor);
		fputc(' ', file);
		write_hex(file, out->app_id);
		fputc(' ', file);
		write_hex(file, out->title);
		fprintf(file, " %u %.6f %.6f\n", out->tile_order, out->tile_main,
		        out->tile_cross);
	}
	if (fclose(file) != 0)
		ok = false;
	if (!ok)
		unlink(path);
	goto done;

fail:
	ok = false;
done:
	for (size_t i = 0; i < saved_count; ++i) {
		for (size_t j = 0; j < saved[i].argc; ++j)
			free(saved[i].argv[j]);
		free(saved[i].argv);
	}
	return ok;
}

static bool
number_token(char **save, long *out)
{
	char *token = strtok_r(NULL, " \t\r\n", save);
	char *end;
	if (!token)
		return false;
	errno = 0;
	*out = strtol(token, &end, 10);
	return !errno && end != token && !*end;
}

static bool
text_token(char **save, char *out, size_t size)
{
	char *token = strtok_r(NULL, " \t\r\n", save);
	return token && decode_hex(token, out, size);
}

static bool
read_process(char **save)
{
	long pid;
	if (!number_token(save, &pid) || pid <= 0 ||
	    process_count >= SESSION_PROCESSES)
		return false;
	struct session_process *p = &processes[process_count];
	p->pid = (pid_t)pid;
	p->argv = calloc(SESSION_ARGS + 1, sizeof(*p->argv));
	if (!p->argv)
		return false;
	for (;;) {
		char *token = strtok_r(NULL, " \t\r\n", save);
		if (!token)
			break;
		if (p->argc >= SESSION_ARGS)
			goto fail;
		p->argv[p->argc] = malloc(SESSION_TEXT);
		if (!p->argv[p->argc])
			goto fail;
		if (!decode_hex(token, p->argv[p->argc], SESSION_TEXT)) {
			free(p->argv[p->argc]);
			p->argv[p->argc] = NULL;
			goto fail;
		}
		++p->argc;
	}
	if (!p->argc)
		goto fail;
	++process_count;
	return true;
fail:
	for (size_t i = 0; i < p->argc; ++i)
		free(p->argv[i]);
	free(p->argv);
	memset(p, 0, sizeof(*p));
	return false;
}

bool
chara_session_load(const char *path, bool legacy)
{
	char *line = NULL;
	size_t capacity = 0;
	FILE *file;
	bool header = false;

	if (!path || !*path)
		return false;
	chara_session_finish();
	file = fopen(path, "r");
	if (!file)
		return false;
	while (getline(&line, &capacity, file) > 0) {
		char *save = NULL;
		char *kind = strtok_r(line, " \t\r\n", &save);
		if (!kind)
			continue;
		if (!header) {
			char *version = strtok_r(NULL, " \t\r\n", &save);
			if (strcmp(kind, "charaWC-session") || !version ||
			    strcmp(version, "1"))
				goto fail;
			header = true;
			continue;
		}
		if (!strcmp(kind, "screen") && screen_count < SESSION_SCREENS) {
			struct session_screen *s = &screens[screen_count];
			long ws, x, y, w, h;
			if (!text_token(&save, s->name, sizeof(s->name)) ||
			    !number_token(&save, &ws) || !number_token(&save, &x) ||
			    !number_token(&save, &y) || !number_token(&save, &w) ||
			    !number_token(&save, &h) || ws < 0 || ws > CHARA_WORKSPACES ||
			    w < 0 || h < 0)
				continue;
			s->ws = (uint8_t)ws;
			s->x = (int32_t)x;
			s->y = (int32_t)y;
			s->width = (uint32_t)w;
			s->height = (uint32_t)h;
			++screen_count;
		} else if (!strcmp(kind, "process")) {
			read_process(&save);
		} else if (!strcmp(kind, "window") &&
		           window_count < SESSION_WINDOWS) {
			struct session_window *w = &windows[window_count];
			long pid, ws, x, y, width, height, order;
			long tiled, fullscreen, maximized, minimized, hidden, pinned,
			    focused;
			memset(w, 0, sizeof(*w));
			if (!number_token(&save, &pid) || !number_token(&save, &ws) ||
			    !number_token(&save, &x) || !number_token(&save, &y) ||
			    !number_token(&save, &width) || !number_token(&save, &height) ||
			    !number_token(&save, &tiled) ||
			    !number_token(&save, &fullscreen) ||
			    !number_token(&save, &maximized) ||
			    !number_token(&save, &minimized) ||
			    !number_token(&save, &hidden) ||
			    !number_token(&save, &pinned) ||
			    !number_token(&save, &focused) ||
			    !text_token(&save, w->monitor, sizeof(w->monitor)) ||
			    !text_token(&save, w->app_id, sizeof(w->app_id)) ||
			    !text_token(&save, w->title, sizeof(w->title)) ||
			    !number_token(&save, &order) || ws < 1 ||
			    ws > CHARA_WORKSPACES || width <= 0 || height <= 0)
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
			w->tile_order = (unsigned)order;
			char *main = strtok_r(NULL, " \t\r\n", &save);
			char *cross = strtok_r(NULL, " \t\r\n", &save);
			w->tile_main = main ? strtod(main, NULL) : 1.0;
			w->tile_cross = cross ? strtod(cross, NULL) : 1.0;
			if (w->tile_main <= 0 || w->tile_cross <= 0) {
				w->tile_main = 1.0;
				w->tile_cross = 1.0;
			}
			++window_count;
		}
	}
	if (!header)
		goto fail;
	active = true;
	legacy_mode = legacy;
	free(line);
	fclose(file);
	return true;
fail:
	free(line);
	fclose(file);
	chara_session_finish();
	return false;
}

static struct screen *
screen_by_name(const char *name)
{
	if (!name || !*name)
		return NULL;
	struct screen *s;
	wl_list_for_each(s, &wm.screens, link) {
		if (s->scr && swc_screen_get_name(s->scr) &&
		    !strcmp(swc_screen_get_name(s->scr), name))
			return s;
	}
	return NULL;
}

void
chara_session_apply_screens(void)
{
	if (!active)
		return;
	for (size_t i = 0; i < screen_count; ++i) {
		struct session_screen *saved = &screens[i];
		struct screen *s = screen_by_name(saved->name);
		if (!s && screen_count == 1 && !wl_list_empty(&wm.screens))
			s = wl_container_of(wm.screens.next, s, link);
		if (s && saved->ws >= 1 && saved->ws <= CHARA_WORKSPACES)
			chara_ws_go_to(s, saved->ws);
	}
}

static bool
process_matches(pid_t pid, char *const *argv, size_t argc)
{
	if (kill(pid, 0) < 0) {
		if (errno == EPERM)
			return true;
		return false;
	}
	char path[64], buffer[4096];
	int fd;
	snprintf(path, sizeof(path), "/proc/%ld/cmdline", (long)pid);
	fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return false;
	ssize_t length;
	do
		length = read(fd, buffer, sizeof(buffer));
	while (length < 0 && errno == EINTR);
	close(fd);
	if (length <= 0)
		return false;
	uint32_t at = 0;
	for (size_t i = 0; i < argc; ++i) {
		int64_t next = blood_buf_cmdline_match_arg(
		    (const uint8_t *)buffer, (size_t)length, at,
		    (const uint8_t *)argv[i], strlen(argv[i]));

		check_blood("process_matches");
		if (next < 0)
			return false;
		at = (uint32_t)next;
	}
	return (size_t)at == (size_t)length;
}

void
chara_session_relaunch(void)
{
	if (!active)
		return;
	for (size_t i = 0; i < process_count; ++i) {
		struct session_process *p = &processes[i];
		if (!p->argc || process_matches(p->pid, p->argv, p->argc))
			continue;
		chara_spawn(p->argv);
	}
}

static struct session_window *
pick_window(struct client *c)
{
	pid_t pid = swc_window_get_pid(c->win);
	const char *app_id = c->win->app_id ? c->win->app_id : "";
	const char *title = c->win->title ? c->win->title : "";

	for (int pass = 0; pass < 3; ++pass) {
		for (size_t i = 0; i < window_count; ++i) {
			struct session_window *w = &windows[i];
			if (w->used)
				continue;
			if (pid > 0 && w->pid == pid)
				return w;
			if (pass == 2)
				continue;
			if (!*app_id || strcmp(w->app_id, app_id))
				continue;
			if (pass == 0 && *w->title && strcmp(w->title, title))
				continue;
			return w;
		}
	}
	return NULL;
}

void
chara_session_apply(struct client *c)
{
	if (!active || !c || c->session_restored)
		return;
	struct session_window *saved = pick_window(c);
	if (!saved)
		return;
	saved->used = true;
	c->session_restored = true;

	struct screen *target = screen_by_name(saved->monitor);
	if (target && target != c->scr)
		chara_migrate(c, target, false);
	if (saved->ws >= 1 && saved->ws <= CHARA_WORKSPACES &&
	    saved->ws != c->ws)
		chara_ws_move_to(saved->ws, c);

	if (saved->tiled) {
		chara_tiling_set(c, true);
		c->tile_order = saved->tile_order;
		c->tile_main = saved->tile_main;
		c->tile_cross = saved->tile_cross;
		chara_tiling_dirty_client(c);
	} else {
		chara_tiling_set(c, false);
		struct swc_rectangle g = { saved->x, saved->y, saved->width,
		                           saved->height };
		chara_place(c, g);
	}

	if (saved->maximized)
		chara_set_maximized(c, true);
	if (saved->fullscreen)
		chara_set_fullscreen(c, true, c->scr ? c->scr->scr : NULL);
	if (saved->minimized)
		chara_minimize(c);
	if (saved->hidden)
		chara_set_hidden(c, true);
	if (saved->pinned)
		chara_set_pinned(c, true);
	if (saved->focused && !saved->minimized)
		chara_focus(c);
}
