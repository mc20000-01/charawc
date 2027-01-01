/* Built-in screenshot: capture the active monitor, optional two-click
 * region crop, then an action menu for clipboard, file save and file drag.
 * Pure naming, crop and card layout live in Blood. */
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <cairo/cairo.h>
#include <librsvg/rsvg.h>
#include <pango/pangocairo.h>
#include <linux/input-event-codes.h>
#include <xkbcommon/xkbcommon-keysyms.h>
#include <xkbcommon/xkbcommon.h>

#include "config.h"
#include "shot.h"
#include "chara_blood.h"

#define SHOT_MENU_ROWS 7

enum shot_action_flag {
	SHOT_ACT_COPY = 1u << 0,
	SHOT_ACT_SAVE = 1u << 1,
	SHOT_ACT_DRAG = 1u << 2,
};

struct shot_action {
	const char *label;
	unsigned flags;
	const char *icon1;
	const char *icon2;
};

/* Lucide v0.468.0 path data, matching assets/lucide in the repository. */
#define ICON_COPY \
	"<rect width=\"14\" height=\"14\" x=\"8\" y=\"8\" rx=\"2\" ry=\"2\"/>" \
	"<path d=\"M4 16c-1.1 0-2-.9-2-2V4c0-1.1.9-2 2-2h10c1.1 0 2 .9 2 2\"/>"
#define ICON_SAVE \
	"<path d=\"M15.2 3a2 2 0 0 1 1.4.6l3.8 3.8a2 2 0 0 1 .6 1.4V19a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2z\"/>" \
	"<path d=\"M17 21v-7a1 1 0 0 0-1-1H8a1 1 0 0 0-1 1v7\"/>" \
	"<path d=\"M7 3v4a1 1 0 0 0 1 1h7\"/>"
#define ICON_MOUSE \
	"<rect x=\"5\" y=\"2\" width=\"14\" height=\"20\" rx=\"7\"/>" \
	"<path d=\"M12 6v4\"/>"
#define ICON_CHECK \
	"<circle cx=\"12\" cy=\"12\" r=\"10\"/>" \
	"<path d=\"m9 12 2 2 4-4\"/>"

static const struct shot_action shot_actions[SHOT_MENU_ROWS] = {
	{ "Copy", SHOT_ACT_COPY, ICON_COPY, NULL },
	{ "Save", SHOT_ACT_SAVE, ICON_SAVE, NULL },
	{ "Copy and save", SHOT_ACT_COPY | SHOT_ACT_SAVE, ICON_COPY, ICON_SAVE },
	{ "Focus file to mouse", SHOT_ACT_DRAG, ICON_MOUSE, NULL },
	{ "Focus file to mouse + copy", SHOT_ACT_DRAG | SHOT_ACT_COPY,
	  ICON_MOUSE, ICON_COPY },
	{ "Focus file to mouse + save", SHOT_ACT_DRAG | SHOT_ACT_SAVE,
	  ICON_MOUSE, ICON_SAVE },
	{ "All", SHOT_ACT_COPY | SHOT_ACT_SAVE | SHOT_ACT_DRAG, ICON_CHECK, NULL },
};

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
shot_accent(void)
{
	if (config.values.ring_count)
		return config.values.rings[0].focused;
	return 0xfffabd2f;
}

static void
set_argb(cairo_t *cr, uint32_t argb, double alpha)
{
	double a = alpha >= 0 ? alpha : (double)((argb >> 24) & 0xff) / 255.0;
	cairo_set_source_rgba(cr, ((argb >> 16) & 0xff) / 255.0,
	                      ((argb >> 8) & 0xff) / 255.0,
	                      (argb & 0xff) / 255.0, a);
}

