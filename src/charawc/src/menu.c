/* Built-in application menu. Blood parses desktop files, ranks entries,
 * parses Exec, and lays out the card; this file only does file I/O, cairo/
 * pango drawing, input, and spawning. */
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cairo/cairo.h>
#include <pango/pangocairo.h>
#include <linux/input-event-codes.h>
#include <xkbcommon/xkbcommon-keysyms.h>
#include <xkbcommon/xkbcommon.h>

#include "config.h"
#include "menu.h"
#include "chara_blood.h"

#define MENU_MAX_APPS 512
#define MENU_MAX_SEEN 1024
#define MENU_MAX_ARGS 64
#define MENU_MAX_ROWS 10
#define MENU_QUERY_MAX 127

struct menu_app {
	char *name;
	char *exec;
};

static struct {
	bool active;
	struct screen *screen;
	struct menu_app *apps;
	unsigned apps_count;
	uint8_t *names_flat;
	size_t flat_len;
	uint32_t *offsets, *lengths, *order;
	int filtered;
	unsigned selected, scroll;
	char query[MENU_QUERY_MAX + 1];
	size_t qlen;
	int32_t geom[11];
	unsigned visible;
	cairo_surface_t *surface;
	int surface_w, surface_h;
} menu;

static char seen[MENU_MAX_SEEN][NAME_MAX + 1];
static unsigned seen_count;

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

static uint32_t
menu_accent(void)
{
	if (config.values.ring_count)
		return config.values.rings[0].focused;
	return 0xffdfb7eb;
}

static void
set_argb(cairo_t *cr, uint32_t argb, double alpha)
{
	double a = alpha >= 0 ? alpha : (double)((argb >> 24) & 0xff) / 255.0;
	cairo_set_source_rgba(cr, ((argb >> 16) & 0xff) / 255.0,
	                      ((argb >> 8) & 0xff) / 255.0,
	                      (argb & 0xff) / 255.0, a);
}

static void
menu_font(char *out, size_t size)
{
	char family[64] = "sans-serif", points[16] = "11";
	const char *name = config.decoration ? config.decoration->fontname : NULL;
	if (name && *name) {
		const char *colon = strchr(name, ':');
		const char *at = strstr(name, "size=");
		size_t length = colon ? (size_t)(colon - name) : strlen(name);
		if (length && length < sizeof(family)) {
			memcpy(family, name, length);
			family[length] = '\0';
		}
		if (at && at[5]) {
			size_t n = strcspn(at + 5, ",:");
			if (n && n < sizeof(points)) {
				memcpy(points, at + 5, n);
				points[n] = '\0';
			}
		}
	}
	snprintf(out, size, "%s %s", family, points);
}

static void
menu_text(cairo_t *cr, double x, double y, double width, const char *text,
          const char *font, uint32_t color, double alpha, PangoAlignment align)
{
	PangoLayout *layout = pango_cairo_create_layout(cr);
	PangoFontDescription *description =
	    pango_font_description_from_string(font && *font ? font : "sans-serif 11");
	pango_layout_set_font_description(layout, description);
	pango_layout_set_width(layout, (int)(width * PANGO_SCALE));
	pango_layout_set_alignment(layout, align);
	pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
	pango_layout_set_text(layout, text ? text : "", -1);
	set_argb(cr, color, alpha);
	cairo_move_to(cr, x, y);
	pango_cairo_show_layout(cr, layout);
	pango_font_description_free(description);
	g_object_unref(layout);
}

static void
rounded_rect(cairo_t *cr, double x, double y, double w, double h, double r)
{
	if (r > w / 2.0) r = w / 2.0;
	if (r > h / 2.0) r = h / 2.0;
	if (r < 0) r = 0;
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
	cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
	cairo_close_path(cr);
}

/* ------------------------------------------------------------- entries */

static bool
has_suffix(const char *text, const char *suffix)
{
	size_t a = strlen(text), b = strlen(suffix);
	return a >= b && !strcmp(text + a - b, suffix);
}

