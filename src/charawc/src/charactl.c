/* charactl: send one command to a running charaWC and print the reply. */
#include <dirent.h>
#include <errno.h>

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

/* Must match chara_socket_path() in charawc.c. */
static const char *
socket_path(void)
{
	static char path[108];
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	const char *display = getenv("WAYLAND_DISPLAY");
	const char *override = getenv("CHARAWC_SOCKET");

	if (override && *override)
		return override;
	if (runtime && *runtime == '/')
		snprintf(path, sizeof(path), "%s/charawc-%s.sock", runtime,
		         display ? display : "0");
	else
		snprintf(path, sizeof(path), "/tmp/charawc-%d.sock", (int)getuid());
	return path;
}

static void
usage(FILE *out, const char *name)
{
	fprintf(out,
	    "usage: %s <command> [arguments]\n\n"
	    "Commands that act on a window take a selector first: a name from a\n"
	    "rule (term, term:2), an automatic id (#4), or 'focused'.\n\n"
	    "  %s focus term\n"
	    "  %s move #4 40 0\n"
	    "  %s maximize term\n"
	    "  %s list_windows\n"
	    "  %s snapshot <path> <compositor-pid>\n"
	    "  %s scrshot\n"
	    "  %s scrshot_region\n"
	    "  %s menu\n"
	    "  %s config\n\n"
	    "snapshot records the running windows and client command lines for a\n"
	    "restart; it only reads from the compositor.\n\n"
	    "scrshot captures the active monitor and opens the action menu.\n"
	    "scrshot_region lets you click two corners, then opens the action menu.\n"
	    "menu opens the app launcher.\n"
	    "config opens the built-in configuration editor.\n\n"
	    "See CONFIG.md for the full command list.\n",
	    name, name, name, name, name, name, name, name, name, name);
}

static int
connect_compositor(void)
{
	struct sockaddr_un address = { .sun_family = AF_UNIX };
	const char *path = socket_path();

	if (snprintf(address.sun_path, sizeof(address.sun_path), "%s", path) >=
	    (int)sizeof(address.sun_path))
		return -1;
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return -1;
	struct timeval timeout = {.tv_sec = 10};
	if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) < 0 ||
	    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) < 0 ||
	    connect(fd, (struct sockaddr *)&address, sizeof(address)) < 0) {
		close(fd);
		return -1;
	}
	return fd;
}

static int
send_request(int fd, const char *request)
{
	size_t used = strlen(request);
	size_t sent = 0;

	while (sent < used) {
		ssize_t n = send(fd, request + sent, used - sent, MSG_NOSIGNAL);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return -1;
		sent += (size_t)n;
	}
	return shutdown(fd, SHUT_WR);
}

static ssize_t
read_reply(int fd, char *reply, size_t size)
{
	size_t got = 0;
	while (got < size - 1) {
		ssize_t n = read(fd, reply + got, size - 1 - got);
		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0)
			return -1;
		if (n == 0)
			break;
		got += (size_t)n;
	}
	reply[got] = '\0';
	if (got && reply[got - 1] == '\n')
		reply[got - 1] = '\0';
	return (ssize_t)got;
}

static int
query(const char *request, char *reply, size_t size)
{
	int fd = connect_compositor();
	if (fd < 0)
		return -1;
	if (send_request(fd, request) < 0) {
		close(fd);
		return -1;
	}
	ssize_t got = read_reply(fd, reply, size);
	close(fd);
	return got < 0 ? -1 : 0;
}

static bool
reply_ok(const char *reply)
{
	return !strncmp(reply, "ok", 2);
}

static const char *
reply_body(const char *reply)
{
	const char *body = reply + 2;
	if (*body == ' ')
		++body;
	return body;
}

static void
write_hex(FILE *file, const char *text)
{
	if (!text || !*text) {
		fputc('-', file);
		return;
	}
	for (const unsigned char *p = (const unsigned char *)text; *p; ++p)
		fprintf(file, "%02x", *p);
}

struct snap_screen {
	char name[64];
	unsigned ws;
	int x, y;
	unsigned width, height;
};

struct snap_window {
	pid_t pid;
	unsigned ws;
	int x, y;
	unsigned width, height;
	char monitor[64];
	char app_id[256];
	char title[512];
};

struct snap_process {
	pid_t pid;
	char **argv;
	size_t argc;
};