static bool
mkdir_p(const char *path)
{
	char buffer[PATH_MAX];
	size_t length = strlen(path);

	if (!length || length >= sizeof(buffer))
		return false;
	memcpy(buffer, path, length + 1);
	for (char *p = buffer + 1; *p; ++p) {
		if (*p != '/')
			continue;
		*p = '\0';
		if (mkdir(buffer, 0755) < 0 && errno != EEXIST)
			return false;
		*p = '/';
	}
	if (mkdir(buffer, 0755) < 0 && errno != EEXIST)
		return false;
	return true;
}

static bool
shot_path(char *path, size_t size)
{
	const char *home = getenv("HOME");
	if (!home || !*home) {
		_wrn("scrshot: HOME is not set");
		return false;
	}
	char dir[PATH_MAX];
	int n = snprintf(dir, sizeof(dir), "%s/Pictures/Screenshots", home);
	if (n < 0 || (size_t)n >= sizeof(dir)) {
		_wrn("scrshot: screenshot folder is too long");
		return false;
	}
	if (!mkdir_p(dir)) {
		_wrn("scrshot: couldn't create %s: %s", dir, strerror(errno));
		return false;
	}
	time_t now = time(NULL);
	struct tm tm;
	if (now == (time_t)-1 || !localtime_r(&now, &tm)) {
		_wrn("scrshot: couldn't read the clock");
		return false;
	}
	uint8_t name[32] = {0};
	int64_t len = blood_shot_name(tm.tm_year + 1900, tm.tm_mon + 1,
	                              tm.tm_mday, tm.tm_hour, tm.tm_min,
	                              tm.tm_sec, name, sizeof(name));
	check_blood("shot_name");
	if (len <= 0) {
		_wrn("scrshot: couldn't build a file name");
		return false;
	}
	name[len] = '\0';
	n = snprintf(path, size, "%s/%s", dir, (const char *)name);
	if (n < 0 || (size_t)n >= size) {
		_wrn("scrshot: screenshot path is too long");
		return false;
	}
	return true;
}

static bool
save_png(uint32_t *pixels, uint32_t width, uint32_t height, const char *path)
{
	if (!pixels || !width || !height || width > INT32_MAX / 4 ||
	    height > INT32_MAX)
		return false;
	if ((size_t)width > SIZE_MAX / height / 4u)
		return false;
	size_t count = (size_t)width * height;
	for (size_t i = 0; i < count; ++i)
		pixels[i] |= 0xFF000000u;
	cairo_surface_t *surface = cairo_image_surface_create_for_data(
	    (unsigned char *)pixels, CAIRO_FORMAT_ARGB32, (int)width, (int)height,
	    (int)(width * 4u));
	if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
		cairo_surface_destroy(surface);
		return false;
	}
	cairo_status_t result = cairo_surface_write_to_png(surface, path);
	cairo_surface_destroy(surface);
	if (result != CAIRO_STATUS_SUCCESS) {
		_wrn("scrshot: couldn't write %s: %s", path,
		     cairo_status_to_string(result));
		return false;
	}
	return true;
}

static void
copy_file_to_clipboard(const char *path, bool remove_after)
{
	char *keep[] = { "sh", "-c", "wl-copy --type image/png < \"$1\"", "chara-shot",
	                 (char *)path, NULL };
	char *drop[] = { "sh", "-c",
	                 "wl-copy --type image/png < \"$1\"; rm -f -- \"$1\"",
	                 "chara-shot", (char *)path, NULL };
	chara_spawn(remove_after ? drop : keep);
}

static void
copy_pixels_to_clipboard(uint32_t *pixels, uint32_t width, uint32_t height)
{
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	if (!runtime || !*runtime)
		runtime = "/tmp";
	char tmp[PATH_MAX];
	int n = snprintf(tmp, sizeof(tmp), "%s/charawc-shot-XXXXXX.png", runtime);
	if (n < 0 || (size_t)n >= sizeof(tmp)) {
		_wrn("scrshot: clipboard path is too long");
		return;
	}
	int fd = mkstemps(tmp, 4);
	if (fd < 0) {
		_wrn("scrshot: couldn't create a clipboard file: %s", strerror(errno));
		return;
	}
	close(fd);
	if (!save_png(pixels, width, height, tmp)) {
		unlink(tmp);
		return;
	}
	copy_file_to_clipboard(tmp, true);
	_inf("scrshot: copied to clipboard");
}

