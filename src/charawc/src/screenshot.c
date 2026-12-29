/* Built-in screenshot: capture the active monitor, save PNG, optional
 * two-click region crop. Pure naming and crop geometry live in Blood. */
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include <cairo/cairo.h>
#include <linux/input-event-codes.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include "config.h"
#include "shot.h"
#include "chara_blood.h"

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

bool
chara_shot_full(char *path, size_t size)
{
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
	bool ok = shot_path(path, size) && save_png(pixels, width, height, path);
	free(pixels);
	if (ok)
		_inf("scrshot: saved %s", path);
	return ok;
}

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
shot_region_end(void)
{
	if (!shot.active)
		return;
	if (shot.dimmed && shot.screen && shot.screen->scr)
		swc_overlay_image_hide(shot.screen->scr);
	swc_overlay_clear();
	swc_input_mode_end();
	free(shot.pixels);
	shot.pixels = NULL;
	shot.screen = NULL;
	shot.active = false;
	shot.dragging = false;
	shot.dimmed = false;
}

void
chara_shot_finish(void)
{
	shot_region_end();
}

bool
chara_shot_region_active(void)
{
	return shot.active;
}

bool
chara_shot_on_screen(const struct screen *screen)
{
	return shot.active && shot.screen == screen;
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
	char path[PATH_MAX];
	ok = shot_path(path, sizeof(path)) && save_png(crop, cw, ch, path);
	free(crop);
	if (ok)
		_inf("scrshot: saved %s", path);
	shot_region_end();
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
	shot_region_end();
}

static const struct swc_input_mode_handler shot_region_input = {
	.key = shot_region_key,
	.motion = shot_region_motion,
	.button = shot_region_button,
	.cancel = shot_region_cancel,
	.global_keyboard = true,
};

bool
chara_shot_region_begin(void)
{
	if (shot.active)
		shot_region_end();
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
	if (!swc_input_mode_begin(screen->scr, &shot_region_input, NULL)) {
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
