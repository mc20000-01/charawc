/* Built-in configuration editor. Blood handles value validation, choice
 * cycling, Lua quoting, list scrolling and card layout; this file only does
 * Lua loading/saving, cairo/pango drawing, and input. */
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>

#include <cairo/cairo.h>
#include <pango/pangocairo.h>
#include <linux/input-event-codes.h>
#include <xkbcommon/xkbcommon-keysyms.h>
#include <xkbcommon/xkbcommon.h>

#include "config.h"
#include "config_lua.h"
#include "cfgeditor.h"
#include "chara_blood.h"

#define CFG_VALUE_MAX 512
#define CFG_MAX_FIELDS 64
#define CFG_MAX_ROWS 12

enum cfg_kind { CFG_BOOL, CFG_INT, CFG_STRING, CFG_CHOICE, CFG_COLOR };

struct cfg_field_def {
	const char *path;
	const char *label;
	enum cfg_kind kind;
	int32_t min, max;
	const char *const *choices;
	const char *def;
};

static const char *const cfg_layouts[] = {
	"master", "columns", "rows", "grid", "monocle", "scrolling", NULL,
};
static const char *const cfg_sides[] = { "left", "right", "top", "bottom", NULL };
static const char *const cfg_inserts[] = { "after_focus", "end", "start", NULL };
static const char *const cfg_wallpaper_modes[] = { "fill", "fit", "center", NULL };
static const char *const cfg_buttons_styles[] = { "classic", "circles", NULL };
static const char *const cfg_buttons_sides[] = { "left", "right", NULL };
static const char *const cfg_title_positions[] = { "left", "center", "right", NULL };
static const char *const cfg_fullscreen_actions[] = { "fullscreen", "maximize", NULL };
static const char *const cfg_bar_positions[] = { "top", "bottom", NULL };

static const struct cfg_field_def field_defs[] = {
	{ "mod", "Modifier key", CFG_STRING, 0, 0, NULL, "logo" },
	{ "raise_on_hover", "Raise on hover", CFG_BOOL, 0, 0, NULL, "false" },
	{ "fullscreen_follows_client", "Fullscreen follows client", CFG_BOOL, 0, 0, NULL, "false" },
	{ "tiling.enabled", "Tiling enabled", CFG_BOOL, 0, 0, NULL, "false" },
	{ "tiling.layout", "Tiling layout", CFG_CHOICE, 0, 0, cfg_layouts, "master" },
	{ "tiling.gaps.inner", "Inner gap", CFG_INT, 0, 512, NULL, "6" },
	{ "tiling.gaps.outer", "Outer gap", CFG_INT, 0, 512, NULL, "6" },
	{ "tiling.smart_gaps", "Smart gaps", CFG_BOOL, 0, 0, NULL, "true" },
	{ "tiling.master.count", "Master count", CFG_INT, 1, 64, NULL, "1" },
	{ "tiling.master.ratio", "Master ratio (%)", CFG_INT, 5, 95, NULL, "55" },
	{ "tiling.master.side", "Master side", CFG_CHOICE, 0, 0, cfg_sides, "left" },
	{ "tiling.insert", "Insert position", CFG_CHOICE, 0, 0, cfg_inserts, "after_focus" },
	{ "tiling.drag_swaps", "Drag swaps windows", CFG_BOOL, 0, 0, NULL, "true" },
	{ "input.scroll_factor", "Scroll factor (%)", CFG_INT, 5, 2000, NULL, "50" },
	{ "input.swipe_fingers", "Swipe fingers", CFG_INT, 0, 5, NULL, "3" },
	{ "input.swipe_threshold", "Swipe threshold", CFG_INT, 10, 4000, NULL, "90" },
	{ "appearance.wallpaper.path", "Wallpaper path", CFG_STRING, 0, 0, NULL, "" },
	{ "appearance.wallpaper.mode", "Wallpaper mode", CFG_CHOICE, 0, 0, cfg_wallpaper_modes, "fill" },
	{ "appearance.wallpaper.background", "Wallpaper background", CFG_COLOR, 0, 0, NULL, "#000000" },
	{ "appearance.opacity", "Window opacity (%)", CFG_INT, 0, 100, NULL, "100" },
	{ "appearance.cornerRadius", "Corner radius", CFG_INT, 0, 32, NULL, "10" },
	{ "appearance.shadowSize", "Shadow size", CFG_INT, 0, 64, NULL, "0" },
	{ "appearance.shadowColor", "Shadow color", CFG_COLOR, 0, 0, NULL, "#000000" },
	{ "appearance.font", "Font", CFG_STRING, 0, 0, NULL, "Sarasa Mono J Nerd Font:size=10" },
	{ "appearance.fontFallback", "Fallback font", CFG_STRING, 0, 0, NULL, "Symbols Nerd Font Mono" },
	{ "appearance.titlebar.enabled", "Titlebar enabled", CFG_BOOL, 0, 0, NULL, "true" },
	{ "appearance.titlebar.height", "Titlebar height", CFG_INT, 16, 128, NULL, "24" },
	{ "appearance.titlebar.padding", "Titlebar padding", CFG_INT, 0, 64, NULL, "8" },
	{ "appearance.titlebar.buttons_style", "Titlebar buttons style", CFG_CHOICE, 0, 0, cfg_buttons_styles, "classic" },
	{ "appearance.titlebar.buttons_position", "Titlebar buttons side", CFG_CHOICE, 0, 0, cfg_buttons_sides, "right" },
	{ "appearance.titlebar.title_position", "Titlebar title position", CFG_CHOICE, 0, 0, cfg_title_positions, "center" },
	{ "appearance.titlebar.fullscreen_action", "Fullscreen button action", CFG_CHOICE, 0, 0, cfg_fullscreen_actions, "maximize" },
	{ "appearance.titlebar.focused.background", "Focused titlebar background", CFG_COLOR, 0, 0, NULL, "#0c0c0e" },
	{ "appearance.titlebar.focused.foreground", "Focused titlebar text", CFG_COLOR, 0, 0, NULL, "#efe7f2" },
	{ "appearance.titlebar.unfocused.background", "Unfocused titlebar background", CFG_COLOR, 0, 0, NULL, "#000000" },
	{ "appearance.titlebar.unfocused.foreground", "Unfocused titlebar text", CFG_COLOR, 0, 0, NULL, "#be97c6" },
	{ "appearance.cursor.theme", "Cursor theme", CFG_STRING, 0, 0, NULL, "" },
	{ "appearance.cursor.size", "Cursor size", CFG_INT, 1, 256, NULL, "24" },
	{ "bar.enabled", "Bar enabled", CFG_BOOL, 0, 0, NULL, "false" },
	{ "bar.position", "Bar position", CFG_CHOICE, 0, 0, cfg_bar_positions, "top" },
	{ "bar.layer", "Bar layer", CFG_CHOICE, 0, 0, cfg_bar_positions, "top" },
	{ "bar.height", "Bar height", CFG_INT, 16, 128, NULL, "24" },
	{ "bar.exclusive", "Bar reserves space", CFG_BOOL, 0, 0, NULL, "true" },
	{ "bar.background", "Bar background", CFG_COLOR, 0, 0, NULL, "#0c0c0e" },
	{ "bar.foreground", "Bar foreground", CFG_COLOR, 0, 0, NULL, "#efe7f2" },
	{ "bar.accent", "Bar accent", CFG_COLOR, 0, 0, NULL, "#dfb7eb" },
	{ "bar.muted", "Bar muted", CFG_COLOR, 0, 0, NULL, "#be97c6" },
	{ "bar.font", "Bar font", CFG_STRING, 0, 0, NULL, "monospace 10" },
	{ "bar.padding", "Bar padding", CFG_INT, 0, 128, NULL, "8" },
	{ "bar.spacing", "Bar spacing", CFG_INT, 0, 128, NULL, "8" },
};