static bool
seen_add(const char *name)
{
	for (unsigned i = 0; i < seen_count; ++i)
		if (!strcmp(seen[i], name))
			return false;
	if (seen_count >= MENU_MAX_SEEN || strlen(name) > NAME_MAX)
		return true;
	snprintf(seen[seen_count++], NAME_MAX + 1, "%s", name);
	return true;
}

static char *
read_file(const char *path, size_t *length_out)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return NULL;
	struct stat st;
	if (fstat(fd, &st) < 0 || !S_ISREG(st.st_mode) || st.st_size < 0 ||
	    st.st_size > 1024 * 1024) {
		close(fd);
		return NULL;
	}
	size_t length = (size_t)st.st_size;
	char *buffer = malloc(length + 1);
	if (!buffer) {
		close(fd);
		return NULL;
	}
	size_t used = 0;
	while (used < length) {
		ssize_t n = read(fd, buffer + used, length - used);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			break;
		used += (size_t)n;
	}
	close(fd);
	if (used != length) {
		free(buffer);
		return NULL;
	}
	buffer[used] = '\0';
	*length_out = used;
	return buffer;
}

static void
menu_entries_free(void)
{
	if (menu.apps) {
		for (unsigned i = 0; i < menu.apps_count; ++i) {
			free(menu.apps[i].name);
			free(menu.apps[i].exec);
		}
		free(menu.apps);
	}
	free(menu.names_flat);
	free(menu.offsets);
	free(menu.lengths);
	free(menu.order);
	menu.apps = NULL;
	menu.apps_count = 0;
	menu.names_flat = NULL;
	menu.offsets = menu.lengths = menu.order = NULL;
	menu.flat_len = 0;
	menu.filtered = 0;
	menu.selected = menu.scroll = 0;
}

static void
load_dir(const char *dir)
{
	DIR *handle = opendir(dir);
	if (!handle)
		return;
	struct dirent *entry;
	while ((entry = readdir(handle)) && menu.apps_count < MENU_MAX_APPS) {
		const char *base = entry->d_name;
		if (base[0] == '.' || !has_suffix(base, ".desktop"))
			continue;
		if (!seen_add(base))
			continue;
		char path[PATH_MAX];
		int n = snprintf(path, sizeof(path), "%s/%s", dir, base);
		if (n < 0 || (size_t)n >= sizeof(path))
			continue;
		size_t length = 0;
		char *file = read_file(path, &length);
		if (!file)
			continue;
		uint8_t name[256] = {0}, exec[1024] = {0};
		uint32_t lens[2] = {0};
		int32_t rc = blood_menu_desktop_parse(
		    (const uint8_t *)file, length, name, sizeof(name), exec,
		    sizeof(exec), lens, 2);
		check_blood("menu_desktop_parse");
		free(file);
		if (rc != 0)
			continue;
		struct menu_app *grown =
		    realloc(menu.apps, (menu.apps_count + 1) * sizeof(*grown));
		if (!grown)
			break;
		menu.apps = grown;
		char *copy_name = strdup((const char *)name);
		char *copy_exec = strdup((const char *)exec);
		if (!copy_name || !copy_exec) {
			free(copy_name);
			free(copy_exec);
			break;
		}
		menu.apps[menu.apps_count].name = copy_name;
		menu.apps[menu.apps_count].exec = copy_exec;
		++menu.apps_count;
	}
	closedir(handle);
}

static int
app_compare(const void *a, const void *b)
{
	const struct menu_app *left = a, *right = b;
	return strcasecmp(left->name, right->name);
}