static void
shot_do_action(unsigned flags, uint32_t *pixels, uint32_t width, uint32_t height)
{
	char path[PATH_MAX] = {0};
	bool saved = false;

	if (flags & (SHOT_ACT_SAVE | SHOT_ACT_DRAG)) {
		saved = shot_path(path, sizeof(path)) &&
		        save_png(pixels, width, height, path);
		if (saved)
			_inf("scrshot: saved %s", path);
		else
			_wrn("scrshot: couldn't save the screenshot");
	}
	if (flags & SHOT_ACT_COPY) {
		if (saved) {
			copy_file_to_clipboard(path, false);
			_inf("scrshot: copied to clipboard");
		} else {
			copy_pixels_to_clipboard(pixels, width, height);
		}
	}
	if ((flags & SHOT_ACT_DRAG) && saved) {
		if (swc_drag_file_begin(path))
			_inf("scrshot: dragging %s (click to drop, Esc cancels)", path);
		else
			_wrn("scrshot: couldn't start the file drag");
	}
	free(pixels);
}

/* ------------------------------------------------------------- drawing */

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

static void
shot_font(char *out, size_t size)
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
shot_text(cairo_t *cr, double x, double y, double width, const char *text,
          const char *font, uint32_t color, PangoAlignment align)
{
	PangoLayout *layout = pango_cairo_create_layout(cr);
	PangoFontDescription *description =
	    pango_font_description_from_string(font && *font ? font : "sans-serif 11");
	pango_layout_set_font_description(layout, description);
	pango_layout_set_width(layout, (int)(width * PANGO_SCALE));
	pango_layout_set_alignment(layout, align);
	pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
	pango_layout_set_text(layout, text ? text : "", -1);
	set_argb(cr, color, 1.0);
	cairo_move_to(cr, x, y);
	pango_cairo_show_layout(cr, layout);
	pango_font_description_free(description);
	g_object_unref(layout);
}

static void
lucide_draw(cairo_t *cr, double x, double y, double size, uint32_t color,
            const char *body)
{
	char svg[2048];
	int n = snprintf(svg, sizeof(svg),
	    "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"24\" height=\"24\" "
	    "viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"#%06x\" "
	    "stroke-width=\"1.9\" stroke-linecap=\"round\" stroke-linejoin=\"round\">"
	    "%s</svg>", color & 0x00ffffffu, body);
	if (n <= 0 || (size_t)n >= sizeof(svg))
		return;
	GError *error = NULL;
	RsvgHandle *handle =
	    rsvg_handle_new_from_data((const guint8 *)svg, (gsize)n, &error);
	if (!handle) {
		if (error)
			g_error_free(error);
		return;
	}
	RsvgRectangle viewport = { .x = x, .y = y, .width = size, .height = size };
	rsvg_handle_render_document(handle, cr, &viewport, NULL);
	g_object_unref(handle);
}

static void
shot_draw_action_icon(cairo_t *cr, double x, double y, double height,
                      const struct shot_action *action, uint32_t color)
{
	double slot = 38.0;
	if (action->icon2) {
		double size = 15.0, gap = 2.0;
		double total = size * 2.0 + gap;
		double ix = x + (slot - total) / 2.0;
		double iy = y + (height - size) / 2.0;
		lucide_draw(cr, ix, iy, size, color, action->icon1);
		lucide_draw(cr, ix + size + gap, iy, size, color, action->icon2);
	} else {
		double size = 22.0;
		lucide_draw(cr, x + (slot - size) / 2.0,
		            y + (height - size) / 2.0, size, color, action->icon1);
	}
}

/* --------------------------------------------------------------- state */