struct cfg_out {
	char *data;
	size_t len, cap;
	bool failed;
};

struct cfg_field_state {
	const struct cfg_field_def *def;
	char value[CFG_VALUE_MAX];
	char initial[CFG_VALUE_MAX];
	bool dirty;
};

static struct {
	bool active;
	struct screen *screen;
	lua_State *L;
	struct config_lua_budget budget;
	char *path;
	struct cfg_field_state fields[CFG_MAX_FIELDS];
	unsigned field_count;
	unsigned selected, scroll;
	bool editing;
	char edit[CFG_VALUE_MAX];
	size_t edit_len;
	char message[160];
	int32_t geom[11];
	unsigned visible;
	cairo_surface_t *surface;
	int surface_w, surface_h;
} editor;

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
editor_accent(void)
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
editor_font(char *out, size_t size)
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
editor_text(cairo_t *cr, double x, double y, double width, const char *text,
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

/* ------------------------------------------------------------- Lua load */

static int
editor_getenv(lua_State *L)
{
	const char *name = luaL_checkstring(L, 1);
	const char *value = getenv(name);
	if (value)
		lua_pushstring(L, value);
	else
		lua_pushnil(L);
	return 1;
}

static bool
read_source(const char *path, char **source_out, size_t *length_out)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
	struct stat st;
	if (fd < 0) {
		_wrn("cfgeditor: %s: %s", path, strerror(errno));
		return false;
	}
	if (fstat(fd, &st) < 0 || !S_ISREG(st.st_mode) || st.st_size < 0 ||
	    st.st_size > 4 * 1024 * 1024) {
		_wrn("cfgeditor: %s: expected a regular file of at most 4 MiB", path);
		close(fd);
		return false;
	}
	size_t length = (size_t)st.st_size;
	char *source = malloc(length + 1);
	if (!source) {
		close(fd);
		return false;
	}
	size_t used = 0;
	while (used < length) {
		ssize_t n = read(fd, source + used, length - used);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			break;
		used += (size_t)n;
	}
	struct stat after;
	bool stable = fstat(fd, &after) == 0 && after.st_size == st.st_size &&
	              after.st_mtim.tv_sec == st.st_mtim.tv_sec &&
	              after.st_mtim.tv_nsec == st.st_mtim.tv_nsec;
	close(fd);
	if (used != length || !stable) {
		_wrn("cfgeditor: %s changed while reading", path);
		free(source);
		return false;
	}
	source[length] = '\0';
	*source_out = source;
	*length_out = length;
	return true;
}

static bool
load_root(lua_State *L, const char *path, const char *source, size_t length)
{
	const struct { const char *name; lua_CFunction open; } libs[] = {
		{ "_G", luaopen_base }, { "table", luaopen_table },
		{ "string", luaopen_string }, { "math", luaopen_math },
	};
	for (size_t i = 0; i < sizeof(libs) / sizeof(*libs); ++i) {
		luaL_requiref(L, libs[i].name, libs[i].open, 1);
		lua_pop(L, 1);
	}
	config_lua_protect_calls(L);
	lua_pushnil(L); lua_setglobal(L, "dofile");
	lua_pushnil(L); lua_setglobal(L, "loadfile");
	lua_pushnil(L); lua_setglobal(L, "load");
	lua_newtable(L);
	lua_pushcfunction(L, editor_getenv);
	lua_setfield(L, -2, "getenv");
	lua_setglobal(L, "os");
	config_lua_open_palette(L, path);

	lua_pushfstring(L, "@%s", path);
	if (luaL_loadbufferx(L, source, length, lua_tostring(L, -1), "t") != LUA_OK) {
		_wrn("cfgeditor: %s: %s", path, lua_tostring(L, -1));
		lua_pop(L, 2);
		return false;
	}
	lua_remove(L, -2);
	if (lua_pcall(L, 0, 1, 0) != LUA_OK) {
		_wrn("cfgeditor: %s: %s", path, lua_tostring(L, -1));
		lua_pop(L, 1);
		return false;
	}
	if (!lua_istable(L, -1)) {
		_wrn("cfgeditor: %s did not return a table", path);
		lua_pop(L, 1);
		return false;
	}
	lua_setfield(L, LUA_REGISTRYINDEX, "chara.cfg.root");
	return true;
}