static bool
load_entries(void)
{
	seen_count = 0;
	const char *home = getenv("HOME");
	const char *data_home = getenv("XDG_DATA_HOME");
	char dir[PATH_MAX];
	if (data_home && *data_home) {
		snprintf(dir, sizeof(dir), "%s/applications", data_home);
		load_dir(dir);
	} else if (home && *home) {
		snprintf(dir, sizeof(dir), "%s/.local/share/applications", home);
		load_dir(dir);
	}
	const char *data_dirs = getenv("XDG_DATA_DIRS");
	if (!data_dirs || !*data_dirs)
		data_dirs = "/usr/local/share:/usr/share";
	char *copy = strdup(data_dirs);
	if (copy) {
		char *save = NULL;
		for (char *base = strtok_r(copy, ":", &save); base;
		     base = strtok_r(NULL, ":", &save)) {
			if (!*base)
				continue;
			int n = snprintf(dir, sizeof(dir), "%s/applications", base);
			if (n > 0 && (size_t)n < sizeof(dir))
				load_dir(dir);
		}
		free(copy);
	}
	if (menu.apps_count > 1)
		qsort(menu.apps, menu.apps_count, sizeof(*menu.apps), app_compare);

	size_t total = 0;
	for (unsigned i = 0; i < menu.apps_count; ++i)
		total += strlen(menu.apps[i].name);
	uint8_t *flat = malloc(total ? total : 1);
	uint32_t *offsets = calloc(menu.apps_count ? menu.apps_count : 1,
	                           sizeof(*offsets));
	uint32_t *lengths = calloc(menu.apps_count ? menu.apps_count : 1,
	                           sizeof(*lengths));
	uint32_t *order = calloc(menu.apps_count ? menu.apps_count : 1,
	                         sizeof(*order));
	if (!flat || !offsets || !lengths || !order) {
		free(flat);
		free(offsets);
		free(lengths);
		free(order);
		return false;
	}
	size_t at = 0;
	for (unsigned i = 0; i < menu.apps_count; ++i) {
		size_t len = strlen(menu.apps[i].name);
		memcpy(flat + at, menu.apps[i].name, len);
		offsets[i] = (uint32_t)at;
		lengths[i] = (uint32_t)len;
		at += len;
	}
	menu.names_flat = flat;
	menu.flat_len = total;
	menu.offsets = offsets;
	menu.lengths = lengths;
	menu.order = order;
	return true;
}

static void
filter_update(void)
{
	if (menu.apps_count == 0) {
		menu.filtered = 0;
		menu.selected = menu.scroll = 0;
		return;
	}
	int32_t count = blood_menu_filter(
	    menu.names_flat, menu.flat_len, menu.offsets, menu.apps_count,
	    menu.lengths, menu.apps_count, menu.apps_count,
	    (const uint8_t *)menu.query, menu.qlen, menu.order, menu.apps_count);
	check_blood("menu_filter");
	if (count < 0)
		count = 0;
	menu.filtered = count;
	menu.selected = 0;
	menu.scroll = 0;
}

/* ------------------------------------------------------------- drawing */

static void
compute_layout(void)
{
	if (!menu.screen || !menu.screen->scr) {
		menu.visible = 0;
		return;
	}
	menu.visible = blood_menu_layout(
	    menu.screen->scr->geometry.width, menu.screen->scr->geometry.height,
	    (uint32_t)menu.filtered, MENU_MAX_ROWS, menu.geom, 11);
	check_blood("menu_layout");
}

