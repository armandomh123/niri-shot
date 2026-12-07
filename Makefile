# niri-shot - compilación e instalación
#
# Requisitos (Arch/CachyOS):
#   base-devel wayland wayland-protocols cairo libxkbcommon wl-clipboard

CC             ?= cc
PKG_CONFIG     ?= pkg-config
WAYLAND_SCANNER ?= wayland-scanner

PREFIX ?= $(HOME)/.local
NATIVE ?= 0
BUILD  := build
PROTO  := protocols

PKGS := wayland-client wayland-cursor cairo xkbcommon

CFLAGS  += -std=c11 -D_GNU_SOURCE -Wall -Wextra -Wno-unused-parameter -O3 -g -I$(BUILD)
CFLAGS  += -flto
ifeq ($(NATIVE),1)
CFLAGS  += -march=native
endif
CFLAGS  += $(shell $(PKG_CONFIG) --cflags $(PKGS))
LDLIBS  += $(shell $(PKG_CONFIG) --libs $(PKGS)) -lm

SRC := src/main.c src/shm.c src/capture.c src/shapes.c src/render.c src/save.c
HDR := $(wildcard src/*.h)
OBJ := $(SRC:src/%.c=$(BUILD)/%.o)

XML := wlr-layer-shell-unstable-v1 wlr-screencopy-unstable-v1 xdg-shell
GEN_C := $(addprefix $(BUILD)/,$(addsuffix -protocol.c,$(XML)))
GEN_H := $(addprefix $(BUILD)/,$(addsuffix -client-protocol.h,$(XML)))

.PHONY: all clean install uninstall

all: niri-shot

niri-shot: $(OBJ) $(GEN_C)
	$(CC) $(CFLAGS) -o $@ $(OBJ) $(GEN_C) $(LDLIBS)

$(BUILD)/%.o: src/%.c $(HDR) $(GEN_H) | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/%-protocol.c: $(PROTO)/%.xml | $(BUILD)
	$(WAYLAND_SCANNER) private-code $< $@

$(BUILD)/%-client-protocol.h: $(PROTO)/%.xml | $(BUILD)
	$(WAYLAND_SCANNER) client-header $< $@

$(BUILD):
	mkdir -p $(BUILD)

install: niri-shot
	install -Dm755 niri-shot $(PREFIX)/bin/niri-shot
	install -Dm644 packaging/niri-shot.desktop $(HOME)/.local/share/applications/niri-shot.desktop

uninstall:
	rm -f $(PREFIX)/bin/niri-shot
	rm -f $(HOME)/.local/share/applications/niri-shot.desktop

clean:
	rm -rf $(BUILD) niri-shot