/* Push the value at a dot-separated path, or nil when a step is missing.
 * Always leaves exactly one value on the stack. */
static bool
push_path(lua_State *L, const char *path)
{
	lua_getfield(L, LUA_REGISTRYINDEX, "chara.cfg.root");
	if (!lua_istable(L, -1)) {
		lua_pop(L, 1);
		lua_pushnil(L);
		return false;
	}
	const char *p = path;
	for (;;) {
		const char *dot = strchr(p, '.');
		size_t len = dot ? (size_t)(dot - p) : strlen(p);
		char key[96];
		if (len == 0 || len >= sizeof(key)) {
			lua_pop(L, 1);
			lua_pushnil(L);
			return false;
		}
		memcpy(key, p, len);
		key[len] = '\0';
		lua_getfield(L, -1, key);
		lua_remove(L, -2);
		if (!dot)
			break;
		if (!lua_istable(L, -1)) {
			lua_pop(L, 1);
			lua_pushnil(L);
			return false;
		}
		p = dot + 1;
	}
	if (lua_isnil(L, -1))
		return false;
	return true;
}

static void
field_from_lua(struct cfg_field_state *fs)
{
	lua_State *L = editor.L;
	const struct cfg_field_def *d = fs->def;
	bool have = push_path(L, d->path);
	if (!have || lua_isnil(L, -1)) {
		snprintf(fs->value, sizeof(fs->value), "%s", d->def);
	} else {
		switch (d->kind) {
		case CFG_BOOL:
			snprintf(fs->value, sizeof(fs->value), "%s",
			         lua_toboolean(L, -1) ? "true" : "false");
			break;
		case CFG_INT:
			if (lua_isnumber(L, -1))
				snprintf(fs->value, sizeof(fs->value), "%lld",
				         (long long)lua_tointeger(L, -1));
			else
				snprintf(fs->value, sizeof(fs->value), "%s", d->def);
			break;
		case CFG_STRING:
		case CFG_CHOICE:
		case CFG_COLOR:
			if (lua_type(L, -1) == LUA_TSTRING)
				snprintf(fs->value, sizeof(fs->value), "%s",
				         lua_tostring(L, -1));
			else
				snprintf(fs->value, sizeof(fs->value), "%s", d->def);
			break;
		}
	}
	lua_pop(L, 1);
	snprintf(fs->initial, sizeof(fs->initial), "%s", fs->value);
	fs->dirty = false;
}

/* Set one field on the Lua root table, creating missing intermediate tables. */
static bool
set_path(lua_State *L, const struct cfg_field_state *fs)
{
	const struct cfg_field_def *d = fs->def;
	lua_getfield(L, LUA_REGISTRYINDEX, "chara.cfg.root");
	if (!lua_istable(L, -1)) {
		lua_pop(L, 1);
		return false;
	}
	const char *p = d->path;
	for (;;) {
		const char *dot = strchr(p, '.');
		size_t len = dot ? (size_t)(dot - p) : strlen(p);
		char key[96];
		if (len == 0 || len >= sizeof(key)) {
			lua_pop(L, 1);
			return false;
		}
		memcpy(key, p, len);
		key[len] = '\0';
		if (!dot) {
			if (d->kind == CFG_BOOL) {
				lua_pushboolean(L, !strcmp(fs->value, "true"));
			} else if (d->kind == CFG_INT) {
				int32_t v = 0;
				blood_cfg_int_parse((const uint8_t *)fs->value,
				                    strlen(fs->value), &v, 1);
				check_blood("cfg_int_parse");
				lua_pushinteger(L, v);
			} else {
				lua_pushstring(L, fs->value);
			}
			lua_setfield(L, -2, key);
			lua_pop(L, 1);
			return true;
		}
		lua_getfield(L, -1, key);
		if (!lua_istable(L, -1)) {
			lua_pop(L, 1);
			lua_newtable(L);
			lua_pushvalue(L, -1);
			lua_setfield(L, -3, key);
		}
		lua_remove(L, -2);
		p = dot + 1;
	}
}

/* ------------------------------------------------------------- Lua save */

static void
out_append(struct cfg_out *o, const void *data, size_t length)
{
	if (o->failed || length == 0)
		return;
	if (o->len + length + 1 > o->cap) {
		size_t cap = o->cap ? o->cap : 8192;
		while (cap < o->len + length + 1) {
			if (cap > SIZE_MAX / 2) {
				o->failed = true;
				return;
			}
			cap *= 2;
		}
		char *grown = realloc(o->data, cap);
		if (!grown) {
			o->failed = true;
			return;
		}
		o->data = grown;
		o->cap = cap;
	}
	memcpy(o->data + o->len, data, length);
	o->len += length;
	o->data[o->len] = '\0';
}

static void
out_indent(struct cfg_out *o, int depth)
{
	for (int i = 0; i < depth; ++i)
		out_append(o, "    ", 4);
}

static bool
lua_identifier(const char *s, size_t len)
{
	if (len == 0)
		return false;
	if (!(isalpha((unsigned char)s[0]) || s[0] == '_'))
		return false;
	for (size_t i = 1; i < len; ++i)
		if (!(isalnum((unsigned char)s[i]) || s[i] == '_'))
			return false;
	static const char *const reserved[] = {
		"and", "break", "do", "else", "elseif", "end", "false", "for",
		"function", "goto", "if", "in", "local", "nil", "not", "or",
		"repeat", "return", "then", "true", "until", "while", NULL,
	};
	for (size_t i = 0; reserved[i]; ++i)
		if (strlen(reserved[i]) == len && !memcmp(reserved[i], s, len))
			return false;
	return true;
}