static void
menu_draw(void)
{
	if (!menu.active || !menu.screen || !menu.screen->scr)
		return;
	int width = (int)menu.screen->scr->geometry.width;
	int height = (int)menu.screen->scr->geometry.height;
	if (width <= 0 || height <= 0)
		return;
	if (!menu.surface || menu.surface_w != width || menu.surface_h != height) {
		if (menu.surface)
			cairo_surface_destroy(menu.surface);
		menu.surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
		                                          width, height);
		if (cairo_surface_status(menu.surface) != CAIRO_STATUS_SUCCESS) {
			cairo_surface_destroy(menu.surface);
			menu.surface = NULL;
			chara_menu_cancel();
			return;
		}
		menu.surface_w = width;
		menu.surface_h = height;
	}
	cairo_t *cr = cairo_create(menu.surface);
	if (cairo_status(cr) != CAIRO_STATUS_SUCCESS) {
		cairo_destroy(cr);
		chara_menu_cancel();
		return;
	}
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_set_source_rgba(cr, 0, 0, 0, 0);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

	compute_layout();
	if (menu.geom[2] <= 0 || menu.geom[3] <= 0) {
		cairo_destroy(cr);
		chara_menu_cancel();
		return;
	}

	cairo_set_source_rgba(cr, 0, 0, 0, 0.45);
	cairo_paint(cr);
	double cx = menu.geom[0], cy = menu.geom[1];
	double cw = menu.geom[2], ch = menu.geom[3];
	double lx = menu.geom[4], ly = menu.geom[5];
	double lw = menu.geom[6], rh = menu.geom[7];
	unsigned visible = (unsigned)menu.geom[8];
	double header = menu.geom[9], footer = menu.geom[10];

	if (menu.filtered > 0) {
		if (menu.selected < menu.scroll)
			menu.scroll = menu.selected;
		while (menu.selected >= menu.scroll + visible)
			++menu.scroll;
		if (menu.scroll + visible > (unsigned)menu.filtered)
			menu.scroll = (unsigned)menu.filtered > visible
			                  ? (unsigned)menu.filtered - visible
			                  : 0;
	}

	rounded_rect(cr, cx, cy, cw, ch, 16);
	set_argb(cr, 0xff0c0c10, 0.96);
	cairo_fill(cr);
	set_argb(cr, menu_accent(), 0.7);
	cairo_set_line_width(cr, 1.0);
	rounded_rect(cr, cx + 0.5, cy + 0.5, cw - 1.0, ch - 1.0, 16);
	cairo_stroke(cr);

	char font[96];
	menu_font(font, sizeof(font));
	char search[MENU_QUERY_MAX + 8];
	snprintf(search, sizeof(search), "Run: %s|", menu.query);
	menu_text(cr, lx, cy + (header - 26) / 2.0, lw, search, font,
	          0xffefe7f2, 1.0, PANGO_ALIGN_LEFT);

	/* Header rule. */
	set_argb(cr, menu_accent(), 0.35);
	cairo_rectangle(cr, lx, cy + header - 1.0, lw, 1.0);
	cairo_fill(cr);

	if (menu.filtered == 0) {
		menu_text(cr, lx + 8, ly + (rh - 26) / 2.0, lw - 16,
		          menu.apps_count ? "No matching applications" : "No applications found",
		          font, 0xff9b929f, 1.0, PANGO_ALIGN_LEFT);
	} else {
		for (unsigned row = 0; row < visible; ++row) {
			unsigned pos = menu.scroll + row;
			if (pos >= (unsigned)menu.filtered)
				break;
			uint32_t index = menu.order[pos];
			if (index >= menu.apps_count)
				break;
			double y = ly + (double)row * rh;
			if (pos == menu.selected) {
				rounded_rect(cr, lx - 4, y + 2, lw + 8, rh - 4, 8);
				set_argb(cr, menu_accent(), 0.24);
				cairo_fill(cr);
			}
			menu_text(cr, lx + 8, y + (rh - 26) / 2.0, lw - 16,
			          menu.apps[index].name, font,
			          pos == menu.selected ? 0xffffffff : 0xffe6dde8,
			          1.0, PANGO_ALIGN_LEFT);
		}
	}
	int n = snprintf(search, sizeof(search), "%d result%s  ·  Enter run  ·  Esc close",
	                 menu.filtered, menu.filtered == 1 ? "" : "s");
	if (n > 0)
		menu_text(cr, lx, cy + ch - footer + 6, lw, search, font,
		          0xff8c8392, 1.0, PANGO_ALIGN_LEFT);

	uint32_t stride = (uint32_t)cairo_image_surface_get_stride(menu.surface);
	bool shown = swc_overlay_image_show(
	    menu.screen->scr,
	    (const uint32_t *)cairo_image_surface_get_data(menu.surface),
	    (uint32_t)width, (uint32_t)height, stride);
	cairo_destroy(cr);
	if (!shown)
		chara_menu_cancel();
}

/* --------------------------------------------------------------- input */

static int
row_at(int32_t global_x, int32_t global_y)
{
	if (!menu.active || !menu.screen || menu.filtered == 0 ||
	    menu.visible == 0)
		return -1;
	int32_t x = global_x - menu.screen->x;
	int32_t y = global_y - menu.screen->y;
	int32_t lx = menu.geom[4], ly = menu.geom[5];
	int32_t lw = menu.geom[6], rh = menu.geom[7];
	if (rh <= 0 || x < lx || x >= lx + lw || y < ly)
		return -1;
	int32_t row = (y - ly) / rh;
	if (row < 0 || (unsigned)row >= menu.visible ||
	    (unsigned)row >= (unsigned)menu.filtered)
		return -1;
	return (int)(menu.scroll + (unsigned)row);
}

