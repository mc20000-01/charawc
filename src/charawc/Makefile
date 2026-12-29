# charaWC and its control client.
CC         ?= cc
PKG_CONFIG ?= pkg-config
LUA_PKG    ?= $(shell for p in lua5.4 lua-5.4 lua54 lua5.3 lua-5.3 lua53 lua5.2 lua-5.2 lua52 lua; do $(PKG_CONFIG) --atleast-version=5.2 $$p 2>/dev/null && { echo $$p; break; }; done)

VERSION    ?= 0.1.0

# PNG=0 builds without libspng. Wallpaper images are then unavailable and
# appearance.wallpaper.background is used on its own.
PNG        ?= 1
PKGS        = swc xcursor xkbcommon x11 cairo pangocairo pam $(LUA_PKG)
ifeq ($(PNG),0)
CPPFLAGS   += -DCHARA_NO_PNG
else
PKGS       += spng
endif
# Cross-file inlining: the layout and border helpers are called once per window
# from another translation unit. LTO=0 turns it off.
LTO        ?= 1
ifeq ($(LTO),1)
LTOFLAGS   := $(shell $(CC) -flto=auto -E -x c /dev/null >/dev/null 2>&1 \
                && echo -flto=auto || echo -flto)
endif
CFLAGS     += -std=c11 -D_GNU_SOURCE -DVERSION=\"$(VERSION)\" \
              -Wall -Wextra -Wshadow -Wno-unused-parameter -O2 $(LTOFLAGS)
CPPFLAGS   += -Iinclude -I$(BLOOD_DIR) $(shell $(PKG_CONFIG) --cflags $(PKGS)) $(EXTRA_CPPFLAGS)
LDLIBS     += $(shell $(PKG_CONFIG) --libs $(PKGS)) $(LAYOUT_LIBS) -lm
LDFLAGS    += $(EXTRA_LDFLAGS)

# BLOOD_LAYOUT=1, BLOOD_PAM=1 and BLOOD_BUFFER=1 (default) link the Blood
# implementations of the pure layout engine, PAM reply policy, and session/IPC
# buffer and argv helpers through the C ABI shim.
# To roll back to C (from the repository root):
#   cp backup/2026-12-28/*.c src/charawc/src/ && make -C src/charawc BLOOD_LAYOUT=0 BLOOD_PAM=0 BLOOD_BUFFER=0
BLOOD_LAYOUT ?= 1
BLOOD_PAM    ?= 1
BLOOD_BUFFER ?= 1
BLOOD_DIR     = blood
BLOOD_LIB     = $(BLOOD_DIR)/libchara_blood.a
BLOOD_CMD     = PATH="$(HOME)/.blood/bin:$$PATH" blood
BLOOD_ON      = $(filter 1,$(BLOOD_LAYOUT) $(BLOOD_PAM) $(BLOOD_BUFFER))
BLOOD_DEP     = $(if $(BLOOD_ON),$(BLOOD_LIB),)
ifeq ($(BLOOD_LAYOUT),1)
LAYOUT_SRC    = src/tiling_layout_blood.c
OVERVIEW_SRC  = src/overview_layout_blood.c
else
LAYOUT_SRC    = src/tiling_layout.c
OVERVIEW_SRC  = src/overview_layout.c
endif
ifeq ($(BLOOD_PAM),1)
PAM_SRC       = src/login_pam_blood.c
else
PAM_SRC       = src/login_pam.c
endif
LAYOUT_LIBS   = $(if $(BLOOD_ON),$(BLOOD_LIB) -pthread -ldl,)

SRC   = src/charawc.c src/window.c src/border.c src/ipc.c \
        src/config.c src/bindings.c src/startup.c src/session.c src/wallpaper.c \
        src/genconfig.c src/login.c $(PAM_SRC) src/log.c src/tiling.c $(LAYOUT_SRC) \
        src/overview.c $(OVERVIEW_SRC) src/screenshot.c src/menu.c src/cfgeditor.c