static bool
append_quoted(struct cfg_out *o, const char *s, size_t len)
{
	size_t cap = len * 4 + 8;
	if (cap < 32)
		cap = 32;
	char stack[1024];
	char *buf = cap <= sizeof(stack) ? stack : malloc(cap);
	if (!buf) {
		o->failed = true;
		return false;
	}
	int64_t quoted = blood_cfg_lua_quote((const uint8_t *)s, len,
	                                     (uint8_t *)buf, cap);
	check_blood("cfg_lua_quote");
	if (quoted < 0) {
		if (buf != stack)
			free(buf);
		o->failed = true;
		return false;
	}
	out_append(o, buf, (size_t)quoted);
	if (buf != stack)
		free(buf);
	return !o->failed;
}

static void serialize_value(lua_State *L, int idx, int depth,
                            struct cfg_out *o, const void **seen, int seen_count);

static void
serialize_table(lua_State *L, int idx, int depth, struct cfg_out *o,
                const void **seen, int seen_count)
{
	size_t n = lua_rawlen(L, idx);
	size_t extra = 0;
	lua_pushnil(L);
	while (lua_next(L, idx)) {
		bool in_array = false;
		if (lua_isinteger(L, -2)) {
			lua_Integer k = lua_tointeger(L, -2);
			if (k >= 1 && (lua_Unsigned)k <= (lua_Unsigned)n)
				in_array = true;
		}
		if (!in_array)
			++extra;
		lua_pop(L, 1);
	}
	if (n == 0 && extra == 0) {
		out_append(o, "{}", 2);
		return;
	}
	if (extra == 0) {
		out_append(o, "{\n", 2);
		for (size_t i = 1; i <= n && !o->failed; ++i) {
			out_indent(o, depth + 1);
			lua_rawgeti(L, idx, (lua_Integer)i);
			serialize_value(L, -1, depth + 1, o, seen, seen_count);
			lua_pop(L, 1);
			out_append(o, i < n ? ",\n" : "\n", i < n ? 2 : 1);
		}
		out_indent(o, depth);
		out_append(o, "}", 1);
		return;
	}
	out_append(o, "{\n", 2);
	bool first = true;
	lua_pushnil(L);
	while (lua_next(L, idx)) {
		int validx = lua_absindex(L, -1);
		int keyidx = lua_absindex(L, -2);
		if (!first)
			out_append(o, ",\n", 2);
		first = false;
		out_indent(o, depth + 1);
		int ktype = lua_type(L, keyidx);
		if (ktype == LUA_TSTRING) {
			size_t klen = 0;
			const char *ks = lua_tolstring(L, keyidx, &klen);
			if (lua_identifier(ks, klen)) {
				out_append(o, ks, klen);
				out_append(o, " = ", 3);
			} else {
				out_append(o, "[", 1);
				append_quoted(o, ks, klen);
				out_append(o, "] = ", 4);
			}
		} else if (ktype == LUA_TNUMBER) {
			char key[64];
			int nkey = lua_isinteger(L, keyidx)
			    ? snprintf(key, sizeof(key), "[%lld] = ",
			               (long long)lua_tointeger(L, keyidx))
			    : snprintf(key, sizeof(key), "[%.17g] = ",
			               (double)lua_tonumber(L, keyidx));
			if (nkey > 0)
				out_append(o, key, (size_t)nkey);
		} else if (ktype == LUA_TBOOLEAN) {
			const char *key = lua_toboolean(L, keyidx)
			    ? "[true] = " : "[false] = ";
			out_append(o, key, strlen(key));
		} else {
			o->failed = true;
			lua_pop(L, 1);
			break;
		}
		serialize_value(L, validx, depth + 1, o, seen, seen_count);
		lua_pop(L, 1);
	}
	out_append(o, "\n", 1);
	out_indent(o, depth);
	out_append(o, "}", 1);
}

static void
serialize_value(lua_State *L, int idx, int depth, struct cfg_out *o,
                const void **seen, int seen_count)
{
	if (o->failed)
		return;
	idx = lua_absindex(L, idx);
	switch (lua_type(L, idx)) {
	case LUA_TBOOLEAN:
		if (lua_toboolean(L, idx))
			out_append(o, "true", 4);
		else
			out_append(o, "false", 5);
		break;
	case LUA_TNUMBER: {
		char num[64];
		int n;
		if (lua_isinteger(L, idx))
			n = snprintf(num, sizeof(num), "%lld",
			             (long long)lua_tointeger(L, idx));
		else
			n = snprintf(num, sizeof(num), "%.17g",
			             (double)lua_tonumber(L, idx));
		if (n > 0)
			out_append(o, num, (size_t)n);
		break;
	}
	case LUA_TSTRING: {
		size_t len = 0;
		const char *s = lua_tolstring(L, idx, &len);
		append_quoted(o, s, len);
		break;
	}
	case LUA_TTABLE: {
		if (depth > 64) {
			o->failed = true;
			return;
		}
		const void *ptr = lua_topointer(L, idx);
		for (int i = 0; i < seen_count; ++i) {
			if (seen[i] == ptr) {
				o->failed = true;
				return;
			}
		}
		const void *next_seen[66];
		for (int i = 0; i < seen_count && i < 66; ++i)
			next_seen[i] = seen[i];
		if (seen_count >= 66) {
			o->failed = true;
			return;
		}
		next_seen[seen_count] = ptr;
		serialize_table(L, idx, depth, o, next_seen, seen_count + 1);
		break;
	}
	default:
		o->failed = true;
		break;
	}
}