static bool
inside_card(int32_t global_x, int32_t global_y)
{
	if (!menu.screen)
		return false;
	int32_t x = global_x - menu.screen->x;
	int32_t y = global_y - menu.screen->y;
	return x >= menu.geom[0] && y >= menu.geom[1] &&
	       x < menu.geom[0] + menu.geom[2] &&
	       y < menu.geom[1] + menu.geom[3];
}

static void
launch_selected(void)
{
	if (menu.filtered <= 0 || menu.selected >= (unsigned)menu.filtered)
		return;
	uint32_t index = menu.order[menu.selected];
	if (index >= menu.apps_count)
		return;
	struct menu_app *app = &menu.apps[index];
	uint8_t output[2048] = {0};
	uint32_t offsets[MENU_MAX_ARGS] = {0}, lengths[MENU_MAX_ARGS] = {0};
	int32_t argc = blood_menu_exec_parse(
	    (const uint8_t *)app->exec, strlen(app->exec), output, sizeof(output),
	    offsets, MENU_MAX_ARGS, lengths, MENU_MAX_ARGS, MENU_MAX_ARGS);
	check_blood("menu_exec_parse");
	if (argc <= 0) {
		_wrn("menu: could not parse Exec for %s", app->name);
		return;
	}
	char *argv[MENU_MAX_ARGS + 1];
	int built = 0;
	for (int i = 0; i < argc && i < MENU_MAX_ARGS; ++i) {
		size_t len = lengths[i];
		if (offsets[i] > sizeof(output) || len > sizeof(output) - offsets[i])
			break;
		char *arg = malloc(len + 1);
		if (!arg)
			break;
		memcpy(arg, output + offsets[i], len);
		arg[len] = '\0';
		argv[built++] = arg;
	}
	argv[built] = NULL;
	chara_menu_cancel();
	if (built > 0)
		chara_spawn(argv);
	for (int i = 0; i < built; ++i)
		free(argv[i]);
}

static size_t
utf8_encode(uint32_t cp, char *out)
{
	if (cp < 0x80) {
		out[0] = (char)cp;
		return 1;
	}
	if (cp < 0x800) {
		out[0] = (char)(0xC0 | (cp >> 6));
		out[1] = (char)(0x80 | (cp & 0x3F));
		return 2;
	}
	if (cp < 0x10000) {
		out[0] = (char)(0xE0 | (cp >> 12));
		out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
		out[2] = (char)(0x80 | (cp & 0x3F));
		return 3;
	}
	out[0] = (char)(0xF0 | (cp >> 18));
	out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
	out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
	out[3] = (char)(0x80 | (cp & 0x3F));
	return 4;
}

static void
menu_key(void *data, uint32_t sym, uint32_t mods)
{
	(void)data;
	if (!menu.active)
		return;
	if (sym == XKB_KEY_Escape) {
		chara_menu_cancel();
		return;
	}
	if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
		launch_selected();
		return;
	}
	if (sym == XKB_KEY_Up || sym == XKB_KEY_KP_Up ||
	    (sym == XKB_KEY_p && (mods & SWC_MOD_CTRL))) {
		if (menu.filtered > 0) {
			if (menu.selected == 0)
				menu.selected = (unsigned)menu.filtered - 1;
			else
				--menu.selected;
			menu_draw();
		}
		return;
	}
	if (sym == XKB_KEY_Down || sym == XKB_KEY_KP_Down ||
	    (sym == XKB_KEY_n && (mods & SWC_MOD_CTRL))) {
		if (menu.filtered > 0) {
			++menu.selected;
			if (menu.selected >= (unsigned)menu.filtered)
				menu.selected = 0;
			menu_draw();
		}
		return;
	}
	if (sym == XKB_KEY_BackSpace) {
		while (menu.qlen > 0) {
			--menu.qlen;
			if (((unsigned char)menu.query[menu.qlen] & 0xC0) != 0x80)
				break;
		}
		menu.query[menu.qlen] = '\0';
		filter_update();
		menu_draw();
		return;
	}
	if (mods & (SWC_MOD_CTRL | SWC_MOD_ALT | SWC_MOD_LOGO))
		return;
	if (mods & SWC_MOD_SHIFT) {
		xkb_keysym_t upper = xkb_keysym_to_upper((xkb_keysym_t)sym);
		if (upper)
			sym = (uint32_t)upper;
	}
	uint32_t cp = xkb_keysym_to_utf32((xkb_keysym_t)sym);
	if (cp < 0x20u || cp == 0x7fu)
		return;
	char encoded[4];
	size_t n = utf8_encode(cp, encoded);
	if (menu.qlen + n > MENU_QUERY_MAX)
		return;
	memcpy(menu.query + menu.qlen, encoded, n);
	menu.qlen += n;
	menu.query[menu.qlen] = '\0';
	filter_update();
	menu_draw();
}