/* Two-click region selection uses the compositor overlay box as a preview.
 * swc input-mode callbacks only report presses, so the first click sets one
 * corner and the second click finishes the rectangle. */
static struct {
	bool active, dragging, dimmed;
	struct screen *screen;
	uint32_t *pixels;
	uint32_t width, height;
	int32_t x0, y0, x1, y1;
} shot;

static struct {
	bool active;
	struct screen *screen;
	uint32_t *pixels;
	uint32_t width, height;
	unsigned selected, scroll;
	int32_t geom[11];
	unsigned visible;
	cairo_surface_t *surface;
	int surface_w, surface_h;
} menu;

static void shot_region_key(void *data, uint32_t sym, uint32_t mods);
static void shot_region_motion(void *data, int32_t x, int32_t y);
static void shot_region_button(void *data, uint32_t button);
static void shot_region_cancel(void *data);
static void shot_menu_key(void *data, uint32_t sym, uint32_t mods);
static void shot_menu_motion(void *data, int32_t x, int32_t y);
static void shot_menu_button(void *data, uint32_t button);
static void shot_menu_cancel_cb(void *data);

static void
shot_input_key(void *data, uint32_t sym, uint32_t mods)
{
	if (menu.active)
		shot_menu_key(data, sym, mods);
	else if (shot.active)
		shot_region_key(data, sym, mods);
}

static void
shot_input_motion(void *data, int32_t x, int32_t y)
{
	if (menu.active)
		shot_menu_motion(data, x, y);
	else if (shot.active)
		shot_region_motion(data, x, y);
}

static void
shot_input_button(void *data, uint32_t button)
{
	if (menu.active)
		shot_menu_button(data, button);
	else if (shot.active)
		shot_region_button(data, button);
}

static void
shot_input_cancel(void *data)
{
	if (menu.active)
		shot_menu_cancel_cb(data);
	else if (shot.active)
		shot_region_cancel(data);
}

static const struct swc_input_mode_handler shot_input = {
	.key = shot_input_key,
	.motion = shot_input_motion,
	.button = shot_input_button,
	.cancel = shot_input_cancel,
	.global_keyboard = true,
};

/* ------------------------------------------------------------- region */

/* A dark veil over the screen while choosing the region. The overlay image
 * is drawn below the selection box, so the box stays bright. */
static bool
shot_dim_show(struct screen *screen, uint32_t width, uint32_t height)
{
	if (!width || !height || width > SIZE_MAX / height / 4u)
		return false;
	size_t count = (size_t)width * height;
	uint32_t *dim = malloc(count * sizeof(*dim));
	if (!dim)
		return false;
	for (size_t i = 0; i < count; ++i)
		dim[i] = 0x73000000u;
	bool ok = swc_overlay_image_show(screen->scr, dim, width, height,
	                                 width * 4u);
	free(dim);
	return ok;
}

static void
shot_draw_box(void)
{
	if (!shot.active || !shot.screen)
		return;
	int32_t ox = shot.screen->x, oy = shot.screen->y;
	swc_overlay_set_box(ox + shot.x0, oy + shot.y0,
	                    ox + shot.x1, oy + shot.y1,
	                    shot_accent(), 2);
}

static void
shot_region_release(void)
{
	if (!shot.active)
		return;
	if (shot.dimmed && shot.screen && shot.screen->scr)
		swc_overlay_image_hide(shot.screen->scr);
	swc_overlay_clear();
	free(shot.pixels);
	shot.pixels = NULL;
	shot.screen = NULL;
	shot.active = false;
	shot.dragging = false;
	shot.dimmed = false;
}

static void
shot_region_end(void)
{
	if (!shot.active)
		return;
	shot_region_release();
	if (!menu.active)
		swc_input_mode_end();
}