static bool
write_file(const char *path, const char *data, size_t length)
{
	char resolved[PATH_MAX];
	const char *target = path;
	if (realpath(path, resolved))
		target = resolved;
	const char *slash = strrchr(target, '/');
	char dir[PATH_MAX];
	if (!slash) {
		snprintf(dir, sizeof(dir), ".");
	} else if (slash == target) {
		snprintf(dir, sizeof(dir), "/");
	} else {
		size_t dlen = (size_t)(slash - target);
		if (dlen >= sizeof(dir))
			return false;
		memcpy(dir, target, dlen);
		dir[dlen] = '\0';
	}
	char temp[PATH_MAX];
	int n = snprintf(temp, sizeof(temp), "%s/.charawc-cfg-XXXXXX", dir);
	if (n < 0 || (size_t)n >= sizeof(temp))
		return false;
	int fd = mkstemp(temp);
	if (fd < 0)
		return false;
	struct stat st;
	if (stat(target, &st) == 0)
		fchmod(fd, st.st_mode & 0777);
	size_t used = 0;
	bool ok = true;
	while (used < length) {
		ssize_t w = write(fd, data + used, length - used);
		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0) {
			ok = false;
			break;
		}
		used += (size_t)w;
	}
	if (ok && fsync(fd) < 0)
		ok = false;
	if (close(fd) < 0)
		ok = false;
	if (ok && rename(temp, target) < 0)
		ok = false;
	if (!ok) {
		int saved = errno;
		unlink(temp);
		errno = saved;
	}
	return ok;
}

/* ------------------------------------------------------------- editing */

static void editor_draw(void);

static unsigned
choice_count(const struct cfg_field_def *d)
{
	unsigned n = 0;
	if (d->choices)
		while (d->choices[n])
			++n;
	return n;
}

static void
cycle_field(struct cfg_field_state *fs, int dir)
{
	const struct cfg_field_def *d = fs->def;
	uint8_t flat[512];
	uint32_t offsets[16], lengths[16];
	unsigned n = choice_count(d);
	if (n == 0 || n > 16)
		return;
	size_t at = 0;
	for (unsigned i = 0; i < n; ++i) {
		size_t len = strlen(d->choices[i]);
		if (at + len > sizeof(flat))
			return;
		memcpy(flat + at, d->choices[i], len);
		offsets[i] = (uint32_t)at;
		lengths[i] = (uint32_t)len;
		at += len;
	}
	char out[CFG_VALUE_MAX];
	int64_t got = blood_cfg_cycle((const uint8_t *)fs->value,
	                              strlen(fs->value), flat, at, offsets, n,
	                              lengths, n, n, dir, (uint8_t *)out,
	                              sizeof(out) - 1);
	check_blood("cfg_cycle");
	if (got <= 0 || (size_t)got >= sizeof(out))
		return;
	out[got] = '\0';
	snprintf(fs->value, sizeof(fs->value), "%s", out);
	fs->dirty = strcmp(fs->value, fs->initial) != 0;
	editor.message[0] = '\0';
}

static void
start_edit(void)
{
	struct cfg_field_state *fs = &editor.fields[editor.selected];
	const struct cfg_field_def *d = fs->def;
	if (d->kind == CFG_BOOL || d->kind == CFG_CHOICE)
		return;
	snprintf(editor.edit, sizeof(editor.edit), "%s", fs->value);
	editor.edit_len = strlen(editor.edit);
	editor.editing = true;
	editor.message[0] = '\0';
}

static bool
commit_edit(void)
{
	if (!editor.editing)
		return true;
	struct cfg_field_state *fs = &editor.fields[editor.selected];
	const struct cfg_field_def *d = fs->def;
	editor.edit[editor.edit_len] = '\0';
	if (d->kind == CFG_INT) {
		int32_t n = 0;
		bool ok = blood_cfg_int_parse((const uint8_t *)editor.edit,
		                              editor.edit_len, &n, 1);
		check_blood("cfg_int_parse");
		if (!ok) {
			snprintf(editor.message, sizeof(editor.message),
			         "Enter a whole number");
			return false;
		}
		if (n < d->min || n > d->max) {
			snprintf(editor.message, sizeof(editor.message),
			         "Value must be %d to %d", d->min, d->max);
			return false;
		}
		snprintf(fs->value, sizeof(fs->value), "%d", n);
	} else if (d->kind == CFG_COLOR) {
		bool ok = blood_cfg_color_valid((const uint8_t *)editor.edit,
		                                editor.edit_len);
		check_blood("cfg_color_valid");
		if (!ok) {
			snprintf(editor.message, sizeof(editor.message),
			         "Color must be #RRGGBB or #AARRGGBB");
			return false;
		}
		snprintf(fs->value, sizeof(fs->value), "%s", editor.edit);
	} else {
		for (size_t i = 0; i < editor.edit_len; ++i) {
			unsigned char c = (unsigned char)editor.edit[i];
			if (c < 0x20 || c == 0x7f) {
				snprintf(editor.message, sizeof(editor.message),
				         "Text cannot contain control characters");
				return false;
			}
		}
		snprintf(fs->value, sizeof(fs->value), "%s", editor.edit);
	}
	fs->dirty = strcmp(fs->value, fs->initial) != 0;
	editor.editing = false;
	editor.edit[0] = '\0';
	editor.edit_len = 0;
	editor.message[0] = '\0';
	return true;
}

static void
activate_selected(void)
{
	struct cfg_field_state *fs = &editor.fields[editor.selected];
	switch (fs->def->kind) {
	case CFG_BOOL:
		snprintf(fs->value, sizeof(fs->value), "%s",
		         !strcmp(fs->value, "true") ? "false" : "true");
		fs->dirty = strcmp(fs->value, fs->initial) != 0;
		editor.message[0] = '\0';
		break;
	case CFG_CHOICE:
		cycle_field(fs, 1);
		break;
	case CFG_INT:
	case CFG_STRING:
	case CFG_COLOR:
		start_edit();
		break;
	}
}