static void
menu_motion(void *data, int32_t x, int32_t y)
{
	(void)data;
	if (!menu.active)
		return;
	int32_t gx = wl_fixed_to_int(x), gy = wl_fixed_to_int(y);
	int row = row_at(gx, gy);
	if (row >= 0 && (unsigned)row != menu.selected) {
		menu.selected = (unsigned)row;
		menu_draw();
	}
}

static void
menu_button(void *data, uint32_t button)
{
	(void)data;
	if (!menu.active)
		return;
	int32_t px = 0, py = 0;
	if (!swc_cursor_position(&px, &py))
		return;
	int32_t gx = wl_fixed_to_int(px), gy = wl_fixed_to_int(py);
	if (button != BTN_LEFT) {
		chara_menu_cancel();
		return;
	}
	int row = row_at(gx, gy);
	if (row >= 0) {
		menu.selected = (unsigned)row;
		launch_selected();
		return;
	}
	if (!inside_card(gx, gy))
		chara_menu_cancel();
}

static void
menu_cancel_cb(void *data)
{
	(void)data;
	chara_menu_cancel();
}

static const struct swc_input_mode_handler menu_input = {
	.key = menu_key,
	.motion = menu_motion,
	.button = menu_button,
	.cancel = menu_cancel_cb,
	.global_keyboard = true,
};

bool
chara_menu_active(void)
{
	return menu.active;
}

bool
chara_menu_on_screen(const struct screen *screen)
{
	return menu.active && menu.screen == screen;
}

void
chara_menu_cancel(void)
{
	if (!menu.active)
		return;
	struct screen *screen = menu.screen;
	menu.active = false;
	menu.screen = NULL;
	if (screen && screen->scr)
		swc_overlay_image_hide(screen->scr);
	swc_input_mode_end();
	if (menu.surface) {
		cairo_surface_destroy(menu.surface);
		menu.surface = NULL;
	}
	menu.surface_w = menu.surface_h = 0;
	menu.query[0] = '\0';
	menu.qlen = 0;
	menu_entries_free();
}

bool
chara_menu_begin(void)
{
	if (menu.active) {
		chara_menu_cancel();
		return true;
	}
	struct screen *screen = chara_active_screen();
	if (!screen || !screen->scr || wm.grab.active) {
		_wrn("menu: no active monitor");
		return false;
	}
	menu_entries_free();
	menu.surface_w = menu.surface_h = 0;
	menu.query[0] = '\0';
	menu.qlen = 0;
	if (!load_entries()) {
		menu_entries_free();
		_wrn("menu: out of memory");
		return false;
	}
	memset(menu.geom, 0, sizeof(menu.geom));
	blood_menu_layout(screen->scr->geometry.width,
	                  screen->scr->geometry.height,
	                  (uint32_t)menu.apps_count, MENU_MAX_ROWS, menu.geom, 11);
	check_blood("menu_layout");
	if (menu.geom[2] <= 0 || menu.geom[3] <= 0) {
		menu_entries_free();
		_wrn("menu: monitor is too small");
		return false;
	}
	if (!swc_input_mode_begin(screen->scr, &menu_input, NULL)) {
		menu_entries_free();
		_wrn("menu: input mode unavailable");
		return false;
	}
	menu.active = true;
	menu.screen = screen;
	filter_update();
	menu_draw();
	return menu.active;
}
