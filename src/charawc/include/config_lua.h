#ifndef CHARA_CONFIG_LUA_H
#define CHARA_CONFIG_LUA_H

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <lua.h>
#include <lauxlib.h>

/* Shared by the compositor and standalone bar configuration readers. */
struct config_lua_budget {
	size_t bytes;
	unsigned instructions;
	struct timespec start;
	bool exhausted;
};

static void *config_lua_alloc(void *data, void *ptr, size_t old_size, size_t size)
{
	struct config_lua_budget *budget = data;
	if (!ptr) old_size = 0; /* Lua uses old_size as a type tag for new objects. */
	if (!size) {
		free(ptr);
		budget->bytes -= old_size;
		return NULL;
	}
	if (size > 64 * 1024 * 1024 - (budget->bytes - old_size)) return NULL;
	void *next = realloc(ptr, size);
	if (next) budget->bytes = budget->bytes - old_size + size;
	return next;
}

static void config_lua_check_budget(lua_State *L)
{
	void *data;
	struct timespec now;
	lua_getallocf(L, &data);
	struct config_lua_budget *budget = data;
	clock_gettime(CLOCK_MONOTONIC, &now);
	int64_t elapsed = (now.tv_sec - budget->start.tv_sec) * INT64_C(1000000000) +
	                  now.tv_nsec - budget->start.tv_nsec;
	if (budget->exhausted || budget->instructions >= 1000000 || elapsed > 250000000) {
		budget->exhausted = true;
		luaL_error(L, "configuration exceeded its execution limit");
	}
}

static void config_lua_hook(lua_State *L, lua_Debug *ar)
{
	(void)ar;
	void *data;
	lua_getallocf(L, &data);
	struct config_lua_budget *budget = data;
	if (!budget->exhausted) budget->instructions += 1000;
	config_lua_check_budget(L);
}

/* Protected calls may catch ordinary Lua errors, but must propagate budget
 * cancellation through every enclosing protected call. Do not enter a user
 * error handler after cancellation: Lua can disable hooks while handling an
 * error from a hook, so that handler could otherwise loop indefinitely. */
static int config_lua_error_handler(lua_State *L)
{
	config_lua_check_budget(L);
	lua_pushvalue(L, lua_upvalueindex(1));
	lua_insert(L, 1);
	lua_call(L, 1, 1);
	config_lua_check_budget(L);
	return 1;
}

static int config_lua_pcall(lua_State *L)
{
	config_lua_check_budget(L);
	luaL_checkany(L, 1);
	int result = lua_pcall(L, lua_gettop(L) - 1, LUA_MULTRET, 0);
	config_lua_check_budget(L);
	lua_pushboolean(L, result == LUA_OK);
	lua_insert(L, 1);
	return lua_gettop(L);
}

static int config_lua_xpcall(lua_State *L)
{
	config_lua_check_budget(L);
	luaL_checkany(L, 1);
	luaL_checktype(L, 2, LUA_TFUNCTION);
	int nargs = lua_gettop(L) - 2;
	lua_pushvalue(L, 2);
	lua_pushcclosure(L, config_lua_error_handler, 1);
	lua_remove(L, 2);
	lua_insert(L, 1);
	int result = lua_pcall(L, nargs, LUA_MULTRET, 1);
	lua_remove(L, 1);
	config_lua_check_budget(L);
	lua_pushboolean(L, result == LUA_OK);
	lua_insert(L, 1);
	return lua_gettop(L);
}

/* Call after opening the base library, before evaluating any user code. */
static void
config_lua_protect_calls(lua_State *L)
{
	lua_pushcfunction(L, config_lua_pcall);
	lua_setglobal(L, "pcall");
	lua_pushcfunction(L, config_lua_xpcall);
	lua_setglobal(L, "xpcall");
}

static inline int
config_lua_require_palette(lua_State *L)
{
	const char *name = luaL_checkstring(L, 1);

	if (strcmp(name, "palette") != 0)
		return luaL_error(L, "module '%s' not found", name);
	lua_getfield(L, LUA_REGISTRYINDEX, "chara.palette");
	if (!lua_istable(L, -1))
		return luaL_error(L, "palette module is unavailable; run genTheme.py --install");
	return 1;
}

/* Only "palette" resolves, and only from the configuration's own directory.
 * The file is read the same way as the configuration: regular, bounded, and
 * never a FIFO that could block startup. */
static inline bool
config_lua_open_palette(lua_State *L, const char *config_path)
{
	char path[4096];
	const char *slash;
	int fd;
	struct stat st;
	char *source;
	size_t length, used = 0;

	lua_pushcfunction(L, config_lua_require_palette);
	lua_setglobal(L, "require");
	if (!config_path || !*config_path)
		return false;

	slash = strrchr(config_path, '/');
	if (slash) {
		int directory = (int)(slash - config_path);
		if (snprintf(path, sizeof(path), "%.*s/palette.lua", directory,
		             config_path) >= (int)sizeof(path))
			return false;
	} else if (snprintf(path, sizeof(path), "palette.lua") >= (int)sizeof(path)) {
		return false;
	}

	fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
	if (fd < 0)
		return false;
	if (fstat(fd, &st) < 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 ||
	    st.st_size > 1024 * 1024) {
		close(fd);
		return false;
	}
	length = (size_t)st.st_size;
	source = malloc(length + 1);
	if (!source) {
		close(fd);
		return false;
	}
	while (used < length) {
		ssize_t n = read(fd, source + used, length - used);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			break;
		used += (size_t)n;
	}
	close(fd);
	if (used != length) {
		free(source);
		return false;
	}
	source[length] = '\0';
	if (luaL_loadbufferx(L, source, length, "@palette.lua", "t") != LUA_OK) {
		free(source);
		lua_pop(L, 1);
		return false;
	}
	free(source);
	if (lua_pcall(L, 0, 1, 0) != LUA_OK) {
		lua_pop(L, 1);
		return false;
	}
	if (!lua_istable(L, -1)) {
		lua_pop(L, 1);
		return false;
	}
	lua_setfield(L, LUA_REGISTRYINDEX, "chara.palette");
	return true;
}


#endif