static void
save_config(void)
{
	if (!commit_edit())
		return;
	unsigned dirty = 0;
	for (unsigned i = 0; i < editor.field_count; ++i)
		if (editor.fields[i].dirty)
			++dirty;
	if (dirty == 0) {
		snprintf(editor.message, sizeof(editor.message),
		         "No changes to save");
		return;
	}
	if (!editor.L) {
		snprintf(editor.message, sizeof(editor.message),
		         "Config is not loaded");
		return;
	}
	for (unsigned i = 0; i < editor.field_count; ++i) {
		if (!editor.fields[i].dirty)
			continue;
		if (!set_path(editor.L, &editor.fields[i])) {
			snprintf(editor.message, sizeof(editor.message),
			         "Could not update the configuration table");
			return;
		}
	}
	struct cfg_out out = {0};
	out_append(&out,
	           "-- charaWC configuration\n"
	           "-- Rewritten by the built-in config editor.\n"
	           "return ",
	           strlen("-- charaWC configuration\n"
	                  "-- Rewritten by the built-in config editor.\n"
	                  "return "));
	const void *seen[1];
	lua_getfield(editor.L, LUA_REGISTRYINDEX, "chara.cfg.root");
	if (lua_istable(editor.L, -1))
		serialize_value(editor.L, -1, 0, &out, seen, 0);
	else
		out.failed = true;
	lua_pop(editor.L, 1);
	out_append(&out, "\n", 1);
	if (out.failed || !out.data) {
		free(out.data);
		snprintf(editor.message, sizeof(editor.message),
		         "Could not build the configuration file");
		return;
	}
	if (!write_file(editor.path, out.data, out.len)) {
		int saved = errno;
		free(out.data);
		snprintf(editor.message, sizeof(editor.message),
		         "Could not write config: %s", strerror(saved));
		return;
	}
	_inf("cfgeditor: wrote %s", editor.path);
	free(out.data);
	for (unsigned i = 0; i < editor.field_count; ++i) {
		snprintf(editor.fields[i].initial,
		         sizeof(editor.fields[i].initial), "%s",
		         editor.fields[i].value);
		editor.fields[i].dirty = false;
	}
	snprintf(editor.message, sizeof(editor.message),
	         "Saved. Reload to apply changes.");
}

/* ------------------------------------------------------------- drawing */

static void
compute_layout(void)
{
	if (!editor.screen || !editor.screen->scr) {
		editor.visible = 0;
		return;
	}
	editor.visible = blood_cfg_layout(
	    editor.screen->scr->geometry.width,
	    editor.screen->scr->geometry.height,
	    (uint32_t)editor.field_count, CFG_MAX_ROWS, editor.geom, 11);
	check_blood("cfg_layout");
}

static void
editor_draw(void)
{
	if (!editor.active || !editor.screen || !editor.screen->scr)
		return;
	int width = (int)editor.screen->scr->geometry.width;
	int height = (int)editor.screen->scr->geometry.height;
	if (width <= 0 || height <= 0)
		return;
	if (!editor.surface || editor.surface_w != width ||
	    editor.surface_h != height) {
		if (editor.surface)
			cairo_surface_destroy(editor.surface);
		editor.surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
		                                           width, height);
		if (cairo_surface_status(editor.surface) != CAIRO_STATUS_SUCCESS) {
			cairo_surface_destroy(editor.surface);
			editor.surface = NULL;
			chara_cfg_cancel();
			return;
		}
		editor.surface_w = width;
		editor.surface_h = height;
	}
	cairo_t *cr = cairo_create(editor.surface);
	if (cairo_status(cr) != CAIRO_STATUS_SUCCESS) {
		cairo_destroy(cr);
		chara_cfg_cancel();
		return;
	}
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_set_source_rgba(cr, 0, 0, 0, 0);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

	compute_layout();
	if (editor.geom[2] <= 0 || editor.geom[3] <= 0) {
		cairo_destroy(cr);
		chara_cfg_cancel();
		return;
	}
	cairo_set_source_rgba(cr, 0, 0, 0, 0.5);
	cairo_paint(cr);
	double cx = editor.geom[0], cy = editor.geom[1];
	double cw = editor.geom[2], ch = editor.geom[3];
	double lx = editor.geom[4], ly = editor.geom[5];
	double lw = editor.geom[6], rh = editor.geom[7];
	unsigned visible = (unsigned)editor.geom[8];
	double header = editor.geom[9], footer = editor.geom[10];

	if (editor.field_count > 0) {
		int64_t s = blood_cfg_scroll(editor.selected, editor.scroll,
		                             (uint32_t)visible, editor.field_count);
		check_blood("cfg_scroll");
		editor.scroll = s > 0 ? (unsigned)s : 0;
	}

	rounded_rect(cr, cx, cy, cw, ch, 16);
	set_argb(cr, 0xff0c0c10, 0.96);
	cairo_fill(cr);
	set_argb(cr, editor_accent(), 0.7);
	cairo_set_line_width(cr, 1.0);
	rounded_rect(cr, cx + 0.5, cy + 0.5, cw - 1.0, ch - 1.0, 16);
	cairo_stroke(cr);

	char font[96];
	editor_font(font, sizeof(font));
	editor_text(cr, lx, cy + 6, lw, "Config Editor", font,
	            0xffffffff, 1.0, PANGO_ALIGN_LEFT);
	editor_text(cr, lx, cy + 34, lw, editor.path ? editor.path : "", font,
	            0xff8c8392, 1.0, PANGO_ALIGN_LEFT);

	set_argb(cr, editor_accent(), 0.35);
	cairo_rectangle(cr, lx, cy + header - 1.0, lw, 1.0);
	cairo_fill(cr);

	double value_w = lw * 0.44;
	double label_w = lw - value_w - 16;
	for (unsigned row = 0; row < visible; ++row) {
		unsigned pos = editor.scroll + row;
		if (pos >= editor.field_count)
			break;
		struct cfg_field_state *fs = &editor.fields[pos];
		double y = ly + (double)row * rh;
		bool selected = pos == editor.selected;
		if (selected) {
			rounded_rect(cr, lx - 4, y + 2, lw + 8, rh - 4, 8);
			set_argb(cr, editor_accent(), 0.24);
			cairo_fill(cr);
		}
		uint32_t label_color = selected ? 0xffffffff : 0xffc9c0cd;
		uint32_t value_color = selected ? 0xffffffff
		                      : (fs->dirty ? editor_accent() : 0xffe6dde8);
		editor_text(cr, lx + 8, y + (rh - 26) / 2.0, label_w,
		            fs->def->label, font, label_color, 1.0,
		            PANGO_ALIGN_LEFT);
		char shown[CFG_VALUE_MAX + 8];
		if (editor.editing && selected) {
			snprintf(shown, sizeof(shown), "%s|", editor.edit);
			value_color = 0xffffffff;
		} else if (fs->value[0] == '\0') {
			snprintf(shown, sizeof(shown), "(empty)");
			value_color = 0xff8c8392;
		} else {
			snprintf(shown, sizeof(shown), "%s%s", fs->value,
			         fs->dirty ? " *" : "");
		}
		editor_text(cr, lx + lw - value_w - 8, y + (rh - 26) / 2.0,
		            value_w, shown, font, value_color, 1.0,
		            PANGO_ALIGN_RIGHT);
	}

	const char *hint;
	if (editor.message[0])
		hint = editor.message;
	else if (editor.editing)
		hint = "Type value  ·  Enter confirm  ·  Esc cancel";
	else
		hint = "Up/Down select  ·  Enter edit  ·  Space toggle  ·  Ctrl+S save  ·  Esc close";
	editor_text(cr, lx, cy + ch - footer + 6, lw, hint, font,
	            0xff8c8392, 1.0, PANGO_ALIGN_LEFT);

	uint32_t stride = (uint32_t)cairo_image_surface_get_stride(editor.surface);
	bool shown = swc_overlay_image_show(
	    editor.screen->scr,
	    (const uint32_t *)cairo_image_surface_get_data(editor.surface),
	    (uint32_t)width, (uint32_t)height, stride);
	cairo_destroy(cr);
	if (!shown)
		chara_cfg_cancel();
}