static void
shot_menu_hide(void)
{
	if (!menu.active)
		return;
	struct screen *screen = menu.screen;
	menu.active = false;
	menu.screen = NULL;
	if (screen && screen->scr)
		swc_overlay_image_hide(screen->scr);
	if (menu.surface) {
		cairo_surface_destroy(menu.surface);
		menu.surface = NULL;
	}
	menu.surface_w = menu.surface_h = 0;
	if (menu.pixels) {
		free(menu.pixels);
		menu.pixels = NULL;
	}
	menu.width = menu.height = 0;
	menu.selected = menu.scroll = 0;
	menu.visible = 0;
}

void
chara_shot_finish(void)
{
	bool mode = shot.active || menu.active;
	if (menu.active)
		shot_menu_hide();
	if (shot.active)
		shot_region_release();
	if (mode)
		swc_input_mode_end();
}

bool
chara_shot_active(void)
{
	return shot.active || menu.active;
}

bool
chara_shot_on_screen(const struct screen *screen)
{
	return (shot.active && shot.screen == screen) ||
	       (menu.active && menu.screen == screen);
}

static void
shot_region_point(int32_t x, int32_t y, int32_t *ox, int32_t *oy)
{
	int32_t lx = x - shot.screen->x;
	int32_t ly = y - shot.screen->y;
	if (lx < 0) lx = 0;
	if (ly < 0) ly = 0;
	if (lx > (int32_t)shot.width) lx = (int32_t)shot.width;
	if (ly > (int32_t)shot.height) ly = (int32_t)shot.height;
	*ox = lx;
	*oy = ly;
}

static bool shot_menu_open(struct screen *screen, uint32_t *pixels,
                           uint32_t width, uint32_t height, bool input_active);
static bool shot_menu_draw(void);
static void shot_menu_choose(unsigned selected);

static void
shot_region_finish_crop(void)
{
	if (!shot.active || !shot.dragging)
		return;
	int32_t rect[4] = {0};
	bool ok = blood_shot_crop(shot.width, shot.height, shot.x0, shot.y0,
	                          shot.x1, shot.y1, rect, 4);
	check_blood("shot_crop");
	if (!ok) {
		shot_region_end();
		return;
	}
	uint32_t cw = (uint32_t)rect[2], ch = (uint32_t)rect[3];
	uint32_t *crop = malloc((size_t)cw * ch * 4u);
	if (!crop) {
		_wrn("scrshot: out of memory for crop");
		shot_region_end();
		return;
	}
	for (uint32_t y = 0; y < ch; ++y) {
		memcpy(crop + (size_t)y * cw,
		       shot.pixels + (size_t)(rect[1] + (int32_t)y) * shot.width +
		           (size_t)rect[0],
		       (size_t)cw * 4u);
	}
	struct screen *screen = shot.screen;
	shot_region_release();
	/* Stay in the same input mode: the second click is still pressed, so a
	 * new swc_input_mode_begin() would be rejected until it is released. */
	if (!shot_menu_open(screen, crop, cw, ch, true)) {
		free(crop);
		swc_input_mode_end();
	}
}

static void
shot_region_key(void *data, uint32_t sym, uint32_t mods)
{
	(void)data;
	(void)mods;
	if (sym == XKB_KEY_Escape)
		shot_region_end();
}

static void
shot_region_motion(void *data, int32_t x, int32_t y)
{
	(void)data;
	if (!shot.active || !shot.dragging || !shot.screen)
		return;
	int32_t lx, ly;
	shot_region_point(wl_fixed_to_int(x), wl_fixed_to_int(y), &lx, &ly);
	shot.x1 = lx;
	shot.y1 = ly;
	shot_draw_box();
}

static void
shot_region_button(void *data, uint32_t button)
{
	(void)data;
	if (!shot.active || !shot.screen)
		return;
	if (button != BTN_LEFT) {
		shot_region_end();
		return;
	}
	int32_t px = 0, py = 0;
	if (!swc_cursor_position(&px, &py))
		return;
	int32_t lx, ly;
	shot_region_point(wl_fixed_to_int(px), wl_fixed_to_int(py), &lx, &ly);
	shot.x1 = lx;
	shot.y1 = ly;
	if (!shot.dragging) {
		shot.x0 = lx;
		shot.y0 = ly;
		shot.dragging = true;
		shot_draw_box();
	} else {
		shot_region_finish_crop();
	}
}

