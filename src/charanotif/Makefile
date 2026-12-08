CC ?= cc
PKG_CONFIG ?= pkg-config
WAYLAND_SCANNER ?= wayland-scanner

BUILD := build
LAYER_XML := ../neuswc/protocol/wlr-layer-shell-unstable-v1.xml
WL_PROTOCOLS := $(shell $(PKG_CONFIG) --variable=pkgdatadir wayland-protocols)
XDG_XML := $(WL_PROTOCOLS)/stable/xdg-shell/xdg-shell.xml
PROTOCOLS := layer-shell xdg-shell
GEN_HEADERS := $(addprefix $(BUILD)/,$(addsuffix .h,$(PROTOCOLS)))
GEN_CODE := $(addprefix $(BUILD)/,$(addsuffix .c,$(PROTOCOLS)))

CFLAGS += -std=c11 -D_GNU_SOURCE -O2 -Wall -Wextra -Wshadow -Wpedantic
CPPFLAGS += -I$(BUILD) $(shell $(PKG_CONFIG) --cflags wayland-client cairo pangocairo libsystemd)
LDLIBS += $(shell $(PKG_CONFIG) --libs wayland-client cairo pangocairo libsystemd)

.PHONY: all clean
all: charanotif

charanotif: charanotif.c $(GEN_HEADERS) $(GEN_CODE)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ charanotif.c $(GEN_CODE) $(LDLIBS)

$(BUILD):
	mkdir -p $@

$(BUILD)/layer-shell.h: $(LAYER_XML) | $(BUILD)
	$(WAYLAND_SCANNER) client-header $< $@
$(BUILD)/layer-shell.c: $(LAYER_XML) | $(BUILD)
	$(WAYLAND_SCANNER) private-code $< $@
$(BUILD)/xdg-shell.h: $(XDG_XML) | $(BUILD)
	$(WAYLAND_SCANNER) client-header $< $@
$(BUILD)/xdg-shell.c: $(XDG_XML) | $(BUILD)
	$(WAYLAND_SCANNER) private-code $< $@

clean:
	rm -rf charanotif $(BUILD)
