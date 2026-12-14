/*
 * A configuration for the machine charaWC is running on.
 *
 * Two things in a default configuration are guesses: where the monitors are,
 * and which terminal to bind. Both are knowable before starting a session --
 * the kernel lists connected connectors in /sys/class/drm, and the terminal is
 * whatever executable is installed -- so `charawc --gen-config` writes a file
 * with those filled in instead of leaving the user to find out.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "genconfig.h"

#define MAX_MONITORS 8

struct monitor {
	char name[64];
	uint32_t width;
	bool builtin;
};

/* Write a Lua string literal, quoting what cannot appear bare. */
static void
lua_string(FILE *out, const char *text)
{
	fputc('"', out);
	for (const unsigned char *p = (const unsigned char *)text; *p; ++p) {
		switch (*p) {
		case '\\': fputs("\\\\", out); break;
		case '"':  fputs("\\\"", out); break;
		case '\n': fputs("\\n", out); break;
		case '\t': fputs("\\t", out); break;
		default:
			if (*p < 0x20 || *p == 0x7f)
				fprintf(out, "\\%03u", *p);
			else
				fputc(*p, out);
			break;
		}
	}
	fputc('"', out);
}

/* First line of a file, without its newline. */
static bool
first_line(const char *path, char *out, size_t size)
{
	FILE *file = fopen(path, "r");
	bool ok;

	if (!file)
		return false;
	ok = fgets(out, size, file) != NULL;
	fclose(file);
	if (!ok)
		return false;
	out[strcspn(out, "\r\n")] = '\0';
	return true;
}

static bool
already_listed(const struct monitor *monitors, unsigned n, const char *name)
{
	for (unsigned i = 0; i < n; ++i)
		if (!strcmp(monitors[i].name, name))
			return true;
	return false;
}

static void
add_monitor(struct monitor *monitors, unsigned *n, const char *dir,
            const char *name)
{
	struct monitor monitor = { .width = 1920 };
	char path[512], text[256], mode[64];
	unsigned width, height;

	if (*n >= MAX_MONITORS || already_listed(monitors, *n, name))
		return;
	snprintf(monitor.name, sizeof(monitor.name), "%s", name);
	monitor.builtin = !strncmp(name, "eDP", 3) || !strncmp(name, "LVDS", 4) ||
	                  !strncmp(name, "DSI", 3);
	/* The first advertised mode is the preferred one, and it is what the
	 * monitor will come up in unless wlr-randr says otherwise. Its width
	 * is all the generator needs to place the next monitor beside it. */
	snprintf(path, sizeof(path), "%s/modes", dir);
	if (first_line(path, mode, sizeof(mode)) &&
	    sscanf(mode, "%ux%u", &width, &height) == 2 && width > 0 &&
	    width <= 16384)
		monitor.width = width;
	snprintf(path, sizeof(path), "%s/status", dir);
	if (!first_line(path, text, sizeof(text)) || strcmp(text, "connected"))
		return;
	monitors[*n] = monitor;
	++*n;
}

/* Connected connectors, built-in panel first so it becomes the left screen. */
static unsigned
find_monitors(struct monitor *monitors)
{
	DIR *drm = opendir("/sys/class/drm");
	struct dirent *entry;
	unsigned n = 0;

	if (!drm)
		return 0;
	while ((entry = readdir(drm))) {
		const char *name = entry->d_name;
		const char *connector;
		char dir[512];

		if (strncmp(name, "card", 4) || !(connector = strchr(name, '-')))
			continue;
		++connector;
		snprintf(dir, sizeof(dir), "/sys/class/drm/%s", name);
		add_monitor(monitors, &n, dir, connector);
	}
	closedir(drm);

	/* Stable order: the built-in panel first, then by connector name. */
	for (unsigned i = 1; i < n; ++i) {
		struct monitor current = monitors[i];
		unsigned at = i;

		while (at > 0 &&
		       ((current.builtin && !monitors[at - 1].builtin) ||
		        (current.builtin == monitors[at - 1].builtin &&
		         strcmp(current.name, monitors[at - 1].name) < 0))) {
			monitors[at] = monitors[at - 1];
			--at;
		}
		monitors[at] = current;
	}
	return n;
}

static bool
executable_on_path(const char *name)
{
	const char *path = getenv("PATH");
	char *copy, *part, *save = NULL;

	if (!path || !*path)
		return false;
	copy = strdup(path);
	if (!copy)
		return false;
	for (part = strtok_r(copy, ":", &save); part;
	     part = strtok_r(NULL, ":", &save)) {
		char candidate[1024];

		snprintf(candidate, sizeof(candidate), "%s/%s",
		         *part ? part : ".", name);
		if (access(candidate, X_OK) == 0) {
			free(copy);
			return true;
		}
	}
	free(copy);
	return false;
}

static const char *
find_terminal(void)
{
	static const char *const known[] = {
		"foot", "kitty", "alacritty", "wezterm", "org.wezfurlong.wezterm",
		"ghostty", "xterm", "st",
	};
	const char *configured = getenv("TERMINAL");

	if (configured && *configured && !strpbrk(configured, " \t") &&
	    executable_on_path(configured))
		return configured;
	for (size_t i = 0; i < sizeof(known) / sizeof(*known); ++i)
		if (executable_on_path(known[i]))
			return known[i];
	return "foot";
}