BUILD := build
OBJ   = $(patsubst src/%.c,$(BUILD)/%.o,$(SRC))
HDR   = $(wildcard include/*.h)
SWC_HDR = $(wildcard $(shell $(PKG_CONFIG) --variable=includedir swc)/swc.h)
SWC_LIB = $(wildcard $(shell $(PKG_CONFIG) --variable=libdir swc)/libswc.so)

define BUILD_CONFIG
CC=$(CC)
CPPFLAGS=$(CPPFLAGS)
CFLAGS=$(CFLAGS)
LDFLAGS=$(LDFLAGS)
LDLIBS=$(LDLIBS)
endef

.PHONY: all clean test FORCE
all: charawc charactl

# Switching PNG on or off changes how charawc is linked but touches no source
# file, so carry the setting in a stamp the binary depends on. Without it an
# existing charawc would be considered up to date and silently keep the old
# setting.
.png-$(PNG):
	@rm -f .png-* && touch $@

# Record flags as data through make's file function, so shell quotes and
# $ORIGIN in linker flags are never interpreted while writing the stamp.
FORCE:
.build-config: FORCE
	$(file >$@.next,$(BUILD_CONFIG))
	@if cmp -s $@.next $@; then rm -f $@.next; else mv -f $@.next $@; fi

charawc: $(OBJ) $(SWC_LIB) $(BLOOD_DEP) Makefile .png-$(PNG) .build-config
	@$(PKG_CONFIG) --atleast-version=5.2 "$(LUA_PKG)" || \
	  { echo "Lua 5.2+ development files are required; set LUA_PKG" >&2; exit 1; }
	$(CC) $(CFLAGS) $(CPPFLAGS) $(LDFLAGS) -o $@ $(OBJ) $(LDLIBS)

$(BUILD)/%.o: src/%.c $(HDR) $(SWC_HDR) $(BLOOD_DEP) Makefile .png-$(PNG) .build-config | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -c -o $@ $<

$(BUILD):
	mkdir -p $@

charactl: src/charactl.c Makefile .build-config
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ src/charactl.c -lX11

# The unit tests link the real window manager sources against stubs, so they
# run without a compositor, a session or a graphics card.
TESTS = test/focus_test test/tiling_test test/overview_test \
        test/config_lua_test test/session_test test/login_pam_test
test: $(TESTS)
	@for t in $(TESTS); do echo "== $$t"; $$t || exit 1; done

FOCUS_SRC = src/window.c src/border.c src/tiling.c $(LAYOUT_SRC) src/overview.c $(OVERVIEW_SRC) src/log.c
test/focus_test: test/focus_test.c $(FOCUS_SRC) $(HDR) $(BLOOD_DEP) Makefile
	$(CC) $(CFLAGS) $(CPPFLAGS) $(LDFLAGS) \
	  -Wl,-rpath,$(shell $(PKG_CONFIG) --variable=libdir swc) \
	  -o $@ test/focus_test.c $(FOCUS_SRC) $(LDLIBS)

# The layout engine calls nothing compositor-related, so its test needs
# neither stubs nor swc: link it on its own, which also checks that purity.
test/tiling_test: test/tiling_test.c $(LAYOUT_SRC) include/tiling.h $(BLOOD_DEP) Makefile
	$(CC) $(CFLAGS) $(CPPFLAGS) $(LDFLAGS) \
	  -o $@ test/tiling_test.c $(LAYOUT_SRC) $(LAYOUT_LIBS) -lm

test/overview_test: test/overview_test.c $(OVERVIEW_SRC) include/overview.h $(BLOOD_DEP) Makefile
	$(CC) $(CFLAGS) $(CPPFLAGS) $(LDFLAGS) \
	  -o $@ test/overview_test.c $(OVERVIEW_SRC) $(LAYOUT_LIBS) -lm

test/config_lua_test: test/config_lua_test.c include/config_lua.h Makefile
	$(CC) $(CFLAGS) -Iinclude $(shell $(PKG_CONFIG) --cflags $(LUA_PKG)) \
	  $(LDFLAGS) -o $@ test/config_lua_test.c $(shell $(PKG_CONFIG) --libs $(LUA_PKG))

# The snapshot writer, parser and relaunch live in session.c, so the harness
# links the real file and stubs only the compositor calls around it.
test/session_test: test/session_test.c src/session.c $(HDR) $(BLOOD_DEP) Makefile
	$(CC) $(CFLAGS) $(CPPFLAGS) $(LDFLAGS) \
	  -Wl,-rpath,$(shell $(PKG_CONFIG) --variable=libdir swc) \
	  -o $@ test/session_test.c src/session.c $(LDLIBS)

# The PAM conversation is a standalone unit, so its replies can be checked
# without a screen, a compositor or a real PAM stack.
test/login_pam_test: test/login_pam_test.c $(PAM_SRC) include/login_pam.h $(BLOOD_DEP) Makefile
	$(CC) $(CFLAGS) $(CPPFLAGS) $(LDFLAGS) -o $@ test/login_pam_test.c \
	  $(PAM_SRC) $(LDLIBS)

$(BLOOD_LIB): $(wildcard $(BLOOD_DIR)/src/*.blood) $(BLOOD_DIR)/package.blood Makefile
	cd $(BLOOD_DIR) && $(BLOOD_CMD) build chara_blood.main --release --emit staticlib --emit-header chara_blood.h -o libchara_blood.a

clean:
	rm -rf charawc charactl $(BUILD) .png-* .build-config .build-config.next $(TESTS)

# The layout tests are generated from the C sources; the Blood build product
# (libchara_blood.a, chara_blood.h) is left for $(BLOOD_LIB) to rebuild.

# The layout tests are generated from the C sources; the Blood build product
# (libchara_blood.a, chara_blood.h) is left for $(BLOOD_LIB) to rebuild.