/* --------------------------------------------------------------- input */

static int
row_at(int32_t global_x, int32_t global_y)
{
	if (!editor.active || !editor.screen || editor.field_count == 0 ||
	    editor.visible == 0)
		return -1;
	int32_t x = global_x - editor.screen->x;
	int32_t y = global_y - editor.screen->y;
	int32_t lx = editor.geom[4], ly = editor.geom[5];
	int32_t lw = editor.geom[6], rh = editor.geom[7];
	if (rh <= 0 || x < lx || x >= lx + lw || y < ly)
		return -1;
	int32_t row = (y - ly) / rh;
	if (row < 0 || (unsigned)row >= editor.visible ||
	    (unsigned)row >= editor.field_count)
		return -1;
	return (int)(editor.scroll + (unsigned)row);
}

static bool
inside_card(int32_t global_x, int32_t global_y)
{
	if (!editor.screen)
		return false;
	int32_t x = global_x - editor.screen->x;
	int32_t y = global_y - editor.screen->y;
	return x >= editor.geom[0] && y >= editor.geom[1] &&
	       x < editor.geom[0] + editor.geom[2] &&
	       y < editor.geom[1] + editor.geom[3];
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
editor_key(void *data, uint32_t sym, uint32_t mods)
{
	(void)data;
	if (!editor.active)
		return;
	if ((mods & SWC_MOD_CTRL) &&
	    (sym == XKB_KEY_s || sym == XKB_KEY_S)) {
		save_config();
		editor_draw();
		return;
	}
	if (editor.editing) {
		if (sym == XKB_KEY_Escape) {
			editor.editing = false;
			editor.edit[0] = '\0';
			editor.edit_len = 0;
			editor.message[0] = '\0';
			editor_draw();
			return;
		}
		if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
			commit_edit();
			editor_draw();
			return;
		}
		if (sym == XKB_KEY_BackSpace) {
			while (editor.edit_len > 0) {
				--editor.edit_len;
				if (((unsigned char)editor.edit[editor.edit_len] & 0xC0) != 0x80)
					break;
			}
			editor.edit[editor.edit_len] = '\0';
			editor_draw();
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
		if (editor.edit_len + n > sizeof(editor.edit) - 1)
			return;
		memcpy(editor.edit + editor.edit_len, encoded, n);
		editor.edit_len += n;
		editor.edit[editor.edit_len] = '\0';
		editor_draw();
		return;
	}
	if (sym == XKB_KEY_Escape) {
		chara_cfg_cancel();
		return;
	}
	if (sym == XKB_KEY_Up || sym == XKB_KEY_KP_Up ||
	    (sym == XKB_KEY_p && (mods & SWC_MOD_CTRL))) {
		if (editor.field_count > 0) {
			if (editor.selected == 0)
				editor.selected = editor.field_count - 1;
			else
				--editor.selected;
			editor.message[0] = '\0';
			editor_draw();
		}
		return;
	}
	if (sym == XKB_KEY_Down || sym == XKB_KEY_KP_Down ||
	    (sym == XKB_KEY_n && (mods & SWC_MOD_CTRL))) {
		if (editor.field_count > 0) {
			++editor.selected;
			if (editor.selected >= editor.field_count)
				editor.selected = 0;
			editor.message[0] = '\0';
			editor_draw();
		}
		return;
	}
	if (sym == XKB_KEY_Page_Up || sym == XKB_KEY_Page_Down) {
		unsigned step = editor.visible > 1 ? editor.visible : 1;
		if (editor.field_count > 0) {
			if (sym == XKB_KEY_Page_Up) {
				if (editor.selected > step)
					editor.selected -= step;
				else
					editor.selected = 0;
			} else {
				editor.selected += step;
				if (editor.selected >= editor.field_count)
					editor.selected = editor.field_count - 1;
			}
			editor.message[0] = '\0';
			editor_draw();
		}
		return;
	}
	if (sym == XKB_KEY_Left || sym == XKB_KEY_KP_Left ||
	    sym == XKB_KEY_Right || sym == XKB_KEY_KP_Right) {
		struct cfg_field_state *fs = &editor.fields[editor.selected];
		int dir = (sym == XKB_KEY_Left || sym == XKB_KEY_KP_Left) ? -1 : 1;
		if (fs->def->kind == CFG_BOOL) {
			activate_selected();
		} else if (fs->def->kind == CFG_CHOICE) {
			cycle_field(fs, dir);
		} else if (fs->def->kind == CFG_INT) {
			long v = strtol(fs->value, NULL, 10) + dir;
			if (v < fs->def->min) v = fs->def->min;
			if (v > fs->def->max) v = fs->def->max;
			snprintf(fs->value, sizeof(fs->value), "%ld", v);
			fs->dirty = strcmp(fs->value, fs->initial) != 0;
			editor.message[0] = '\0';
		}
		editor_draw();
		return;
	}
	if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter ||
	    sym == XKB_KEY_space) {
		activate_selected();
		editor_draw();
		return;
	}
}