static struct snap_screen screens[16];
static size_t screen_count;
static struct snap_window windows[128];
static size_t window_count;
static struct snap_process processes[128];
static size_t process_count;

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

	size_t argc = 0;
	for (ssize_t i = 0; i < length; ++i)
		if (!buffer[i])
			++argc;
	if (!argc || argc > 64)
		return false;
	char **argv = calloc(argc + 1, sizeof(*argv));
	if (!argv)
		return false;
	size_t at = 0;
	for (size_t i = 0; i < argc; ++i) {
		size_t start = at;
		while (at < (size_t)length && buffer[at])
			++at;
		if (at == start || at >= (size_t)length)
			goto fail;
		argv[i] = strndup(buffer + start, at - start);
		if (!argv[i])
			goto fail;
		++at;
	}
	*argv_out = argv;
	*argc_out = argc;
	return true;
fail:
	for (size_t i = 0; i < argc; ++i)
		free(argv[i]);
	free(argv);
	return false;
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

static bool
add_process(pid_t pid)
{
	if (pid <= 0 || pid == getpid() || process_count >= 128)
		return false;
	for (size_t i = 0; i < process_count; ++i)
		if (processes[i].pid == pid)
			return false;
	struct snap_process *p = &processes[process_count];
	p->pid = pid;
	if (!read_cmdline(pid, &p->argv, &p->argc) || ignored_process(p->argv)) {
		for (size_t i = 0; i < p->argc; ++i)
			free(p->argv[i]);
		free(p->argv);
		memset(p, 0, sizeof(*p));
		return false;
	}
	++process_count;
	return true;
}

static bool
read_stat(pid_t pid, pid_t *ppid, pid_t *sid)
{
	char path[64], buffer[4096];
	int fd;
	ssize_t length;

	snprintf(path, sizeof(path), "/proc/%ld/stat", (long)pid);
	fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return false;
	do
		length = read(fd, buffer, sizeof(buffer) - 1);
	while (length < 0 && errno == EINTR);
	close(fd);
	if (length <= 0)
		return false;
	buffer[length] = '\0';
	char *close = strrchr(buffer, ')');
	if (!close)
		return false;
	char state;
	int pgrp;
	return sscanf(close + 1, " %c %d %d %d", &state, ppid, &pgrp, sid) >= 4;
}

struct proc_ref {
	pid_t pid, ppid, sid;
	bool descendant;
	bool leader;
};