static void
shot_region_cancel(void *data)
{
	(void)data;
	chara_shot_finish();
}

bool
chara_shot_region_begin(void)
{
	if (shot.active || menu.active)
		chara_shot_finish();
	struct screen *screen = chara_active_screen();
	if (!screen || !screen->scr) {
		_wrn("scrshot: no active monitor");
		return false;
	}
	uint32_t *pixels = NULL;
	uint32_t width = 0, height = 0;
	if (!swc_screen_capture(screen->scr, &pixels, &width, &height) ||
	    !pixels) {
		_wrn("scrshot: couldn't capture the monitor");
		return false;
	}
	if (!swc_input_mode_begin(screen->scr, &shot_input, NULL)) {
		_wrn("scrshot: input mode unavailable");
		free(pixels);
		return false;
	}
	shot.active = true;
	shot.dragging = false;
	shot.dimmed = false;
	shot.screen = screen;
	shot.pixels = pixels;
	shot.width = width;
	shot.height = height;
	shot.x0 = shot.y0 = shot.x1 = shot.y1 = 0;
	shot.dimmed = shot_dim_show(screen, width, height);
	return true;
}

/* ------------------------------------------------------------- menu */

static int
shot_menu_row_at(int32_t global_x, int32_t global_y)
{
	if (!menu.active || !menu.screen || !menu.visible)
		return -1;
	int32_t x = global_x - menu.screen->x;
	int32_t y = global_y - menu.screen->y;
	int32_t lx = menu.geom[4], ly = menu.geom[5];
	int32_t lw = menu.geom[6], rh = menu.geom[7];
	if (rh <= 0 || x < lx || x >= lx + lw || y < ly)
		return -1;
	int32_t row = (y - ly) / rh;
	if (row < 0 || (unsigned)row >= menu.visible ||
	    menu.scroll + (unsigned)row >= SHOT_MENU_ROWS)
		return -1;
	return (int)(menu.scroll + (unsigned)row);
}

static bool
shot_menu_inside_card(int32_t global_x, int32_t global_y)
{
	if (!menu.screen)
		return false;
	int32_t x = global_x - menu.screen->x;
	int32_t y = global_y - menu.screen->y;
	return x >= menu.geom[0] && y >= menu.geom[1] &&
	       x < menu.geom[0] + menu.geom[2] &&
	       y < menu.geom[1] + menu.geom[3];
}