static void
editor_motion(void *data, int32_t x, int32_t y)
{
	(void)data;
	if (!editor.active || editor.editing)
		return;
	int32_t gx = wl_fixed_to_int(x), gy = wl_fixed_to_int(y);
	int row = row_at(gx, gy);
	if (row >= 0 && (unsigned)row != editor.selected) {
		editor.selected = (unsigned)row;
		editor.message[0] = '\0';
		editor_draw();
	}
}

static void
editor_button(void *data, uint32_t button)
{
	(void)data;
	if (!editor.active)
		return;
	int32_t px = 0, py = 0;
	if (!swc_cursor_position(&px, &py))
		return;
	int32_t gx = wl_fixed_to_int(px), gy = wl_fixed_to_int(py);
	if (button != BTN_LEFT) {
		chara_cfg_cancel();
		return;
	}
	int row = row_at(gx, gy);
	if (row >= 0) {
		if (editor.editing && !commit_edit()) {
			editor_draw();
			return;
		}
		editor.selected = (unsigned)row;
		activate_selected();
		editor_draw();
		return;
	}
	if (!inside_card(gx, gy))
		chara_cfg_cancel();
}

static void
editor_cancel_cb(void *data)
{
	(void)data;
	chara_cfg_cancel();
}

static const struct swc_input_mode_handler editor_input = {
	.key = editor_key,
	.motion = editor_motion,
	.button = editor_button,
	.cancel = editor_cancel_cb,
	.global_keyboard = true,
};

bool
chara_cfg_active(void)
{
	return editor.active;
}

bool
chara_cfg_on_screen(const struct screen *screen)
{
	return editor.active && editor.screen == screen;
}

void
chara_cfg_cancel(void)
{
	if (!editor.active)
		return;
	struct screen *screen = editor.screen;
	editor.active = false;
	editor.screen = NULL;
	if (screen && screen->scr)
		swc_overlay_image_hide(screen->scr);
	swc_input_mode_end();
	if (editor.surface) {
		cairo_surface_destroy(editor.surface);
		editor.surface = NULL;
	}
	editor.surface_w = editor.surface_h = 0;
	if (editor.L) {
		lua_close(editor.L);
		editor.L = NULL;
	}
	free(editor.path);
	editor.path = NULL;
	editor.field_count = 0;
	editor.selected = editor.scroll = 0;
	editor.editing = false;
	editor.edit[0] = '\0';
	editor.edit_len = 0;
	editor.message[0] = '\0';
}

bool
chara_cfg_begin(void)
{
	if (editor.active) {
		chara_cfg_cancel();
		return true;
	}
	struct screen *screen = chara_active_screen();
	if (!screen || !screen->scr || wm.grab.active) {
		_wrn("cfgeditor: no active monitor");
		return false;
	}
	const char *path = chara_config_current_path();
	if (!path || !*path) {
		_wrn("cfgeditor: no configuration file");
		return false;
	}
	memset(&editor, 0, sizeof(editor));
	editor.path = strdup(path);
	if (!editor.path) {
		_wrn("cfgeditor: out of memory");
		return false;
	}
	char *source = NULL;
	size_t length = 0;
	if (!read_source(editor.path, &source, &length)) {
		free(editor.path);
		editor.path = NULL;
		return false;
	}
	clock_gettime(CLOCK_MONOTONIC, &editor.budget.start);
	editor.L = lua_newstate(config_lua_alloc, &editor.budget);
	if (!editor.L) {
		free(source);
		free(editor.path);
		editor.path = NULL;
		_wrn("cfgeditor: couldn't create a Lua state");
		return false;
	}
	lua_sethook(editor.L, config_lua_hook, LUA_MASKCOUNT, 1000);
	bool loaded = load_root(editor.L, editor.path, source, length);
	free(source);
	if (!loaded) {
		lua_close(editor.L);
		editor.L = NULL;
		free(editor.path);
		editor.path = NULL;
		return false;
	}
	unsigned count = (unsigned)(sizeof(field_defs) / sizeof(*field_defs));
	if (count > CFG_MAX_FIELDS)
		count = CFG_MAX_FIELDS;
	editor.field_count = count;
	for (unsigned i = 0; i < count; ++i) {
		editor.fields[i].def = &field_defs[i];
		field_from_lua(&editor.fields[i]);
	}
	memset(editor.geom, 0, sizeof(editor.geom));
	blood_cfg_layout(screen->scr->geometry.width,
	                 screen->scr->geometry.height,
	                 (uint32_t)editor.field_count, CFG_MAX_ROWS,
	                 editor.geom, 11);
	check_blood("cfg_layout");
	if (editor.geom[2] <= 0 || editor.geom[3] <= 0) {
		lua_close(editor.L);
		editor.L = NULL;
		free(editor.path);
		editor.path = NULL;
		editor.field_count = 0;
		_wrn("cfgeditor: monitor is too small");
		return false;
	}
	if (!swc_input_mode_begin(screen->scr, &editor_input, NULL)) {
		lua_close(editor.L);
		editor.L = NULL;
		free(editor.path);
		editor.path = NULL;
		editor.field_count = 0;
		_wrn("cfgeditor: input mode unavailable");
		return false;
	}
	editor.active = true;
	editor.screen = screen;
	editor_draw();
	return editor.active;
}