static void
scan_processes(pid_t root)
{
	struct proc_ref refs[2048];
	size_t count = 0;
	DIR *dir = opendir("/proc");
	if (!dir)
		return;
	struct dirent *entry;
	while ((entry = readdir(dir)) && count < 2048) {
		char *end;
		long pid = strtol(entry->d_name, &end, 10);
		if (end == entry->d_name || *end || pid <= 0)
			continue;
		pid_t ppid, sid;
		if (!read_stat((pid_t)pid, &ppid, &sid))
			continue;
		refs[count].pid = (pid_t)pid;
		refs[count].ppid = ppid;
		refs[count].sid = sid;
		refs[count].descendant = false;
		refs[count].leader = sid == pid;
		++count;
	}
	closedir(dir);

	for (size_t i = 0; i < count; ++i)
		if (refs[i].pid == root)
			refs[i].descendant = true;
	for (bool changed = true; changed;) {
		changed = false;
		for (size_t i = 0; i < count; ++i) {
			if (refs[i].descendant)
				continue;
			for (size_t j = 0; j < count; ++j)
				if (refs[j].descendant && refs[i].ppid == refs[j].pid) {
					refs[i].descendant = true;
					changed = true;
					break;
				}
		}
	}
	/* Only direct session leaders were started by the compositor itself.
	 * Their shells and children would otherwise be started a second time
	 * inside the new terminal. */
	for (size_t i = 0; i < count; ++i)
		if (refs[i].descendant && refs[i].leader && refs[i].ppid == root)
			add_process(refs[i].pid);

	/* A window owned by an app outside this session may not be a session
	 * leader; its PID is still worth restarting. */
	for (size_t i = 0; i < window_count; ++i)
		if (windows[i].pid > 0)
			add_process(windows[i].pid);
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

static pid_t
x11_pid_for(Display *dpy, const char *title)
{
	Window root = DefaultRootWindow(dpy);
	Window r, parent, *children = NULL;
	unsigned count = 0;
	pid_t found = 0;
	if (!XQueryTree(dpy, root, &r, &parent, &children, &count))
		return 0;
	for (unsigned i = 0; i < count && !found; ++i) {
		char *name = x11_title(dpy, children[i]);
		if (name && *title && !strcmp(name, title)) {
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

static pid_t
window_pid(const char *label)
{
	char request[128], reply[256];
	snprintf(request, sizeof(request), "get_pid %s\n", label);
	if (query(request, reply, sizeof(reply)) < 0 || !reply_ok(reply))
		return 0;
	return (pid_t)strtol(reply_body(reply), NULL, 10);
}

static void
parse_monitors(const char *data)
{
	char *copy = strdup(data), *save = NULL;
	if (!copy)
		return;
	for (char *line = strtok_r(copy, "\n", &save); line && screen_count < 16;
	     line = strtok_r(NULL, "\n", &save)) {
		char *fields[3] = {0};
		char *field_save = NULL;
		char *part = strtok_r(line, "\t", &field_save);
		for (size_t i = 0; part && i < 3; ++i) {
			fields[i] = part;
			part = strtok_r(NULL, "\t", &field_save);
		}
		if (!fields[0] || !fields[1] || !fields[2])
			continue;
		struct snap_screen *s = &screens[screen_count];
		snprintf(s->name, sizeof(s->name), "%s", fields[0]);
		if (sscanf(fields[1], "%d %d %u %u", &s->x, &s->y, &s->width,
		           &s->height) != 4)
			continue;
		unsigned ws = 0;
		if (sscanf(fields[2], "workspace %u", &ws) != 1)
			continue;
		s->ws = ws;
		++screen_count;
	}
	free(copy);
}

static const char *
monitor_for(int x, int y, unsigned width, unsigned height)
{
	int64_t cx = (int64_t)x + width / 2;
	int64_t cy = (int64_t)y + height / 2;
	for (size_t i = 0; i < screen_count; ++i) {
		if (cx >= screens[i].x &&
		    cx < (int64_t)screens[i].x + screens[i].width &&
		    cy >= screens[i].y &&
		    cy < (int64_t)screens[i].y + screens[i].height)
			return screens[i].name;
	}
	return "";
}

static void
parse_windows(const char *data, pid_t compositor)
{
	char *copy = strdup(data), *save = NULL;
	if (!copy)
		return;
	for (char *line = strtok_r(copy, "\n", &save); line && window_count < 128;
	     line = strtok_r(NULL, "\n", &save)) {
		char *fields[6] = {0};
		char *field_save = NULL;
		char *part = strtok_r(line, "\t", &field_save);
		for (size_t i = 0; part && i < 6; ++i) {
			fields[i] = part;
			part = strtok_r(NULL, "\t", &field_save);
		}
		if (!fields[0] || !fields[1] || !fields[2] || !fields[3] ||
		    !fields[4])
			continue;
		struct snap_window *w = &windows[window_count];
		unsigned ws;
		if (sscanf(fields[1], "%u", &ws) != 1 ||
		    sscanf(fields[2], "%d %d %u %u", &w->x, &w->y, &w->width,
		           &w->height) != 4)
			continue;
		w->ws = ws;
		snprintf(w->app_id, sizeof(w->app_id), "%s", fields[3]);
		snprintf(w->title, sizeof(w->title), "%s", fields[4]);
		w->pid = window_pid(fields[0]);
		/* Xwayland windows can report the compositor's own PID. */
		if (w->pid == compositor)
			w->pid = 0;
		snprintf(w->monitor, sizeof(w->monitor), "%s",
		         monitor_for(w->x, w->y, w->width, w->height));
		++window_count;
	}
	free(copy);
}

static bool
write_snapshot(const char *path)
{
	unlink(path);
	int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW,
	              0600);
	if (fd < 0)
		return false;
	FILE *file = fdopen(fd, "w");
	if (!file) {
		close(fd);
		return false;
	}
	fprintf(file, "charaWC-session 1\n");
	for (size_t i = 0; i < screen_count; ++i) {
		fprintf(file, "screen ");
		write_hex(file, screens[i].name);
		fprintf(file, " %u %d %d %u %u\n", screens[i].ws, screens[i].x,
		        screens[i].y, screens[i].width, screens[i].height);
	}
	for (size_t i = 0; i < process_count; ++i) {
		fprintf(file, "process %ld", (long)processes[i].pid);
		for (size_t j = 0; j < processes[i].argc; ++j) {
			fputc(' ', file);
			write_hex(file, processes[i].argv[j]);
		}
		fputc('\n', file);
	}
	for (size_t i = 0; i < window_count; ++i) {
		struct snap_window *w = &windows[i];
		fprintf(file, "window %ld %u %d %d %u %u 0 0 0 0 0 0 0 ",
		        (long)w->pid, w->ws, w->x, w->y, w->width, w->height);
		write_hex(file, w->monitor);
		fputc(' ', file);
		write_hex(file, w->app_id);
		fputc(' ', file);
		write_hex(file, w->title);
		fprintf(file, " 0 1.000000 1.000000\n");
	}
	bool ok = fclose(file) == 0;
	if (!ok)
		unlink(path);
	return ok;
}

static int
snapshot(const char *path, const char *pid_text)
{
	char reply[8192];
	char *end;
	long cpid = strtol(pid_text, &end, 10);
	if (!path || !*path || end == pid_text || *end || cpid <= 0) {
		fprintf(stderr, "charactl: snapshot needs a path and the charaWC pid\n");
		return 1;
	}
	if (query("list_monitors\n", reply, sizeof(reply)) < 0 ||
	    !reply_ok(reply)) {
		fprintf(stderr, "charactl: couldn't read monitors\n");
		return 1;
	}
	parse_monitors(reply_body(reply));
	if (query("list_windows\n", reply, sizeof(reply)) < 0 ||
	    !reply_ok(reply)) {
		fprintf(stderr, "charactl: couldn't read windows\n");
		return 1;
	}
	parse_windows(reply_body(reply), (pid_t)cpid);
	Display *dpy = XOpenDisplay(NULL);
	if (dpy) {
		for (size_t i = 0; i < window_count; ++i)
			if (!windows[i].pid)
				windows[i].pid = x11_pid_for(dpy, windows[i].title);
		XCloseDisplay(dpy);
	}
	scan_processes((pid_t)cpid);
	if (!write_snapshot(path)) {
		fprintf(stderr, "charactl: couldn't write %s: %s\n", path,
		        strerror(errno));
		free_processes();
		return 1;
	}
	free_processes();
	return 0;
}

int
main(int argc, char **argv)
{
	char request[4096];
	size_t used = 0;

	if (argc < 2 || !strcmp(argv[1], "-h") || !strcmp(argv[1], "--help")) {
		usage(argc < 2 ? stderr : stdout, argv[0]);
		return argc < 2 ? 1 : 0;
	}
	if (!strcmp(argv[1], "snapshot")) {
		if (argc != 4) {
			fprintf(stderr, "usage: %s snapshot <path> <compositor-pid>\n",
			        argv[0]);
			return 1;
		}
		return snapshot(argv[2], argv[3]);
	}
	for (int i = 1; i < argc; ++i) {
		int n = snprintf(request + used, sizeof(request) - used, "%s%s",
		                 i > 1 ? " " : "", argv[i]);
		if (n < 0 || (size_t)n >= sizeof(request) - used) {
			fprintf(stderr, "charactl: command is too long\n");
			return 1;
		}
		used += (size_t)n;
	}
	request[used++] = '\n';
	request[used] = '\0';

	int fd = connect_compositor();
	if (fd < 0) {
		fprintf(stderr, "charactl: %s: %s\n", socket_path(),
		        strerror(errno));
		return 1;
	}
	if (send_request(fd, request) < 0) {
		fprintf(stderr, "charactl: %s\n", strerror(errno));
		close(fd);
		return 1;
	}
	char reply[8192];
	if (read_reply(fd, reply, sizeof(reply)) < 0) {
		fprintf(stderr, "charactl: %s\n", strerror(errno));
		close(fd);
		return 1;
	}
	close(fd);

	if (reply_ok(reply)) {
		const char *body = reply_body(reply);
		if (*body)
			printf("%s\n", body);
		return 0;
	}
	if (!strncmp(reply, "error", 5)) {
		const char *body = reply + 5;
		if (*body == ' ')
			++body;
		fprintf(stderr, "charactl: %s\n", *body ? body : "failed");
		return 1;
	}
	fprintf(stderr, "charactl: no reply from charaWC\n");
	return 1;
}