static bool
shot_menu_draw(void)
{
	if (!menu.active || !menu.screen || !menu.screen->scr)
		return false;
	int width = (int)menu.screen->scr->geometry.width;
	int height = (int)menu.screen->scr->geometry.height;
	if (width <= 0 || height <= 0)
		return false;
	if (!menu.surface || menu.surface_w != width || menu.surface_h != height) {
		if (menu.surface)
			cairo_surface_destroy(menu.surface);
		menu.surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
		                                          width, height);
		if (cairo_surface_status(menu.surface) != CAIRO_STATUS_SUCCESS) {
			cairo_surface_destroy(menu.surface);
			menu.surface = NULL;
			return false;
		}
		menu.surface_w = width;
		menu.surface_h = height;
	}
	cairo_t *cr = cairo_create(menu.surface);
	if (cairo_status(cr) != CAIRO_STATUS_SUCCESS) {
		cairo_destroy(cr);
		return false;
	}
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_set_source_rgba(cr, 0, 0, 0, 0);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

	if (menu.geom[2] <= 0 || menu.geom[3] <= 0) {
		cairo_destroy(cr);
		return false;
	}

	if (menu.visible > 0) {
		int64_t s = blood_cfg_scroll(menu.selected, menu.scroll,
		                             menu.visible, SHOT_MENU_ROWS);
		check_blood("cfg_scroll");
		if (s > 0)
			menu.scroll = (unsigned)s;
	}

	cairo_set_source_rgba(cr, 0, 0, 0, 0.5);
	cairo_paint(cr);
	double cx = menu.geom[0], cy = menu.geom[1];
	double cw = menu.geom[2], ch = menu.geom[3];
	double lx = menu.geom[4], ly = menu.geom[5];
	double lw = menu.geom[6], rh = menu.geom[7];
	unsigned visible = (unsigned)menu.geom[8];
	double header = menu.geom[9], footer = menu.geom[10];

	rounded_rect(cr, cx, cy, cw, ch, 16);
	set_argb(cr, 0xff0c0c10, 0.96);
	cairo_fill(cr);
	set_argb(cr, shot_accent(), 0.7);
	cairo_set_line_width(cr, 1.0);
	rounded_rect(cr, cx + 0.5, cy + 0.5, cw - 1.0, ch - 1.0, 16);
	cairo_stroke(cr);

	char font[96];
	shot_font(font, sizeof(font));
	shot_text(cr, lx, cy + 8, lw, "Screenshot", font, 0xffffffff,
	          PANGO_ALIGN_LEFT);
	shot_text(cr, lx, cy + 36, lw, "Choose what to do with this capture",
	          font, 0xff8c8392, PANGO_ALIGN_LEFT);

	set_argb(cr, shot_accent(), 0.35);
	cairo_rectangle(cr, lx, cy + header - 1.0, lw, 1.0);
	cairo_fill(cr);

	for (unsigned row = 0; row < visible; ++row) {
		unsigned pos = menu.scroll + row;
		if (pos >= SHOT_MENU_ROWS)
			break;
		double y = ly + (double)row * rh;
		bool selected = pos == menu.selected;
		if (selected) {
			rounded_rect(cr, lx - 4, y + 2, lw + 8, rh - 4, 8);
			set_argb(cr, shot_accent(), 0.24);
			cairo_fill(cr);
		}
		uint32_t color = selected ? 0xffffffff : 0xffc9c0cd;
		shot_draw_action_icon(cr, lx + 8, y + 2, rh - 4,
		                      &shot_actions[pos], color);
		shot_text(cr, lx + 52, y + (rh - 26) / 2.0, lw - 60,
		          shot_actions[pos].label, font,
		          selected ? 0xffffffff : 0xffe6dde8, PANGO_ALIGN_LEFT);
	}
	shot_text(cr, lx, cy + ch - footer + 8, lw,
	          "Up/Down select  ·  Enter choose  ·  Esc close", font,
	          0xff8c8392, PANGO_ALIGN_LEFT);

	uint32_t stride = (uint32_t)cairo_image_surface_get_stride(menu.surface);
	bool shown = swc_overlay_image_show(
	    menu.screen->scr,
	    (const uint32_t *)cairo_image_surface_get_data(menu.surface),
	    (uint32_t)width, (uint32_t)height, stride);
	cairo_destroy(cr);
	return shown;
}

static bool
shot_menu_open(struct screen *screen, uint32_t *pixels, uint32_t width,
               uint32_t height, bool input_active)
{
	if (menu.active || !screen || !screen->scr || !pixels || !width || !height)
		return false;
	memset(menu.geom, 0, sizeof(menu.geom));
	unsigned visible = blood_shot_menu_layout(
	    screen->scr->geometry.width, screen->scr->geometry.height,
	    SHOT_MENU_ROWS, SHOT_MENU_ROWS, menu.geom, 11);
	check_blood("shot_menu_layout");
	if (visible == 0 || menu.geom[2] <= 0 || menu.geom[3] <= 0)
		return false;
	if (!input_active &&
	    !swc_input_mode_begin(screen->scr, &shot_input, NULL))
		return false;
	menu.active = true;
	menu.screen = screen;
	menu.pixels = pixels;
	menu.width = width;
	menu.height = height;
	menu.selected = 0;
	menu.scroll = 0;
	menu.visible = visible;
	if (!shot_menu_draw()) {
		menu.active = false;
		menu.screen = NULL;
		menu.pixels = NULL;
		menu.width = menu.height = 0;
		if (menu.surface) {
			cairo_surface_destroy(menu.surface);
			menu.surface = NULL;
		}
		menu.surface_w = menu.surface_h = 0;
		swc_input_mode_end();
		return false;
	}
	return true;
}