static void
write_config(FILE *out)
{
	struct monitor monitors[MAX_MONITORS];
	unsigned count = find_monitors(monitors);
	const char *terminal = find_terminal();
	int32_t x = 0;

	fputs(
		"-- charaWC configuration, generated for this machine by\n"
		"-- `charawc --gen-config`. Edit it freely; CONFIG.md documents\n"
		"-- every setting.\n"
		"--\n"
		"-- Super+Shift+R reloads it in place. A file that does not parse\n"
		"-- is reported and the running configuration is kept.\n"
		"\n"
		"return {\n"
		"\tmod = \"logo\", -- Super/Windows key; also \"alt\" or \"ctrl+alt\"\n"
		"\n", out);

	if (count) {
		fputs("\t-- Connected monitors, left to right, as found in\n"
		      "\t-- /sys/class/drm. Move or rename them here if the\n"
		      "\t-- session comes up in a different arrangement.\n"
		      "\tmonitors = {\n", out);
		for (unsigned i = 0; i < count; ++i) {
			fputs("\t\t{ name = ", out);
			lua_string(out, monitors[i].name);
			fprintf(out, ", x = %d, y = 0 },\n", (int)x);
			x += (int32_t)monitors[i].width;
		}
		fputs("\t},\n\n", out);
	}

	fputs(
		"\t-- The built-in login screen: the wallpaper is loaded, then\n"
		"\t-- nothing else starts until PAM accepts your password. Set\n"
		"\t-- enabled = false to start straight into the desktop.\n"
		"\tlogin = { enabled = true, pam_service = \"login\" },\n"
		"\n"
		"\tappearance = {\n"
		"\t\trings = {\n"
		"\t\t\t{ width = 2, focused = \"#b8dfb7eb\", unfocused = \"#b82a2633\" },\n"
		"\t\t},\n"
		"\t\twallpaper = { background = \"#0c0c0e\" },\n"
		"\t},\n"
		"\n"
		"\t-- Scrolling columns: new windows open to the right and the\n"
		"\t-- wheel moves the view. Switch this workspace to another\n"
		"\t-- layout at runtime with tile_layout_next.\n"
		"\ttiling = {\n"
		"\t\tenabled = true,\n"
		"\t\tlayout = \"scrolling\",\n"
		"\t\tgaps = { inner = 6, outer = 6 },\n"
		"\t\tsmart_gaps = true,\n"
		"\t\tscrolling = { width = 50 },\n"
		"\t},\n"
		"\n"
		"\t-- Wheel/touchpad speed (100 is libinput's own) and touchpad\n"
		"\t-- swipes: fingers needed, and pixels to change workspace.\n"
		"\tinput = { scroll_factor = 50, swipe_fingers = 3, swipe_threshold = 90 },\n"
		"\n"
		"\tbindings = {\n"
		"\t\t{ key = \"mod+Return\", spawn = { ", out);
	lua_string(out, terminal);
	fputs(
		" } },\n"
		"\t\t{ key = \"mod+q\", action = \"close\" },\n"
		"\t\t{ key = \"mod+space\", action = \"tile_layout_next\" },\n"
		"\t\t{ key = \"mod+h\", action = \"focus_left\" },\n"
		"\t\t{ key = \"mod+l\", action = \"focus_right\" },\n"
		"\t\t{ key = \"mod+shift+h\", action = \"tile_move_left\" },\n"
		"\t\t{ key = \"mod+shift+l\", action = \"tile_move_right\" },\n"
		"\t\t{ key = \"mod+f\", action = \"maximize\" },\n"
		"\t\t{ key = \"mod+shift+r\", action = \"reload\" },\n"
		"\t\t{ key = \"mod+shift+e\", action = \"quit\" },\n"
		"\t},\n"
		"}\n", out);
}

bool
chara_gen_config_write(const char *path)
{
	char *text = NULL;
	size_t length = 0;
	FILE *out;
	int fd;
	bool ok = true;

	if (!path || !*path) {
		errno = EINVAL;
		return false;
	}
	/* The configuration directory may not exist yet on a first run. */
	const char *slash = strrchr(path, '/');
	if (slash && slash != path) {
		char *dir = strndup(path, (size_t)(slash - path));

		if (!dir)
			return false;
		if (mkdir(dir, 0755) < 0 && errno != EEXIST) {
			free(dir);
			return false;
		}
		free(dir);
	}
	out = open_memstream(&text, &length);
	if (!out) {
		errno = ENOMEM;
		return false;
	}
	write_config(out);
	if (fclose(out) != 0) {
		free(text);
		errno = EIO;
		return false;
	}

	fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
	if (fd < 0) {
		free(text);
		return false;   /* errno is EEXIST for an existing file */
	}
	for (size_t written = 0; written < length; ) {
		ssize_t n = write(fd, text + written, length - written);

		if (n < 0) {
			if (errno == EINTR)
				continue;
			ok = false;
			break;
		}
		written += (size_t)n;
	}
	if (close(fd) != 0)
		ok = false;
	if (!ok)
		unlink(path);
	free(text);
	return ok;
}