static void
shot_menu_choose(unsigned selected)
{
	if (!menu.active || selected >= SHOT_MENU_ROWS)
		return;
	unsigned flags = shot_actions[selected].flags;
	uint32_t *pixels = menu.pixels;
	uint32_t width = menu.width, height = menu.height;
	menu.pixels = NULL;
	shot_menu_hide();
	swc_input_mode_end();
	shot_do_action(flags, pixels, width, height);
}

static void
shot_menu_key(void *data, uint32_t sym, uint32_t mods)
{
	(void)data;
	if (!menu.active)
		return;
	if (sym == XKB_KEY_Escape) {
		chara_shot_finish();
		return;
	}
	if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
		shot_menu_choose(menu.selected);
		return;
	}
	if (sym == XKB_KEY_Up || sym == XKB_KEY_KP_Up ||
	    (sym == XKB_KEY_p && (mods & SWC_MOD_CTRL))) {
		menu.selected = menu.selected == 0 ? SHOT_MENU_ROWS - 1
		                                   : menu.selected - 1;
		if (!shot_menu_draw())
			chara_shot_finish();
		return;
	}
	if (sym == XKB_KEY_Down || sym == XKB_KEY_KP_Down ||
	    (sym == XKB_KEY_n && (mods & SWC_MOD_CTRL))) {
		menu.selected = (menu.selected + 1) % SHOT_MENU_ROWS;
		if (!shot_menu_draw())
			chara_shot_finish();
		return;
	}
}

static void
shot_menu_motion(void *data, int32_t x, int32_t y)
{
	(void)data;
	if (!menu.active)
		return;
	int row = shot_menu_row_at(wl_fixed_to_int(x), wl_fixed_to_int(y));
	if (row >= 0 && (unsigned)row != menu.selected) {
		menu.selected = (unsigned)row;
		if (!shot_menu_draw())
			chara_shot_finish();
	}
}

static void
shot_menu_button(void *data, uint32_t button)
{
	(void)data;
	if (!menu.active)
		return;
	int32_t px = 0, py = 0;
	if (!swc_cursor_position(&px, &py))
		return;
	int32_t gx = wl_fixed_to_int(px), gy = wl_fixed_to_int(py);
	if (button != BTN_LEFT) {
		chara_shot_finish();
		return;
	}
	int row = shot_menu_row_at(gx, gy);
	if (row >= 0) {
		menu.selected = (unsigned)row;
		shot_menu_choose(menu.selected);
		return;
	}
	if (!shot_menu_inside_card(gx, gy))
		chara_shot_finish();
}

static void
shot_menu_cancel_cb(void *data)
{
	(void)data;
	chara_shot_finish();
}

bool
chara_shot_full(void)
{
	if (shot.active || menu.active)
		chara_shot_finish();
	struct screen *screen = chara_active_screen();
	if (!screen || !screen->scr) {
		_wrn("scrshot: no active monitor");
		return false;
	}
	uint32_t *pixels = NULL;
	uint32_t width = 0, height = 0;
	if (!swc_screen_capture(screen->scr, &pixels, &width, &height) ||
	    !pixels) {
		_wrn("scrshot: couldn't capture the monitor");
		return false;
	}
	if (!shot_menu_open(screen, pixels, width, height, false)) {
		_wrn("scrshot: couldn't show the action menu");
		free(pixels);
		return false;
	}
	return true;
}
