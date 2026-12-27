LUA ?= lua
TIMING ?= 1
export TIMING

# The timer needs Lua 5.5 with the bit and ffi modules that tam-moon installs.
# Without them, or with "make MAKE_TIMER=", the same stages run without
# progress lines, times, stall checks or the block on sudo and pkexec in tests.
ifneq ($(origin MAKE_TIMER),command line)
MAKE_TIMER  := $(LUA) $(CURDIR)/tools/make-timer.lua
ifneq ($(shell TAM_MAKE_STAGE_WAIT_FILE= $(MAKE_TIMER) wait true >/dev/null 2>&1 && echo yes),yes)
MAKE_TIMER  :=
ifeq ($(MAKELEVEL),0)
$(warning no timing, stall checks or root block: $(LUA) cannot load bit and ffi; install tam-moon)
endif
endif
endif
RUN_SESSION  = $(if $(MAKE_TIMER),$(MAKE_TIMER) session,sh -c 'shift; exec "$$@"' _)
RUN_STAGE    = $(if $(MAKE_TIMER),$(MAKE_TIMER) run,sh -c 'shift; exec "$$@"' _)
RUN_EACH     = $(if $(MAKE_TIMER),$(MAKE_TIMER) each,sh -c 'shift; for c; do sh -c "$$c" || exit 1; done' _)
# Build stages use every CPU, or share the jobs of an outer "make -j".
JOBS        ?= $(shell nproc)
PAR          = $(if $(findstring jobserver,$(MAKEFLAGS)),,-j$(JOBS))

# tam-pane: a Wayland compositor. Plain Make; no other build system.
#
#   make            build build/tam-pane
#   make test       unit, smoke, and headless input integration checks
#   make check-protocols   check generated tables and Wayland ABI parity
#   make test-wire-server  run native server interop with libwayland-client
#   make install    install to PREFIX (default $HOME/.local)
#   make uninstall  remove what install put there
#   make clean      remove build/
#
# Production uses the native platform, libtam, vendored Lua and
# EGL/GLES, GBM and libinput. See arch/dependencies.md for test tools.

PREFIX ?= $(HOME)/.local
BINDIR ?= $(PREFIX)/bin
LIBTAM_PREFIX ?= $(HOME)/.local
LIBTAM_SRC ?= ../libtam

PKG_CONFIG ?= pkg-config
PKGS = glesv2 egl gbm libinput
# Used only by the test client, never linked into the compositor.
CLIENT_PKGS = wayland-client

VERSION := $(shell tr -d '[:space:]' < VERSION)
WAYLAND_SCANNER = $(shell $(PKG_CONFIG) --variable=wayland_scanner wayland-scanner)

CFLAGS ?= -O2 -g
override CFLAGS += -std=c17 -Wall -Wextra -Wpedantic -Wno-unused-parameter \
	-D_POSIX_C_SOURCE=200809L \
	-DTP_VERSION='"$(VERSION)"' \
	-Iinclude \
	-I$(LIBTAM_PREFIX)/include -Ithird_party/lua \
	-ffile-prefix-map=$(CURDIR)=. -MMD -MP
# Vendored Lua 5.5: static object set, hidden visibility, no dlopen (-rdynamic
# is never used), so lua_* symbols never collide with libinput's liblua 5.4.
# LUAI_PATTERNCHECK names the deadline check that tam-pane's one patch to
# lstrlib.c calls from the pattern matcher (UPSTREAM.md).
LUA_CFLAGS = -O2 -g -std=c99 -Wall -Wextra -fvisibility=hidden \
	-DLUA_USE_POSIX -DLUAI_PATTERNCHECK=tp_lua_pattern_check \
	-ffile-prefix-map=$(CURDIR)=. -MMD -MP
# SANITIZE=1 builds everything with ASan and UBSan (UBSan fatal). The
# build/.sanitize stamp rebuilds every object when the setting changes.
SANITIZE ?= 0
ifeq ($(SANITIZE),1)
SAN_FLAGS = -fsanitize=address,undefined -fno-sanitize-recover=undefined \
	-fno-omit-frame-pointer
override CFLAGS += $(SAN_FLAGS)
override LDFLAGS += $(SAN_FLAGS)
LUA_CFLAGS += $(SAN_FLAGS)
endif
PKG_CFLAGS = $(shell $(PKG_CONFIG) --cflags $(PKGS))
PROD_LIBS = $(shell $(PKG_CONFIG) --libs egl glesv2 gbm libinput)
# D308 step 1: unit tests link build/prod objects and compile against the
# native platform headers, never tests/reference-platform.h.
PROD_TEST_CFLAGS = $(shell $(PKG_CONFIG) --cflags egl glesv2 gbm libinput) -DTP_NATIVE_PRODUCTION
XKB_CFLAGS = $(shell $(PKG_CONFIG) --cflags xkbcommon)
XKB_LIBS = $(shell $(PKG_CONFIG) --libs xkbcommon)
LIBTAM := $(LIBTAM_PREFIX)/lib/libtam.a
LIBTAM_KMS := $(LIBTAM_PREFIX)/lib/libtam-kms.a
LIBTAM_ACTIONS := $(LIBTAM_PREFIX)/lib/libtam-actions.a
LIBTAM_KEYMAP := $(LIBTAM_PREFIX)/lib/libtam-keymap.a
LIBTAM_SESSION := $(LIBTAM_PREFIX)/lib/libtam-session.a
LIBTAM_WIRE := $(LIBTAM_PREFIX)/lib/libtam-wire.a
LIBTAM_VTE := $(LIBTAM_PREFIX)/lib/libtam-vte.a

# Vendored Lua 5.5 core + safe standard libraries only (no io/os/package/debug).
LUA_SRCS = third_party/lua/lapi.c third_party/lua/lauxlib.c \
	third_party/lua/lbaselib.c third_party/lua/lcode.c \
	third_party/lua/lcorolib.c third_party/lua/lctype.c \
	third_party/lua/ldebug.c third_party/lua/ldo.c \
	third_party/lua/ldump.c third_party/lua/lfunc.c \
	third_party/lua/lgc.c third_party/lua/llex.c \
	third_party/lua/lmathlib.c third_party/lua/lmem.c \
	third_party/lua/lobject.c third_party/lua/lopcodes.c \
	third_party/lua/lparser.c third_party/lua/lstate.c \
	third_party/lua/lstring.c third_party/lua/lstrlib.c \
	third_party/lua/ltable.c third_party/lua/ltablib.c \
	third_party/lua/ltm.c third_party/lua/lundump.c \
	third_party/lua/lutf8lib.c third_party/lua/lvm.c \
	third_party/lua/lzio.c
LUA_OBJS = $(patsubst third_party/lua/%.c,build/lua/%.o,$(LUA_SRCS))

# Pure logic: no wlroots, so the unit tests build without it.
CORE_SRCS = src/region.c src/tags.c src/gamma_math.c src/visuals_math.c src/color_transform.c \
	src/layout/dwindle.c src/layout/master.c \
	src/layout/scroller.c src/layout/monocle.c src/layout/layout.c
LUA_HOST_SRCS = src/lua.c src/lua_bindings.c src/lua_events.c src/lua_rules.c \
	src/settings.c src/spawn.c src/ipc_proto.c src/chord.c src/actions.c
# The compositor proper.
WM_SRCS = src/main.c src/server.c src/native_scene.c src/native_capture.c src/security_policy.c src/events.c src/ipc.c \
	src/monitor.c src/layer.c src/client.c src/focus.c src/bindings.c \
	src/chord_overlay.c src/layout/arrange.c \
	src/workspace.c src/mirror.c src/presentation.c src/session_lock.c src/idle.c \
	src/output_power.c \
	src/capture.c src/gamma.c src/visuals.c src/visuals_anim.c src/output_mgmt.c \
	src/input/input.c \
	src/input/keyboard.c src/input/pointer.c \
	src/backend/session.c src/backend/gbm_allocator.c src/backend/gles2_renderer.c src/backend/xcursor.c \
	src/backend/egl_platform.c src/backend/egl_renderer.c src/backend/egl_texture.c \
	src/backend/egl_pass.c src/backend/egl_format.c src/backend/capture_egl.c \
	src/backend/cursor.c src/backend/output_layout.c src/backend/swapchain.c \
	src/backend/shm_allocator.c \
	src/backend/scene.c src/backend/scene_damage.c \
	src/backend/scene_list.c src/backend/scene_transform.c \
	src/backend/scene_env.c src/backend/scene_node.c \
	src/backend/kms_backend.c src/backend/kms_output.c src/backend/kms_state.c \
	src/backend/tp_buffer.c src/backend/tp_output.c src/backend/tp_backend.c \
	src/backend/input_backend.c src/backend/input_device.c src/backend/input_uevent.c \
	src/backend/headless.c src/backend/nested.c src/backend/nested_wire.c \
	src/backend/nested_seat.c

CORE_OBJS = $(patsubst src/%.c,build/%.o,$(CORE_SRCS))
LUA_HOST_OBJS = $(patsubst src/%.c,build/%.o,$(LUA_HOST_SRCS))
WM_OBJS = $(patsubst src/%.c,build/%.o,$(WM_SRCS))
PROD_SRCS = $(WM_SRCS) $(CORE_SRCS) $(LUA_HOST_SRCS) $(wildcard src/platform/*.c)
PROD_OBJS = $(patsubst src/%.c,build/prod/%.o,$(PROD_SRCS))
PROD_WM_OBJS = $(PROD_OBJS)
PROD_CORE_OBJS = $(patsubst src/%.c,build/prod/%.o,$(CORE_SRCS))
PROD_LUA_HOST_OBJS = $(patsubst src/%.c,build/prod/%.o,$(LUA_HOST_SRCS))
PLATFORM_PROD_OBJS = $(patsubst src/%.c,build/prod/%.o,$(wildcard src/platform/*.c))
WIRE_SERVER_OBJS = build/wire/display.o build/wire/registry.o \
	build/wire/security.o build/wire/security-context-v1.o \
	build/wire/shm.o build/wire/surface.o build/wire/surface_extensions.o \
	build/wire/dmabuf.o build/wire/linux-dmabuf-v1.o build/wire/presentation-time.o \
	build/wire/output.o build/wire/output_management.o build/wire/output_controls.o build/wire/seat.o build/wire/xdg-output-unstable-v1.o \
	build/wire/cursor-shape-v1.o build/wire/tablet-v2.o \
	build/wire/shell.o build/wire/shell_popup.o build/wire/shell_policy.o \
	build/wire/layer.o build/wire/wlr-layer-shell-unstable-v1.o \
	build/wire/data.o build/wire/drag.o build/wire/primary-selection-unstable-v1.o \
	build/wire/wlr-data-control-unstable-v1.o build/wire/ext-data-control-v1.o \
	build/wire/xdg-activation-v1.o build/wire/xdg-decoration-unstable-v1.o \
	build/wire/foreign.o build/wire/workspaces.o build/wire/ext-workspace-v1.o \
	build/wire/ext-foreign-toplevel-list-v1.o build/wire/wlr-foreign-toplevel-management-unstable-v1.o \
	build/wire/session_lock.o build/wire/idle.o build/wire/shortcuts.o \
	build/wire/ext-session-lock-v1.o build/wire/ext-idle-notify-v1.o \
	build/wire/idle-inhibit-unstable-v1.o build/wire/keyboard-shortcuts-inhibit-unstable-v1.o \
	build/wire/wlr-output-management-unstable-v1.o build/wire/wlr-output-power-management-unstable-v1.o \
	build/wire/wlr-gamma-control-unstable-v1.o \
	build/wire/virtual-keyboard-unstable-v1.o build/wire/ime.o build/wire/ime_popup.o build/wire/text-input-unstable-v3.o build/wire/input-method-unstable-v2.o \
	build/wire/capture.o build/wire/wlr-screencopy-unstable-v1.o \
	build/wire/ext-image-capture-source-v1.o build/wire/ext-image-copy-capture-v1.o
TESTS = build/tests/test_region build/tests/test_tags build/tests/test_gamma build/tests/test_visuals \
	build/tests/test_dwindle build/tests/test_layouts build/tests/test_lua \
	build/tests/test_ipc build/tests/test_chord build/tests/test_actions build/tests/test_kms_backend \
	build/tests/test_input_backend build/tests/test_keymap_bridge \
	build/tests/test_session_adapter build/tests/test_gbm_allocator \
	build/tests/test_egl_renderer build/tests/test_egl_format build/tests/test_xcursor \
	build/tests/test_shadow_target \
	build/tests/test_cursor build/tests/test_scene_damage \
	build/tests/test_scene_list build/tests/test_scene_env \
	build/tests/test_scene_node build/tests/test_scene_surface build/tests/test_wire_scene \
	build/tests/test_scene_transform build/tests/test_headless_backend \
	build/tests/test_nested_backend build/tests/test_output_layout \
	build/tests/test_geom build/tests/test_color_transform \
	build/tests/test_tp_backend \
	build/tests/test_swapchain

# Scanner output is used by the fixtures and reference clients only.
TEST_PROTO_SRCS = build/protocols/xdg-shell-protocol.c \
	build/protocols/viewporter-protocol.c \
	build/protocols/fractional-scale-v1-protocol.c \
	build/protocols/xdg-output-unstable-v1-protocol.c
TEST_PROTO_OBJS = $(TEST_PROTO_SRCS:.c=.o)
CLIENT_PROTO_HEADERS = build/protocols/xdg-shell-client-protocol.h \
	build/protocols/presentation-time-client-protocol.h \
	build/protocols/viewporter-client-protocol.h \
	build/protocols/fractional-scale-v1-client-protocol.h \
	build/protocols/wlr-layer-shell-unstable-v1-client-protocol.h \
	build/protocols/security-context-v1-client-protocol.h \
	build/protocols/wlr-foreign-toplevel-management-unstable-v1-client-protocol.h \
	build/protocols/ext-foreign-toplevel-list-v1-client-protocol.h \
	build/protocols/ext-workspace-v1-client-protocol.h \
	build/protocols/ext-session-lock-v1-client-protocol.h \
	build/protocols/ext-idle-notify-v1-client-protocol.h \
	build/protocols/idle-inhibit-unstable-v1-client-protocol.h \
	build/protocols/keyboard-shortcuts-inhibit-unstable-v1-client-protocol.h \
	build/protocols/wlr-output-power-management-unstable-v1-client-protocol.h \
	build/protocols/wlr-screencopy-unstable-v1-client-protocol.h \
	build/protocols/ext-image-capture-source-v1-client-protocol.h \
	build/protocols/ext-image-copy-capture-v1-client-protocol.h \
	build/protocols/wlr-output-management-unstable-v1-client-protocol.h \
	build/protocols/wlr-gamma-control-unstable-v1-client-protocol.h \
	build/protocols/cursor-shape-v1-client-protocol.h \
	build/protocols/xdg-output-unstable-v1-client-protocol.h \
	build/protocols/text-input-unstable-v3-client-protocol.h \
	build/protocols/input-method-unstable-v2-client-protocol.h \
	build/protocols/xdg-activation-v1-client-protocol.h \
	build/protocols/primary-selection-unstable-v1-client-protocol.h \
	build/protocols/wlr-data-control-unstable-v1-client-protocol.h \
	build/protocols/ext-data-control-v1-client-protocol.h \
	build/protocols/xdg-decoration-unstable-v1-client-protocol.h
# xdg-shell-protocol.c comes from TEST_PROTO_SRCS.
CLIENT_PROTO_SRCS = \
	build/protocols/presentation-time-protocol.c \
	build/protocols/wlr-layer-shell-unstable-v1-protocol.c \
	build/protocols/security-context-v1-protocol.c \
	build/protocols/wlr-foreign-toplevel-management-unstable-v1-protocol.c \
	build/protocols/ext-foreign-toplevel-list-v1-protocol.c \
	build/protocols/ext-workspace-v1-protocol.c \
	build/protocols/ext-session-lock-v1-protocol.c \
	build/protocols/ext-idle-notify-v1-protocol.c \
	build/protocols/idle-inhibit-unstable-v1-protocol.c \
	build/protocols/keyboard-shortcuts-inhibit-unstable-v1-protocol.c \
	build/protocols/wlr-output-power-management-unstable-v1-protocol.c \
	build/protocols/wlr-screencopy-unstable-v1-protocol.c \
	build/protocols/ext-image-capture-source-v1-protocol.c \
	build/protocols/ext-image-copy-capture-v1-protocol.c \
	build/protocols/wlr-output-management-unstable-v1-protocol.c \
	build/protocols/wlr-gamma-control-unstable-v1-protocol.c \
	build/protocols/cursor-shape-v1-protocol.c \
	build/protocols/tablet-v2-protocol.c \
	build/protocols/text-input-unstable-v3-protocol.c \
	build/protocols/input-method-unstable-v2-protocol.c \
	build/protocols/xdg-activation-v1-protocol.c \
	build/protocols/primary-selection-unstable-v1-protocol.c \
	build/protocols/wlr-data-control-unstable-v1-protocol.c \
	build/protocols/ext-data-control-v1-protocol.c \
	build/protocols/xdg-decoration-unstable-v1-protocol.c

all:
	+@$(RUN_SESSION) "tam-pane: all" $(MAKE) --no-print-directory _all

_all:
	@$(RUN_STAGE) "Build tam-pane" $(MAKE) $(PAR) --no-print-directory build/tam-pane
	@$(RUN_STAGE) "Build tam-pane-output" $(MAKE) $(PAR) --no-print-directory build/tam-pane-output

build/tam-pane-output: src/tam-pane-output.c build/wire/wlr-output-management-unstable-v1.o $(LIBTAM_WIRE)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $< build/wire/wlr-output-management-unstable-v1.o $(LIBTAM_WIRE) -lm

check-output-client:
	+@$(RUN_SESSION) "tam-pane: check-output-client" $(MAKE) --no-print-directory _check-output-client

_check-output-client: _all
	@$(RUN_STAGE) "Check output client" sh tests/output-client-headless.sh

build/tam-pane: $(PROD_WM_OBJS) $(WIRE_SERVER_OBJS) $(LUA_OBJS) $(LIBTAM) $(LIBTAM_KMS) $(LIBTAM_VTE) $(LIBTAM_ACTIONS) $(LIBTAM_KEYMAP) $(LIBTAM_SESSION) $(LIBTAM_WIRE) Makefile
	$(CC) $(LDFLAGS) -o $@ $(PROD_WM_OBJS) $(WIRE_SERVER_OBJS) $(LUA_OBJS) $(LIBTAM_KMS) $(LIBTAM_VTE) $(LIBTAM_ACTIONS) $(LIBTAM_KEYMAP) $(LIBTAM_SESSION) $(LIBTAM_WIRE) $(LIBTAM) $(PROD_LIBS) -lm

# TP_VERSION is compiled into these, so a VERSION bump rebuilds them.
build/main.o build/lua.o build/ipc.o build/prod/main.o build/prod/lua.o build/prod/ipc.o: VERSION

$(LUA_OBJS): build/lua/%.o: third_party/lua/%.c
	@mkdir -p $(@D)
	$(CC) $(LUA_CFLAGS) -c -o $@ $<

$(TEST_PROTO_OBJS): %.o: %.c
	$(CC) $(CFLAGS) $(PKG_CFLAGS) -c -o $@ $<

build/main.o build/ipc.o build/lua.o: VERSION

$(WM_OBJS): build/%.o: src/%.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(PKG_CFLAGS) -c -o $@ $<

$(PROD_OBJS): build/prod/%.o: src/%.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(shell $(PKG_CONFIG) --cflags egl glesv2 gbm libinput) -DTP_NATIVE_PRODUCTION -Wno-unused-function -c -o $@ $<

$(CORE_OBJS): build/%.o: src/%.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c -o $@ $<

$(LUA_HOST_OBJS): build/%.o: src/%.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(XKB_CFLAGS) -c -o $@ $<

build/protocols/wlr-layer-shell-unstable-v1-client-protocol.h: protocols/wlr-layer-shell-unstable-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) client-header $< $@

build/protocols/wlr-layer-shell-unstable-v1-protocol.c: protocols/wlr-layer-shell-unstable-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) private-code $< $@

.SECONDEXPANSION:
build/protocols/xdg-shell-client-protocol.h: protocols/xdg-shell.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) client-header $< $@

build/protocols/xdg-shell-protocol.c: protocols/xdg-shell.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) private-code $< $@

build/protocols/viewporter-client-protocol.h: protocols/viewporter.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) client-header $< $@

build/protocols/viewporter-protocol.c: protocols/viewporter.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) private-code $< $@

build/protocols/fractional-scale-v1-client-protocol.h: protocols/fractional-scale-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) client-header $< $@

build/protocols/fractional-scale-v1-protocol.c: protocols/fractional-scale-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) private-code $< $@

build/protocols/xdg-output-unstable-v1-protocol.h: protocols/xdg-output-unstable-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) server-header $< $@

build/protocols/security-context-v1-client-protocol.h: protocols/security-context-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) client-header $< $@

build/protocols/security-context-v1-protocol.c: protocols/security-context-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) private-code $< $@

build/protocols/wlr-foreign-toplevel-management-unstable-v1-client-protocol.h: protocols/wlr-foreign-toplevel-management-unstable-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) client-header $< $@

build/protocols/wlr-foreign-toplevel-management-unstable-v1-protocol.c: protocols/wlr-foreign-toplevel-management-unstable-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) private-code $< $@

build/protocols/ext-foreign-toplevel-list-v1-client-protocol.h: protocols/ext-foreign-toplevel-list-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) client-header $< $@

build/protocols/ext-foreign-toplevel-list-v1-protocol.c: protocols/ext-foreign-toplevel-list-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) private-code $< $@

build/protocols/ext-workspace-v1-client-protocol.h: protocols/ext-workspace-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) client-header $< $@

build/protocols/ext-workspace-v1-protocol.c: protocols/ext-workspace-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) private-code $< $@

build/protocols/ext-session-lock-v1-client-protocol.h: protocols/ext-session-lock-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) client-header $< $@

build/protocols/ext-session-lock-v1-protocol.c: protocols/ext-session-lock-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) private-code $< $@

build/protocols/presentation-time-client-protocol.h: protocols/presentation-time.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) client-header $< $@

build/protocols/presentation-time-protocol.c: protocols/presentation-time.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) private-code $< $@

build/protocols/ext-idle-notify-v1-client-protocol.h: protocols/ext-idle-notify-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) client-header $< $@

build/protocols/ext-idle-notify-v1-protocol.c: protocols/ext-idle-notify-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) private-code $< $@

build/protocols/idle-inhibit-unstable-v1-client-protocol.h: protocols/idle-inhibit-unstable-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) client-header $< $@

build/protocols/idle-inhibit-unstable-v1-protocol.c: protocols/idle-inhibit-unstable-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) private-code $< $@

build/protocols/keyboard-shortcuts-inhibit-unstable-v1-client-protocol.h: protocols/keyboard-shortcuts-inhibit-unstable-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) client-header $< $@

build/protocols/keyboard-shortcuts-inhibit-unstable-v1-protocol.c: protocols/keyboard-shortcuts-inhibit-unstable-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) private-code $< $@

build/protocols/wlr-output-power-management-unstable-v1-client-protocol.h: protocols/wlr-output-power-management-unstable-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) client-header $< $@

build/protocols/wlr-output-power-management-unstable-v1-protocol.c: protocols/wlr-output-power-management-unstable-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) private-code $< $@

build/protocols/wlr-screencopy-unstable-v1-client-protocol.h: protocols/wlr-screencopy-unstable-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) client-header $< $@

build/protocols/wlr-screencopy-unstable-v1-protocol.c: protocols/wlr-screencopy-unstable-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) private-code $< $@

build/protocols/ext-image-capture-source-v1-client-protocol.h: protocols/ext-image-capture-source-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) client-header $< $@

build/protocols/ext-image-capture-source-v1-protocol.c: protocols/ext-image-capture-source-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) private-code $< $@

build/protocols/ext-image-copy-capture-v1-client-protocol.h: protocols/ext-image-copy-capture-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) client-header $< $@

build/protocols/ext-image-copy-capture-v1-protocol.c: protocols/ext-image-copy-capture-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) private-code $< $@

build/protocols/wlr-output-management-unstable-v1-client-protocol.h: protocols/wlr-output-management-unstable-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) client-header $< $@

build/protocols/wlr-output-management-unstable-v1-protocol.c: protocols/wlr-output-management-unstable-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) private-code $< $@

build/protocols/wlr-gamma-control-unstable-v1-client-protocol.h: protocols/wlr-gamma-control-unstable-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) client-header $< $@

build/protocols/wlr-gamma-control-unstable-v1-protocol.c: protocols/wlr-gamma-control-unstable-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) private-code $< $@

build/protocols/cursor-shape-v1-client-protocol.h: protocols/cursor-shape-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) client-header $< $@

build/protocols/cursor-shape-v1-protocol.c: protocols/cursor-shape-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) private-code $< $@

build/protocols/tablet-v2-protocol.c: protocols/tablet-v2.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) private-code $< $@

build/protocols/xdg-output-unstable-v1-client-protocol.h: protocols/xdg-output-unstable-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) client-header $< $@

build/protocols/xdg-output-unstable-v1-protocol.c: protocols/xdg-output-unstable-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) private-code $< $@

build/protocols/text-input-unstable-v3-client-protocol.h: protocols/text-input-unstable-v3.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) client-header $< $@

build/protocols/text-input-unstable-v3-protocol.c: protocols/text-input-unstable-v3.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) private-code $< $@

build/protocols/input-method-unstable-v2-client-protocol.h: protocols/input-method-unstable-v2.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) client-header $< $@

build/protocols/input-method-unstable-v2-protocol.c: protocols/input-method-unstable-v2.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) private-code $< $@

build/protocols/xdg-activation-v1-client-protocol.h: protocols/xdg-activation-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) client-header $< $@

build/protocols/xdg-activation-v1-protocol.c: protocols/xdg-activation-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) private-code $< $@

build/protocols/primary-selection-unstable-v1-client-protocol.h: protocols/primary-selection-unstable-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) client-header $< $@

build/protocols/primary-selection-unstable-v1-protocol.c: protocols/primary-selection-unstable-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) private-code $< $@

build/protocols/wlr-data-control-unstable-v1-client-protocol.h: protocols/wlr-data-control-unstable-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) client-header $< $@

build/protocols/wlr-data-control-unstable-v1-protocol.c: protocols/wlr-data-control-unstable-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) private-code $< $@

build/protocols/ext-data-control-v1-client-protocol.h: protocols/ext-data-control-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) client-header $< $@

build/protocols/ext-data-control-v1-protocol.c: protocols/ext-data-control-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) private-code $< $@

build/protocols/xdg-decoration-unstable-v1-client-protocol.h: protocols/xdg-decoration-unstable-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) client-header $< $@

build/protocols/xdg-decoration-unstable-v1-protocol.c: protocols/xdg-decoration-unstable-v1.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) private-code $< $@

build/tests/test_lua: tests/test_lua.c $(PROD_CORE_OBJS) $(PROD_LUA_HOST_OBJS) $(LUA_OBJS) $(LIBTAM_ACTIONS) $(LIBTAM_KEYMAP) $(LIBTAM) tests/check.h
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(PROD_TEST_CFLAGS) -o $@ $< $(PROD_CORE_OBJS) $(PROD_LUA_HOST_OBJS) $(LUA_OBJS) $(LIBTAM_ACTIONS) $(LIBTAM_KEYMAP) $(LIBTAM) -lm

build/tests/test_ipc: tests/test_ipc.c $(PROD_CORE_OBJS) $(PROD_LUA_HOST_OBJS) $(LUA_OBJS) $(LIBTAM_ACTIONS) $(LIBTAM_KEYMAP) $(LIBTAM) tests/check.h
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(PROD_TEST_CFLAGS) -o $@ $< $(PROD_CORE_OBJS) $(PROD_LUA_HOST_OBJS) $(LUA_OBJS) $(LIBTAM_ACTIONS) $(LIBTAM_KEYMAP) $(LIBTAM) -lm

build/tests/test_chord: tests/test_chord.c $(PROD_CORE_OBJS) $(PROD_LUA_HOST_OBJS) $(LUA_OBJS) $(LIBTAM_ACTIONS) $(LIBTAM_KEYMAP) $(LIBTAM)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(PROD_TEST_CFLAGS) -o $@ $< $(PROD_CORE_OBJS) $(PROD_LUA_HOST_OBJS) $(LUA_OBJS) $(LIBTAM_ACTIONS) $(LIBTAM_KEYMAP) $(LIBTAM) -lm

build/tests/test_actions: tests/test_actions.c $(PROD_CORE_OBJS) $(PROD_LUA_HOST_OBJS) $(LUA_OBJS) $(LIBTAM_ACTIONS) $(LIBTAM_KEYMAP) $(LIBTAM) tests/check.h
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(PROD_TEST_CFLAGS) -o $@ $< $(PROD_CORE_OBJS) $(PROD_LUA_HOST_OBJS) $(LUA_OBJS) $(LIBTAM_ACTIONS) $(LIBTAM_KEYMAP) $(LIBTAM) -lm

build/tests/test_keymap_bridge: tests/test_keymap_bridge.c tests/test_keymap_bridge_expected.h $(LIBTAM_KEYMAP) $(LIBTAM) tests/check.h
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(PROD_TEST_CFLAGS) -o $@ $< $(LIBTAM_KEYMAP) $(LIBTAM) -lm

build/tests/test_visuals: tests/test_visuals.c $(PROD_CORE_OBJS) build/prod/settings.o tests/check.h
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(PROD_TEST_CFLAGS) -o $@ $< $(PROD_CORE_OBJS) build/prod/settings.o -lm

CAPTURE_EGL_OBJS = build/prod/backend/capture_egl.o build/prod/backend/egl_platform.o \
	build/prod/backend/egl_renderer.o build/prod/backend/egl_texture.o build/prod/backend/egl_pass.o \
	build/prod/backend/egl_format.o build/prod/backend/tp_buffer.o build/prod/backend/gbm_allocator.o \
	build/prod/backend/shm_allocator.o

build/tests/test_kms_backend: tests/test_kms_backend.c \
	build/prod/backend/session.o build/prod/color_transform.o \
	build/prod/backend/kms_backend.o build/prod/backend/kms_output.o build/prod/backend/kms_state.o $(PLATFORM_PROD_OBJS) $(CAPTURE_EGL_OBJS) build/prod/backend/swapchain.o build/prod/region.o \
	$(LIBTAM_KMS) $(LIBTAM_SESSION) $(LIBTAM)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(PROD_TEST_CFLAGS) -o $@ $< \
		build/prod/backend/session.o build/prod/color_transform.o \
		build/prod/backend/kms_backend.o build/prod/backend/kms_output.o build/prod/backend/kms_state.o $(PLATFORM_PROD_OBJS) $(CAPTURE_EGL_OBJS) build/prod/backend/swapchain.o build/prod/region.o \
		$(LIBTAM_KMS) $(LIBTAM_SESSION) $(LIBTAM) $(PROD_LIBS) -lm

build/tests/test_input_backend: tests/test_input_backend.c \
	build/prod/backend/session.o \
	build/prod/backend/input_backend.o build/prod/backend/input_device.o build/prod/backend/input_uevent.o $(PLATFORM_PROD_OBJS) $(CAPTURE_EGL_OBJS) build/prod/backend/swapchain.o build/prod/region.o \
	$(LIBTAM_SESSION) $(LIBTAM_KEYMAP) $(LIBTAM)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(PROD_TEST_CFLAGS) -o $@ $< \
		build/prod/backend/session.o \
		build/prod/backend/input_backend.o build/prod/backend/input_device.o build/prod/backend/input_uevent.o $(PLATFORM_PROD_OBJS) $(CAPTURE_EGL_OBJS) build/prod/backend/swapchain.o build/prod/region.o \
		$(LIBTAM_SESSION) $(LIBTAM_KEYMAP) $(LIBTAM) $(PROD_LIBS) -lm

# libdbus marshals the fake logind's messages; a test-only dependency (B49).
build/tests/test_session_adapter: tests/test_session_adapter.c \
	build/prod/backend/session.o build/prod/platform/events.o $(LIBTAM_SESSION) $(LIBTAM)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(PROD_TEST_CFLAGS) $(shell $(PKG_CONFIG) --cflags dbus-1) -o $@ $< \
		build/prod/backend/session.o build/prod/platform/events.o $(LIBTAM_SESSION) $(LIBTAM) $(PROD_LIBS) \
		$(shell $(PKG_CONFIG) --libs dbus-1) -lm -pthread

build/tests/test_gbm_allocator: tests/test_gbm_allocator.c \
	$(PLATFORM_PROD_OBJS) $(CAPTURE_EGL_OBJS) build/prod/backend/swapchain.o build/prod/region.o $(LIBTAM)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(PROD_TEST_CFLAGS) -o $@ $< \
		$(PLATFORM_PROD_OBJS) $(CAPTURE_EGL_OBJS) build/prod/backend/swapchain.o build/prod/region.o \
		$(LIBTAM) $(PROD_LIBS) -lm

build/tests/test_egl_renderer: tests/test_egl_renderer.c \
	build/prod/backend/gles2_renderer.o build/prod/backend/egl_platform.o \
	build/prod/backend/egl_renderer.o build/prod/backend/egl_texture.o \
	build/prod/backend/egl_pass.o build/prod/backend/egl_format.o build/prod/backend/tp_buffer.o build/prod/region.o build/prod/backend/swapchain.o $(PLATFORM_PROD_OBJS) $(LIBTAM)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(PROD_TEST_CFLAGS) -o $@ $< \
		build/prod/backend/gles2_renderer.o build/prod/backend/egl_platform.o \
		build/prod/backend/egl_renderer.o build/prod/backend/egl_texture.o \
		build/prod/backend/egl_pass.o build/prod/backend/egl_format.o build/prod/backend/tp_buffer.o build/prod/region.o build/prod/backend/swapchain.o $(PLATFORM_PROD_OBJS) \
		$(LIBTAM) $(PROD_LIBS) -lm

build/tests/test_swapchain: tests/test_swapchain.c \
	build/prod/backend/swapchain.o $(PLATFORM_PROD_OBJS) $(CAPTURE_EGL_OBJS) build/prod/region.o $(LIBTAM)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(PROD_TEST_CFLAGS) -o $@ $< \
		build/prod/backend/swapchain.o $(PLATFORM_PROD_OBJS) $(CAPTURE_EGL_OBJS) build/prod/region.o $(LIBTAM) $(PROD_LIBS) -lm

build/tests/test_egl_format: tests/test_egl_format.c \
	build/prod/backend/egl_format.o build/prod/platform/storage.o build/prod/platform/events.o $(LIBTAM)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(PROD_TEST_CFLAGS) -Isrc/backend -o $@ $< \
		build/prod/backend/egl_format.o build/prod/platform/storage.o build/prod/platform/events.o $(LIBTAM) $(PROD_LIBS) -lm

build/tests/test_xcursor: tests/test_xcursor.c \
	build/prod/backend/xcursor.o build/prod/backend/cursor.o $(CAPTURE_EGL_OBJS) build/prod/region.o \
	build/prod/backend/output_layout.o $(PLATFORM_PROD_OBJS) build/prod/backend/swapchain.o $(LIBTAM)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(PROD_TEST_CFLAGS) -o $@ $< \
		build/prod/backend/xcursor.o build/prod/backend/cursor.o $(CAPTURE_EGL_OBJS) build/prod/region.o \
		build/prod/backend/output_layout.o $(PLATFORM_PROD_OBJS) build/prod/backend/swapchain.o $(LIBTAM) $(PROD_LIBS) -lm

build/tests/test_cursor: tests/test_cursor.c \
	build/prod/backend/cursor.o $(CAPTURE_EGL_OBJS) build/prod/region.o build/prod/backend/output_layout.o $(PLATFORM_PROD_OBJS) build/prod/backend/swapchain.o $(LIBTAM)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(PROD_TEST_CFLAGS) -o $@ $< \
		build/prod/backend/cursor.o $(CAPTURE_EGL_OBJS) build/prod/region.o build/prod/backend/output_layout.o $(PLATFORM_PROD_OBJS) build/prod/backend/swapchain.o \
		$(LIBTAM) $(PROD_LIBS) -lm

build/tests/test_scene_damage: tests/test_scene_damage.c \
	build/prod/backend/scene_damage.o build/prod/region.o build/prod/platform/events.o $(LIBTAM)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(PROD_TEST_CFLAGS) -o $@ $< \
		build/prod/backend/scene_damage.o build/prod/region.o build/prod/platform/events.o $(LIBTAM) $(PROD_LIBS) -lm

build/tests/test_scene_list: tests/test_scene_list.c \
	build/prod/backend/scene_list.o $(LIBTAM)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(PROD_TEST_CFLAGS) -o $@ $< \
		build/prod/backend/scene_list.o $(LIBTAM) $(PROD_LIBS) -lm

build/tests/test_scene_env: tests/test_scene_env.c \
	build/prod/backend/scene_env.o $(LIBTAM)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(PROD_TEST_CFLAGS) -o $@ $< \
		build/prod/backend/scene_env.o \
		$(LIBTAM) $(PROD_LIBS) -lm

SCENE_NODE_OBJS = build/prod/backend/scene_node.o $(CAPTURE_EGL_OBJS) \
	build/prod/backend/output_layout.o build/prod/region.o $(WIRE_SERVER_OBJS) \
	build/prod/security_policy.o $(PLATFORM_PROD_OBJS) build/prod/backend/swapchain.o $(LIBTAM_KEYMAP) $(LIBTAM_WIRE) $(LIBTAM)
SCENE_NODE_LIBS = $(PROD_LIBS) -lm

build/tests/test_scene_node: tests/test_scene_node.c $(SCENE_NODE_OBJS)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(PROD_TEST_CFLAGS) -o $@ $< $(SCENE_NODE_OBJS) $(SCENE_NODE_LIBS)

build/tests/test_scene_surface_client.o: tests/test_scene_surface_client.c \
	tests/test_scene_surface_client.h
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(shell $(PKG_CONFIG) --cflags $(CLIENT_PKGS)) -c -o $@ $<

build/tests/test_scene_surface: tests/test_scene_surface.c build/tests/test_scene_surface_client.o $(SCENE_NODE_OBJS)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(PROD_TEST_CFLAGS) -o $@ $< build/tests/test_scene_surface_client.o $(SCENE_NODE_OBJS) $(SCENE_NODE_LIBS) $(shell $(PKG_CONFIG) --libs $(CLIENT_PKGS))

build/tests/test_scene_transform: tests/test_scene_transform.c \
	build/prod/backend/scene_transform.o $(LIBTAM)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(PROD_TEST_CFLAGS) -o $@ $< \
		build/prod/backend/scene_transform.o $(LIBTAM) $(PROD_LIBS) -lm

build/tests/test_headless_backend: tests/test_headless_backend.c \
	build/prod/backend/headless.o $(PLATFORM_PROD_OBJS) $(CAPTURE_EGL_OBJS) build/prod/backend/swapchain.o build/prod/region.o $(LIBTAM)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(PROD_TEST_CFLAGS) -o $@ $< \
		build/prod/backend/headless.o $(PLATFORM_PROD_OBJS) $(CAPTURE_EGL_OBJS) build/prod/backend/swapchain.o build/prod/region.o $(LIBTAM) $(PROD_LIBS) -lm

build/tests/test_tp_backend: tests/test_tp_backend.c \
	build/prod/backend/tp_backend.o build/prod/backend/tp_output.o \
	build/prod/backend/headless.o $(PLATFORM_PROD_OBJS) $(CAPTURE_EGL_OBJS) build/prod/backend/swapchain.o build/prod/region.o $(LIBTAM)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(PROD_TEST_CFLAGS) -o $@ $< \
		build/prod/backend/tp_backend.o build/prod/backend/tp_output.o \
		build/prod/backend/headless.o $(PLATFORM_PROD_OBJS) $(CAPTURE_EGL_OBJS) build/prod/backend/swapchain.o build/prod/region.o \
		$(LIBTAM) $(PROD_LIBS) -lm

build/tests/test_nested_backend: tests/test_nested_backend.c \
	build/prod/backend/nested.o build/prod/region.o build/prod/backend/nested_wire.o \
	build/prod/backend/nested_seat.o $(PLATFORM_PROD_OBJS) $(CAPTURE_EGL_OBJS) build/prod/backend/swapchain.o \
	$(LIBTAM) $(LIBTAM_WIRE)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(PROD_TEST_CFLAGS) -o $@ $< \
		build/prod/backend/nested.o build/prod/region.o build/prod/backend/nested_wire.o \
		build/prod/backend/nested_seat.o $(PLATFORM_PROD_OBJS) $(CAPTURE_EGL_OBJS) build/prod/backend/swapchain.o \
		$(LIBTAM_WIRE) $(LIBTAM) $(PROD_LIBS) -lm -pthread

build/tests/test_output_layout: tests/test_output_layout.c \
	build/prod/backend/output_layout.o $(PLATFORM_PROD_OBJS) $(CAPTURE_EGL_OBJS) build/prod/backend/swapchain.o build/prod/region.o $(LIBTAM)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(PROD_TEST_CFLAGS) -o $@ $< \
		build/prod/backend/output_layout.o $(PLATFORM_PROD_OBJS) $(CAPTURE_EGL_OBJS) build/prod/backend/swapchain.o build/prod/region.o $(LIBTAM) $(PROD_LIBS) -lm

build/tests/test_geom: tests/test_geom.c tests/check.h
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(PROD_TEST_CFLAGS) -o $@ $< -lm

build/tests/test_%: tests/test_%.c $(PROD_CORE_OBJS) tests/check.h
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(PROD_TEST_CFLAGS) -o $@ $< $(PROD_CORE_OBJS) -lm

build/tests/test_input_headless_client.o: tests/test_input_headless_client.c \
	tests/test_input_headless_client.h $(CLIENT_PROTO_HEADERS) \
	build/wire/client/linux-dmabuf-v1-client-protocol.h
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(shell $(PKG_CONFIG) --cflags $(CLIENT_PKGS) xkbcommon) -Ibuild/protocols -Ibuild/wire/client -c -o $@ $<

# Compiled apart from the link, so a compositor edit only relinks it, and
# without optimization: at -O2 this one file takes longer than the rest of
# the build. The compositor objects it links keep their own flags.
build/tests/test_input_headless.o: tests/test_input_headless.c build/.sanitize VERSION \
	$(wildcard include/tam-pane/*.h include/tam-pane/*/*.h)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(PROD_TEST_CFLAGS) -O0 -c -o $@ $<

# Its idle timers count in seconds; here a second lasts 100 ms.
build/tests/idle.o: src/idle.c build/prod/idle.o
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(PROD_TEST_CFLAGS) -DIDLE_SECOND_MS=100 -c -o $@ $<

build/tests/test_input_headless: build/tests/idle.o build/tests/test_input_headless.o build/tests/test_input_headless_client.o \
	$(TEST_PROTO_OBJS) \
	build/wire/client/linux-dmabuf-v1.o $(CLIENT_PROTO_SRCS) \
	$(filter-out build/prod/main.o build/prod/idle.o,$(PROD_WM_OBJS)) $(WIRE_SERVER_OBJS) \
	$(LUA_OBJS) $(LIBTAM) $(LIBTAM_KMS) $(LIBTAM_VTE) $(LIBTAM_ACTIONS) $(LIBTAM_KEYMAP) $(LIBTAM_SESSION) $(LIBTAM_WIRE)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(PROD_TEST_CFLAGS) -o $@ build/tests/idle.o build/tests/test_input_headless.o build/tests/test_input_headless_client.o \
		$(CLIENT_PROTO_SRCS) build/wire/client/linux-dmabuf-v1.o $(TEST_PROTO_OBJS) \
		$(filter-out build/prod/main.o build/prod/idle.o,$(PROD_WM_OBJS)) $(WIRE_SERVER_OBJS) $(LUA_OBJS) \
		$(LIBTAM_KMS) $(LIBTAM_VTE) $(LIBTAM_ACTIONS) $(LIBTAM_KEYMAP) $(LIBTAM_SESSION) $(LIBTAM_WIRE) $(LIBTAM) \
		$(PROD_LIBS) $(shell $(PKG_CONFIG) --libs $(CLIENT_PKGS) xkbcommon) -lm

build/tests/test_visuals_gles2_client.o: tests/test_visuals_gles2_client.c \
	tests/test_visuals_gles2_client.h \
	build/protocols/xdg-shell-client-protocol.h \
	build/protocols/wlr-layer-shell-unstable-v1-client-protocol.h
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(shell $(PKG_CONFIG) --cflags $(CLIENT_PKGS)) -Ibuild/protocols -c -o $@ $<

build/protocols/wlr-layer-shell-unstable-v1-protocol.o: build/protocols/wlr-layer-shell-unstable-v1-protocol.c
	$(CC) $(CFLAGS) $(shell $(PKG_CONFIG) --cflags $(CLIENT_PKGS)) -c -o $@ $<

build/tests/test_visuals_gles2: tests/test_visuals_gles2.c build/tests/test_visuals_gles2_client.o \
	$(TEST_PROTO_OBJS) build/protocols/wlr-layer-shell-unstable-v1-protocol.o \
	$(filter-out build/prod/main.o,$(PROD_WM_OBJS)) $(WIRE_SERVER_OBJS) \
	$(LUA_OBJS) $(LIBTAM) $(LIBTAM_KMS) $(LIBTAM_VTE) $(LIBTAM_ACTIONS) $(LIBTAM_KEYMAP) $(LIBTAM_SESSION) $(LIBTAM_WIRE)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(PROD_TEST_CFLAGS) -o $@ $< build/tests/test_visuals_gles2_client.o \
		$(TEST_PROTO_OBJS) build/protocols/wlr-layer-shell-unstable-v1-protocol.o \
		$(filter-out build/prod/main.o,$(PROD_WM_OBJS)) $(WIRE_SERVER_OBJS) $(LUA_OBJS) \
		$(LIBTAM_KMS) $(LIBTAM_VTE) $(LIBTAM_ACTIONS) $(LIBTAM_KEYMAP) $(LIBTAM_SESSION) $(LIBTAM_WIRE) $(LIBTAM) \
		$(PROD_LIBS) $(shell $(PKG_CONFIG) --libs $(CLIENT_PKGS)) -lm

build/playpen/demo-locker: playpen/demo-locker.c \
	build/protocols/ext-session-lock-v1-client-protocol.h \
	build/protocols/ext-session-lock-v1-protocol.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -Ibuild/protocols -o $@ $< \
		build/protocols/ext-session-lock-v1-protocol.c \
		$(shell $(PKG_CONFIG) --libs $(CLIENT_PKGS))

# PTY-free xdg client for smoke-headless.sh "windows" (two mapped surfaces).
build/tests/smoke-xdg-client: tests/smoke-xdg-client.c \
	build/protocols/xdg-shell-client-protocol.h \
	build/protocols/xdg-shell-protocol.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -Ibuild/protocols -o $@ $< \
		build/protocols/xdg-shell-protocol.c \
		$(shell $(PKG_CONFIG) --libs $(CLIENT_PKGS))

DEMO_BINS = build/playpen/demo-locker

# Test groups; `make test` runs all four in this order and is the gate.
#   test-unit        unit tests (no Wayland socket)
#   test-retirement  no retired wlr_* or dynamic lua_* symbols in tam-pane
#   test-headless    headless smoke run and GLES2 visuals pixel proofs
#   test-input       headless input suites (desktop selector, scales)
TEST_BINS = $(TESTS) build/tests/test_input_headless \
	build/tests/test_visuals_gles2 build/tests/smoke-xdg-client $(DEMO_BINS)

# D308 step 2 complete: test_input_headless and test_visuals_gles2 build
# on build/prod/ objects like the rest of TESTS.

test:
	+@$(RUN_SESSION) "tam-pane: test" $(MAKE) --no-print-directory _test

_test:
	@$(RUN_STAGE) "Build test binaries" $(MAKE) $(PAR) --no-print-directory build/tam-pane build/tam-pane-output $(TEST_BINS)
	+@$(MAKE) --no-print-directory _test-unit
	+@$(MAKE) --no-print-directory _test-retirement
	@$(RUN_STAGE) "Build headless tests" $(MAKE) $(PAR) --no-print-directory build/tests/test_visuals_gles2 build/tests/smoke-xdg-client build/tests/test_input_headless $(DEMO_BINS)
	@$(RUN_EACH) "Headless suites" $(HEADLESS_SUITES) $(INPUT_RUNS)
	+@$(MAKE) --no-print-directory _test-wire-server

test-unit:
	+@$(RUN_SESSION) "tam-pane: test-unit" $(MAKE) --no-print-directory _test-unit

_test-unit: _test-platform
	@$(RUN_STAGE) "Build unit tests" $(MAKE) $(PAR) --no-print-directory $(TESTS)
	@$(RUN_EACH) "Unit tests" $(TESTS)

PLATFORM_TEST_OBJS = $(filter-out build/prod/main.o,$(PROD_OBJS)) $(WIRE_SERVER_OBJS) $(LUA_OBJS)
PLATFORM_TEST_LIBS = $(LIBTAM_KMS) $(LIBTAM_VTE) $(LIBTAM_ACTIONS) $(LIBTAM_KEYMAP) $(LIBTAM_SESSION) $(LIBTAM_WIRE) $(LIBTAM)

build/tests/test_platform_output: tests/test_platform_output.c $(PLATFORM_TEST_OBJS) $(PLATFORM_TEST_LIBS)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(LDFLAGS) -DTP_NATIVE_PRODUCTION -o $@ $< $(PLATFORM_TEST_OBJS) $(PLATFORM_TEST_LIBS) $(PROD_LIBS) -lm

build/tests/test_shadow_target: tests/test_shadow_target.c $(PLATFORM_TEST_OBJS) $(PLATFORM_TEST_LIBS) tests/check.h
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(LDFLAGS) -DTP_NATIVE_PRODUCTION -o $@ $< $(PLATFORM_TEST_OBJS) $(PLATFORM_TEST_LIBS) $(PROD_LIBS) -lm

test-platform:
	+@$(RUN_SESSION) "tam-pane: test-platform" $(MAKE) --no-print-directory _test-platform

_test-platform:
	@$(RUN_STAGE) "Platform tests" $(MAKE) --no-print-directory _test-platform-run

_test-platform-run: build/tests/test_platform_input build/tests/test_platform_output
	@build/tests/test_platform_output
	@build/tests/test_platform_input

build/tests/test_platform_input: tests/test_platform_input.c build/prod/platform/input.o build/prod/platform/events.o
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(LDFLAGS) -DTP_NATIVE_PRODUCTION -o $@ $< build/prod/platform/input.o build/prod/platform/events.o

test-retirement:
	+@$(RUN_SESSION) "tam-pane: test-retirement" $(MAKE) --no-print-directory _test-retirement

_test-retirement:
	@$(RUN_STAGE) "Retirement symbol checks" $(MAKE) --no-print-directory _test-retirement-run

_test-retirement-run: build/tam-pane build/tam-pane-output
	@sh tests/check-retirement.sh $(SANITIZE)

test-headless:
	+@$(RUN_SESSION) "tam-pane: test-headless" $(MAKE) --no-print-directory _test-headless

_test-headless:
	@$(RUN_STAGE) "Build smoke and visuals" $(MAKE) $(PAR) --no-print-directory build/tam-pane \
		build/tests/test_visuals_gles2 build/tests/smoke-xdg-client $(DEMO_BINS)
	@# GLES2 visuals pixel proofs on the sole tam node path (0.7.44)
	@# and sole direct EGL renderer path (0.7.54).
	@$(RUN_EACH) "Headless smoke and visuals" $(HEADLESS_SUITES)

HEADLESS_SUITES = "sh tests/smoke-headless.sh build/tam-pane $(VERSION)" \
	"sh tests/run-visuals-gles2.sh build/tests/test_visuals_gles2"

test-input:
	+@$(RUN_SESSION) "tam-pane: test-input" $(MAKE) --no-print-directory _test-input

_test-input:
	@$(RUN_STAGE) "Build input suites" $(MAKE) $(PAR) --no-print-directory build/tam-pane build/tests/test_input_headless
	@$(RUN_EACH) "Headless input suites" $(INPUT_RUNS)

INPUT_RUNS = $(foreach s,$(INPUT_SUITES),"sh tests/run-input-headless.sh build/tests/test_input_headless $(subst =, ,$(s))")

# One private compositor each, so they run beside each other. An empty suite
# name is the main suite; --desktop-selector uses the surface-leaf copy op
# (0.7.41). TAM_TEST_INPUT=1 adds the compose suite.
INPUT_SUITES = --native-public --native-scene --native-lock-idle --native-data \
	--native-desktop --native-output-control --native-capture --native-ime --bar-drag --panel-keyboard --composer \
	$(if $(TAM_TEST_INPUT),--native-compose) \
	= --desktop-selector --mirror build/tam-pane=1 build/tam-pane=1.25

build/.sanitize: FORCE
	@mkdir -p build
	@echo '$(SANITIZE)' | cmp -s - $@ || echo '$(SANITIZE)' > $@

$(CORE_OBJS) $(WM_OBJS) $(PROD_OBJS) $(LUA_HOST_OBJS) $(TEST_PROTO_OBJS) $(LUA_OBJS) \
	$(TEST_BINS) build/tam-pane build/tam-pane-output: build/.sanitize

FORCE:

install:
	+@$(RUN_SESSION) "tam-pane: install" $(MAKE) --no-print-directory _install

_install: _all
	@$(RUN_STAGE) "Install tam-pane" $(MAKE) --no-print-directory _install-run

_install-run:
	install -Dm755 build/tam-pane $(DESTDIR)$(BINDIR)/tam-pane
	install -Dm755 build/tam-pane-output $(DESTDIR)$(BINDIR)/tam-pane-output

uninstall:
	+@$(RUN_SESSION) "tam-pane: uninstall" $(MAKE) --no-print-directory _uninstall

_uninstall:
	@$(RUN_STAGE) "Uninstall tam-pane" $(MAKE) --no-print-directory _uninstall-run

_uninstall-run:
	rm -f $(DESTDIR)$(BINDIR)/tam-pane
	rm -f $(DESTDIR)$(BINDIR)/tam-pane-output

clean:
	+@$(RUN_SESSION) "tam-pane: clean" $(MAKE) --no-print-directory _clean

_clean:
	@$(RUN_STAGE) "Remove build output" rm -rf build

# Native extension tables. Core Wayland and the nested client's three
# extensions are supplied by libtam-wire. The reference objects below are
# test-only and use the XML pinned by the corresponding owner.
WIRE_PROTOCOLS = cursor-shape-v1 ext-data-control-v1 \
	ext-foreign-toplevel-list-v1 ext-idle-notify-v1 ext-image-capture-source-v1 \
	ext-image-copy-capture-v1 ext-session-lock-v1 ext-workspace-v1 \
	idle-inhibit-unstable-v1 input-method-unstable-v2 virtual-keyboard-unstable-v1 \
	keyboard-shortcuts-inhibit-unstable-v1 linux-dmabuf-v1 presentation-time \
	primary-selection-unstable-v1 security-context-v1 tablet-v2 \
	text-input-unstable-v3 wlr-data-control-unstable-v1 \
	wlr-foreign-toplevel-management-unstable-v1 wlr-gamma-control-unstable-v1 \
	wlr-layer-shell-unstable-v1 wlr-output-management-unstable-v1 \
	wlr-output-power-management-unstable-v1 wlr-screencopy-unstable-v1 \
	xdg-activation-v1 xdg-decoration-unstable-v1 xdg-output-unstable-v1
WIRE_SHARED_PROTOCOLS = xdg-shell viewporter fractional-scale-v1
WIRE_HEADERS = $(addprefix include/tam-pane/wire/,$(addsuffix .h,$(WIRE_PROTOCOLS)))
WIRE_OBJS = $(addprefix build/wire/,$(addsuffix .o,$(WIRE_PROTOCOLS)))
WIRE_LOCAL_REF = $(addprefix build/wire/ref/,$(addsuffix .c,$(WIRE_PROTOCOLS)))
WIRE_SHARED_REF = $(addprefix build/wire/ref/,$(addsuffix .c,$(WIRE_SHARED_PROTOCOLS)))
WIRE_REF_SRCS = $(WIRE_LOCAL_REF) $(WIRE_SHARED_REF)
WIRE_REF_OBJS = $(WIRE_REF_SRCS:.c=.o)
WIRE_TEST = build/wire/test-protocols

build/wire/gen-wire-protocol: $(LIBTAM_SRC)/tools/gen-wire-protocol.c
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) -std=c17 -O2 -Wall -Wextra -Wpedantic -Werror -o $@ $<

check-generated-protocols: WIRE_GEN_FLAGS = --check
regen-protocols check-generated-protocols: build/wire/gen-wire-protocol
	@if [ "$@" = regen-protocols ]; then mkdir -p src/wire include/tam-pane/wire || exit 1; fi
	@set -eu; for protocol in $(WIRE_PROTOCOLS); do \
		guard=$$(printf 'TP_WIRE_%s_H' "$$protocol" | tr 'a-z-' 'A-Z_'); \
		$< $(WIRE_GEN_FLAGS) --guard "$$guard" \
			-o "src/wire/$$protocol.c" --header "include/tam-pane/wire/$$protocol.h" \
			"protocols/$$protocol.xml"; \
	done

# The scanner includes libtam's core declarations. Supply the remaining
# imports to the generated translation units that refer to them.
build/wire/cursor-shape-v1.o: private WIRE_IMPORT = include/tam-pane/wire/tablet-v2.h
build/wire/ext-image-capture-source-v1.o: private WIRE_IMPORT = include/tam-pane/wire/ext-foreign-toplevel-list-v1.h
build/wire/ext-image-copy-capture-v1.o: private WIRE_IMPORT = include/tam-pane/wire/ext-image-capture-source-v1.h
build/wire/wlr-layer-shell-unstable-v1.o build/wire/xdg-decoration-unstable-v1.o: private WIRE_IMPORT = tam_wire_xdg_protocol.h

$(WIRE_OBJS): build/wire/%.o: src/wire/%.c build/.sanitize
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(addprefix -include ,$(WIRE_IMPORT)) -c -o $@ $<

$(WIRE_LOCAL_REF): build/wire/ref/%.c: protocols/%.xml
$(WIRE_SHARED_REF): build/wire/ref/%.c: $(LIBTAM_SRC)/protocols/%.xml
$(WIRE_REF_SRCS):
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) private-code $< $@

$(WIRE_REF_OBJS): %.o: %.c build/.sanitize
	$(CC) $(CPPFLAGS) $(CFLAGS) $(shell $(PKG_CONFIG) --cflags $(CLIENT_PKGS)) -c -o $@ $<

# Derive the test cases from the reference definitions. Every interface in
# each pinned XML gets a parity check without a second hand-maintained list.
build/wire/interface-pairs.h: $(WIRE_REF_SRCS)
	@set -eu; for source in $^; do \
		pairs=$$(sed -n 's/^WL_PRIVATE const struct wl_interface \([a-z0-9_]*\)_interface = {/TP_WIRE_PAIR(\1)/p' "$$source"); \
		test -n "$$pairs" || { echo "No reference interfaces in $$source" >&2; exit 1; }; \
		printf '%s\n' "$$pairs"; \
	done > $@.tmp
	mv $@.tmp $@

$(WIRE_TEST): tests/test_wire_protocol.c build/wire/interface-pairs.h \
		$(WIRE_HEADERS) $(WIRE_OBJS) $(WIRE_REF_OBJS) $(LIBTAM_WIRE) build/.sanitize
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -Ibuild/wire \
		$(shell $(PKG_CONFIG) --cflags $(CLIENT_PKGS)) \
		$(foreach header,$(WIRE_HEADERS),-include $(header)) -o $@ $< \
		$(WIRE_OBJS) $(WIRE_REF_OBJS) $(LIBTAM_WIRE) \
		$(shell $(PKG_CONFIG) --libs $(CLIENT_PKGS))

check-protocols:
	+@$(RUN_SESSION) "tam-pane: check-protocols" $(MAKE) --no-print-directory _check-protocols

_check-protocols:
	@$(RUN_STAGE) "Check generated protocols" $(MAKE) --no-print-directory check-generated-protocols
	@$(RUN_STAGE) "Check wire protocol parity" $(MAKE) --no-print-directory _check-protocols-run

_check-protocols-run: $(WIRE_TEST)
	./$(WIRE_TEST)

.PHONY: all _all check-output-client _check-output-client \
	test _test test-platform _test-platform _test-platform-run \
	test-unit _test-unit \
	test-retirement _test-retirement _test-retirement-run \
	test-headless _test-headless \
	test-input _test-input \
	check-protocols _check-protocols _check-protocols-run \
	check-generated-protocols regen-protocols \
	install _install _install-run uninstall _uninstall _uninstall-run \
	clean _clean FORCE

# Native Wayland server interop uses a real libwayland client and no
# libwayland-server, wlroots, or Pixman symbols.
WIRE_NATIVE_OBJS = $(WIRE_SERVER_OBJS) build/region.o
$(WIRE_SERVER_OBJS): private CFLAGS += -DTP_NATIVE_PRODUCTION
build/wire/ime.o build/wire/ime_popup.o build/wire/capture.o build/wire/display.o build/wire/registry.o build/wire/security.o build/wire/shm.o build/wire/surface.o build/wire/surface_extensions.o build/wire/dmabuf.o build/wire/output.o build/wire/output_management.o build/wire/output_controls.o build/wire/seat.o build/wire/shell.o build/wire/shell_popup.o build/wire/shell_policy.o build/wire/layer.o build/wire/data.o build/wire/drag.o build/wire/foreign.o build/wire/workspaces.o build/wire/session_lock.o build/wire/idle.o build/wire/shortcuts.o: build/%.o: src/%.c build/.sanitize
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

build/tests/test_wire_server: private CFLAGS += -Ibuild/protocols
build/tests/test_wire_server: tests/test_wire_server.c $(WIRE_NATIVE_OBJS) \
	build/security_policy.o build/protocols/security-context-v1-client-protocol.h \
	build/wire/ref/security-context-v1.o $(LIBTAM_KEYMAP) $(LIBTAM_WIRE) $(LIBTAM)
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) \
		$(shell $(PKG_CONFIG) --cflags $(CLIENT_PKGS)) -o $@ $< \
		$(WIRE_NATIVE_OBJS) build/security_policy.o build/wire/ref/security-context-v1.o \
		$(LIBTAM_KEYMAP) $(LIBTAM_WIRE) $(LIBTAM) $(shell $(PKG_CONFIG) --libs $(CLIENT_PKGS))

WIRE_SERVER_TEST_BINS = build/tests/test_wire_server build/tests/test_wire_surface build/tests/test_wire_seat build/tests/test_wire_shell build/tests/test_wire_layer build/tests/test_wire_data build/tests/test_wire_desktop build/tests/test_wire_lock_idle build/tests/test_wire_output_control build/tests/test_wire_capture build/tests/test_wire_ime

.PHONY: test-wire-server _test-wire-server _test-wire-server-run
test-wire-server:
	+@$(RUN_SESSION) "tam-pane: test-wire-server" $(MAKE) --no-print-directory _test-wire-server

_test-wire-server:
	@$(RUN_STAGE) "Build wire server tests" $(MAKE) $(PAR) --no-print-directory $(WIRE_SERVER_TEST_BINS)
	@$(RUN_STAGE) "Native wire server interop" $(MAKE) --no-print-directory _test-wire-server-run

_test-wire-server-run: $(WIRE_SERVER_TEST_BINS)
	@if readelf -d $^ | grep -Eq "NEEDED.*(wlroots|wayland-server|xkbcommon|pixman)"; then \
		echo "native Wayland tests link legacy server libraries"; exit 1; fi
	./build/tests/test_wire_surface
	./build/tests/test_wire_server
	./build/tests/test_wire_seat
	./build/tests/test_wire_shell
	./build/tests/test_wire_layer
	./build/tests/test_wire_data
	./build/tests/test_wire_desktop
	./build/tests/test_wire_lock_idle
	./build/tests/test_wire_output_control
	./build/tests/test_wire_capture
	./build/tests/test_wire_ime

-include $(shell find build -name '*.d' 2>/dev/null)

WIRE_SURFACE_PROTOCOLS = linux-dmabuf-v1 presentation-time viewporter fractional-scale-v1 \
	xdg-output-unstable-v1
WIRE_SEAT_PROTOCOLS = cursor-shape-v1 tablet-v2
WIRE_SURFACE_HEADERS = $(addprefix build/wire/client/,$(addsuffix -client-protocol.h,$(WIRE_SURFACE_PROTOCOLS)))
WIRE_SURFACE_REFS = $(addprefix build/wire/client/,$(addsuffix .o,$(WIRE_SURFACE_PROTOCOLS)))
build/wire/client/%-client-protocol.h: protocols/%.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) client-header $< $@
build/wire/client/%.c: protocols/%.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) private-code $< $@
build/wire/client/%-client-protocol.h: $(LIBTAM_SRC)/protocols/%.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) client-header $< $@
build/wire/client/%.c: $(LIBTAM_SRC)/protocols/%.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) private-code $< $@
WIRE_SEAT_HEADERS = $(addprefix build/wire/client/,$(addsuffix -client-protocol.h,$(WIRE_SEAT_PROTOCOLS)))
WIRE_SEAT_REFS = $(addprefix build/wire/client/,$(addsuffix .o,$(WIRE_SEAT_PROTOCOLS)))
$(WIRE_SURFACE_REFS) $(WIRE_SEAT_REFS): build/wire/client/%.o: build/wire/client/%.c build/.sanitize
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

WIRE_SURFACE_LINK = $(WIRE_NATIVE_OBJS) build/security_policy.o $(LIBTAM_KEYMAP) $(LIBTAM_WIRE) $(LIBTAM) $(shell $(PKG_CONFIG) --libs $(CLIENT_PKGS))
WIRE_SURFACE_DEPS = $(WIRE_NATIVE_OBJS) build/security_policy.o $(LIBTAM_KEYMAP) $(LIBTAM_WIRE) $(LIBTAM)

build/tests/test_wire_surface: tests/test_wire_surface.c $(WIRE_SURFACE_DEPS) $(WIRE_SURFACE_HEADERS) $(WIRE_SURFACE_REFS)
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -Ibuild/wire/client -o $@ $< $(WIRE_SURFACE_REFS) $(WIRE_SURFACE_LINK)


.PHONY: bench-wire-surface
bench-wire-surface: build/tests/bench_wire_surface
	./build/tests/bench_wire_surface

build/tests/bench_wire_surface: tests/bench_wire_surface.c $(WIRE_SURFACE_DEPS)
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $< $(WIRE_SURFACE_LINK)

build/tests/test_wire_seat: tests/test_wire_seat.c tests/wire_seat_client.h $(WIRE_SURFACE_DEPS) $(WIRE_SEAT_HEADERS) $(WIRE_SEAT_REFS)
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -Ibuild/wire/client -o $@ $< $(WIRE_SEAT_REFS) $(WIRE_SURFACE_LINK)

.PHONY: bench-wire-seat
bench-wire-seat: build/tests/bench_wire_seat
	./build/tests/bench_wire_seat

build/tests/bench_wire_seat: tests/bench_wire_seat.c tests/wire_seat_client.h $(WIRE_SURFACE_DEPS)
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $< $(WIRE_SURFACE_LINK)

WIRE_SHELL_PROTOCOLS = xdg-shell xdg-decoration-unstable-v1 xdg-activation-v1
WIRE_SHELL_HEADERS = $(addprefix build/wire/client/,$(addsuffix -client-protocol.h,$(WIRE_SHELL_PROTOCOLS)))
WIRE_SHELL_REFS = $(addprefix build/wire/client/,$(addsuffix .o,$(WIRE_SHELL_PROTOCOLS)))

$(WIRE_SHELL_REFS): build/wire/client/%.o: build/wire/client/%.c build/.sanitize
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

build/tests/test_wire_shell: tests/test_wire_shell.c tests/wire_shell_client.h tests/wire_seat_client.h $(WIRE_SURFACE_DEPS) $(WIRE_SHELL_HEADERS) $(WIRE_SHELL_REFS)
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -Ibuild/wire/client -o $@ $< $(WIRE_SHELL_REFS) $(WIRE_SURFACE_LINK)

.PHONY: bench-wire-shell
bench-wire-shell: build/tests/bench_wire_shell
	./build/tests/bench_wire_shell

build/tests/bench_wire_shell: tests/bench_wire_shell.c tests/wire_shell_client.h tests/wire_seat_client.h $(WIRE_SURFACE_DEPS) $(WIRE_SHELL_HEADERS) $(WIRE_SHELL_REFS)
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -Ibuild/wire/client -o $@ $< $(WIRE_SHELL_REFS) $(WIRE_SURFACE_LINK)

WIRE_LAYER_PROTO = wlr-layer-shell-unstable-v1
WIRE_LAYER_HEADER = build/wire/client/$(WIRE_LAYER_PROTO)-client-protocol.h
WIRE_LAYER_REF = build/wire/client/$(WIRE_LAYER_PROTO).o
WIRE_LAYER_CLIENT = tests/wire_layer_client.h tests/wire_shell_client.h tests/wire_seat_client.h

$(WIRE_LAYER_REF): build/wire/client/%.o: build/wire/client/%.c build/.sanitize
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

build/tests/test_wire_layer: tests/test_wire_layer.c $(WIRE_LAYER_CLIENT) $(WIRE_LAYER_HEADER) $(WIRE_LAYER_REF) $(WIRE_SHELL_HEADERS) $(WIRE_SHELL_REFS) $(WIRE_SURFACE_DEPS)
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -Ibuild/wire/client -o $@ $< $(WIRE_LAYER_REF) $(WIRE_SHELL_REFS) $(WIRE_SURFACE_LINK)

.PHONY: bench-wire-layer
bench-wire-layer: build/tests/bench_wire_layer
	./build/tests/bench_wire_layer

build/tests/bench_wire_layer: tests/bench_wire_layer.c $(WIRE_LAYER_CLIENT) $(WIRE_LAYER_HEADER) $(WIRE_LAYER_REF) $(WIRE_SHELL_HEADERS) $(WIRE_SHELL_REFS) $(WIRE_SURFACE_DEPS)
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -Ibuild/wire/client -o $@ $< $(WIRE_LAYER_REF) $(WIRE_SHELL_REFS) $(WIRE_SURFACE_LINK)

WIRE_DATA_PROTOCOLS = primary-selection-unstable-v1 wlr-data-control-unstable-v1 ext-data-control-v1
WIRE_DATA_HEADERS = $(addprefix build/wire/client/,$(addsuffix -client-protocol.h,$(WIRE_DATA_PROTOCOLS)))
WIRE_DATA_REFS = $(addprefix build/wire/client/,$(addsuffix .o,$(WIRE_DATA_PROTOCOLS)))

$(WIRE_DATA_REFS): build/wire/client/%.o: build/wire/client/%.c build/.sanitize
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

build/tests/test_wire_data: tests/test_wire_data.c tests/wire_seat_client.h $(WIRE_DATA_HEADERS) $(WIRE_DATA_REFS) $(WIRE_SURFACE_DEPS)
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -Ibuild/wire/client -o $@ $< $(WIRE_DATA_REFS) $(WIRE_SURFACE_LINK)

.PHONY: bench-wire-data
bench-wire-data: build/tests/bench_wire_data
	./build/tests/bench_wire_data

build/tests/bench_wire_data: tests/bench_wire_data.c tests/wire_seat_client.h $(WIRE_SURFACE_DEPS)
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $< $(WIRE_SURFACE_LINK)

WIRE_DESKTOP_PROTOCOLS = wlr-foreign-toplevel-management-unstable-v1 ext-foreign-toplevel-list-v1 ext-workspace-v1
WIRE_DESKTOP_HEADERS = $(addprefix build/wire/client/,$(addsuffix -client-protocol.h,$(WIRE_DESKTOP_PROTOCOLS)))
WIRE_DESKTOP_REFS = $(addprefix build/wire/client/,$(addsuffix .o,$(WIRE_DESKTOP_PROTOCOLS)))

$(WIRE_DESKTOP_REFS): build/wire/client/%.o: build/wire/client/%.c build/.sanitize
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

build/tests/test_wire_desktop: tests/test_wire_desktop.c tests/wire_shell_client.h tests/wire_seat_client.h $(WIRE_DESKTOP_HEADERS) $(WIRE_DESKTOP_REFS) $(WIRE_SHELL_HEADERS) $(WIRE_SHELL_REFS) $(WIRE_SURFACE_DEPS)
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -Ibuild/wire/client -o $@ $< $(WIRE_DESKTOP_REFS) $(WIRE_SHELL_REFS) $(WIRE_SURFACE_LINK)

.PHONY: bench-wire-desktop
bench-wire-desktop: build/tests/bench_wire_desktop
	./build/tests/bench_wire_desktop

build/tests/bench_wire_desktop: tests/bench_wire_desktop.c tests/test_wire_desktop.c tests/wire_shell_client.h tests/wire_seat_client.h $(WIRE_DESKTOP_HEADERS) $(WIRE_DESKTOP_REFS) $(WIRE_SHELL_HEADERS) $(WIRE_SHELL_REFS) $(WIRE_SURFACE_DEPS)
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -Ibuild/wire/client -o $@ $< $(WIRE_DESKTOP_REFS) $(WIRE_SHELL_REFS) $(WIRE_SURFACE_LINK)

WIRE_LOCK_IDLE_PROTOCOLS = ext-session-lock-v1 ext-idle-notify-v1 idle-inhibit-unstable-v1 keyboard-shortcuts-inhibit-unstable-v1
WIRE_LOCK_IDLE_HEADERS = $(addprefix build/wire/client/,$(addsuffix -client-protocol.h,$(WIRE_LOCK_IDLE_PROTOCOLS)))
WIRE_LOCK_IDLE_REFS = $(addprefix build/wire/client/,$(addsuffix .o,$(WIRE_LOCK_IDLE_PROTOCOLS)))

$(WIRE_LOCK_IDLE_REFS): build/wire/client/%.o: build/wire/client/%.c build/.sanitize
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

build/tests/test_wire_lock_idle: tests/test_wire_lock_idle.c tests/wire_seat_client.h $(WIRE_LOCK_IDLE_HEADERS) $(WIRE_LOCK_IDLE_REFS) $(WIRE_SURFACE_DEPS)
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -Ibuild/wire/client -o $@ $< $(WIRE_LOCK_IDLE_REFS) $(WIRE_SURFACE_LINK)

.PHONY: bench-wire-lock-idle
bench-wire-lock-idle: build/tests/bench_wire_lock_idle
	./build/tests/bench_wire_lock_idle

build/tests/bench_wire_lock_idle: tests/bench_wire_lock_idle.c tests/test_wire_lock_idle.c tests/wire_seat_client.h $(WIRE_LOCK_IDLE_HEADERS) $(WIRE_LOCK_IDLE_REFS) $(WIRE_SURFACE_DEPS)
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -Ibuild/wire/client -o $@ $< $(WIRE_LOCK_IDLE_REFS) $(WIRE_SURFACE_LINK)

WIRE_OUTPUT_PROTOCOLS = wlr-output-management-unstable-v1 wlr-output-power-management-unstable-v1 wlr-gamma-control-unstable-v1
WIRE_OUTPUT_HEADERS = $(addprefix build/wire/client/,$(addsuffix -client-protocol.h,$(WIRE_OUTPUT_PROTOCOLS)))
WIRE_OUTPUT_REFS = $(addprefix build/wire/client/,$(addsuffix .o,$(WIRE_OUTPUT_PROTOCOLS)))

$(WIRE_OUTPUT_REFS): build/wire/client/%.o: build/wire/client/%.c build/.sanitize
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

build/tests/test_wire_output_control: tests/test_wire_output_control.c $(WIRE_OUTPUT_HEADERS) $(WIRE_OUTPUT_REFS) $(WIRE_SURFACE_DEPS) | build/tam-pane-output
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -Ibuild/wire/client -o $@ $< $(WIRE_OUTPUT_REFS) $(WIRE_SURFACE_LINK)

.PHONY: bench-wire-output-control
bench-wire-output-control: build/tests/bench_wire_output_control
	./build/tests/bench_wire_output_control

build/tests/bench_wire_output_control: tests/bench_wire_output_control.c tests/test_wire_output_control.c $(WIRE_OUTPUT_HEADERS) $(WIRE_OUTPUT_REFS) $(WIRE_SURFACE_DEPS)
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -Ibuild/wire/client -o $@ $< $(WIRE_OUTPUT_REFS) $(WIRE_SURFACE_LINK)

WIRE_CAPTURE_PROTOCOLS = ext-image-capture-source-v1 ext-image-copy-capture-v1 wlr-screencopy-unstable-v1
WIRE_CAPTURE_HEADERS = $(addprefix build/wire/client/,$(addsuffix -client-protocol.h,$(WIRE_CAPTURE_PROTOCOLS)))
WIRE_CAPTURE_REFS = $(addprefix build/wire/client/,$(addsuffix .o,$(WIRE_CAPTURE_PROTOCOLS)))

$(WIRE_CAPTURE_REFS): build/wire/client/%.o: build/wire/client/%.c build/.sanitize
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

build/tests/test_wire_capture: tests/test_wire_capture.c build/wire/client/ext-foreign-toplevel-list-v1.o build/wire/client/ext-foreign-toplevel-list-v1-client-protocol.h build/wire/client/xdg-shell.o build/wire/client/xdg-shell-client-protocol.h $(WIRE_CAPTURE_HEADERS) $(WIRE_CAPTURE_REFS) $(WIRE_SURFACE_HEADERS) $(WIRE_SURFACE_REFS) $(WIRE_LOCK_IDLE_HEADERS) $(WIRE_LOCK_IDLE_REFS) $(WIRE_SURFACE_DEPS)
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -Ibuild/wire/client -o $@ $< build/wire/client/ext-foreign-toplevel-list-v1.o build/wire/client/xdg-shell.o $(WIRE_CAPTURE_REFS) $(WIRE_SURFACE_REFS) $(WIRE_LOCK_IDLE_REFS) $(WIRE_SURFACE_LINK)

.PHONY: bench-wire-capture
bench-wire-capture: build/tests/bench_wire_capture
	./build/tests/bench_wire_capture $(CAPTURE_DRM)

build/tests/test_wire_scene_client.o: tests/test_wire_scene_client.c \
	tests/test_wire_scene_client.h build/wire/client/linux-dmabuf-v1-client-protocol.h \
	build/protocols/viewporter-client-protocol.h
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(shell $(PKG_CONFIG) --cflags $(CLIENT_PKGS)) -Ibuild/wire/client -Ibuild/protocols -c -o $@ $<

build/tests/test_wire_scene: tests/test_wire_scene.c build/tests/test_wire_scene_client.o $(SCENE_NODE_OBJS) \
	$(WIRE_SURFACE_HEADERS) $(WIRE_SURFACE_REFS)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(PROD_TEST_CFLAGS) -Ibuild/wire/client -o $@ $< build/tests/test_wire_scene_client.o \
		$(WIRE_SURFACE_REFS) $(SCENE_NODE_OBJS) $(SCENE_NODE_LIBS) $(shell $(PKG_CONFIG) --libs $(CLIENT_PKGS))

build/tests/bench_wire_capture: tests/bench_wire_capture.c tests/test_wire_capture.c $(WIRE_CAPTURE_HEADERS) $(WIRE_CAPTURE_REFS) $(WIRE_SURFACE_HEADERS) $(WIRE_SURFACE_REFS) $(WIRE_LOCK_IDLE_HEADERS) $(WIRE_LOCK_IDLE_REFS) $(WIRE_DESKTOP_HEADERS) $(WIRE_DESKTOP_REFS) $(WIRE_SHELL_HEADERS) $(WIRE_SHELL_REFS) $(WIRE_SURFACE_DEPS) $(CAPTURE_EGL_OBJS) $(PLATFORM_PROD_OBJS) build/prod/backend/swapchain.o
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -Ibuild/wire/client -o $@ $< $(WIRE_CAPTURE_REFS) $(WIRE_SURFACE_REFS) $(WIRE_LOCK_IDLE_REFS) $(WIRE_DESKTOP_REFS) $(WIRE_SHELL_REFS) $(CAPTURE_EGL_OBJS) $(PLATFORM_PROD_OBJS) build/prod/backend/swapchain.o $(WIRE_SURFACE_LINK) $(PROD_LIBS)

.PHONY: test-capture-egl _test-capture-egl _test-capture-egl-run
test-capture-egl:
	+@$(RUN_SESSION) "tam-pane: test-capture-egl" $(MAKE) --no-print-directory _test-capture-egl

_test-capture-egl:
	@$(RUN_STAGE) "EGL capture tests" $(MAKE) --no-print-directory _test-capture-egl-run

_test-capture-egl-run: build/tests/test_capture_egl
	./build/tests/test_capture_egl

build/tests/test_capture_egl: tests/test_capture_egl.c $(CAPTURE_EGL_OBJS) build/prod/region.o $(PLATFORM_PROD_OBJS) build/prod/backend/swapchain.o $(LIBTAM)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(LDFLAGS) $(PROD_TEST_CFLAGS) -o $@ $< $(CAPTURE_EGL_OBJS) build/prod/region.o $(PLATFORM_PROD_OBJS) build/prod/backend/swapchain.o $(LIBTAM) $(PROD_LIBS) -lm

WIRE_IME_PROTOCOLS = virtual-keyboard-unstable-v1 input-method-unstable-v2 text-input-unstable-v3 security-context-v1
WIRE_IME_HEADERS = $(addprefix build/wire/client/,$(addsuffix -client-protocol.h,$(WIRE_IME_PROTOCOLS)))
WIRE_IME_REFS = $(addprefix build/wire/client/,$(addsuffix .o,$(WIRE_IME_PROTOCOLS)))

$(WIRE_IME_REFS): build/wire/client/%.o: build/wire/client/%.c build/.sanitize
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

build/tests/test_wire_ime: tests/test_wire_ime.c tests/wire_seat_client.h $(WIRE_IME_HEADERS) $(WIRE_IME_REFS) $(WIRE_LOCK_IDLE_HEADERS) $(WIRE_LOCK_IDLE_REFS) $(WIRE_SURFACE_DEPS)
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -Ibuild/wire/client -o $@ $< $(WIRE_IME_REFS) $(WIRE_LOCK_IDLE_REFS) $(WIRE_SURFACE_LINK)

.PHONY: bench-wire-ime
bench-wire-ime: build/tests/bench_wire_ime
	./build/tests/bench_wire_ime

build/tests/bench_wire_ime: tests/bench_wire_ime.c tests/test_wire_ime.c tests/wire_seat_client.h $(WIRE_IME_HEADERS) $(WIRE_IME_REFS) $(WIRE_LOCK_IDLE_HEADERS) $(WIRE_LOCK_IDLE_REFS) $(WIRE_SURFACE_DEPS)
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -Ibuild/wire/client -o $@ $< $(WIRE_IME_REFS) $(WIRE_LOCK_IDLE_REFS) $(WIRE_SURFACE_LINK)

build/tests/test_region: tests/test_region.c build/prod/region.o
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -DTP_NATIVE_PRODUCTION -o $@ $< build/prod/region.o \
		-Wl,--wrap=realloc -Wl,--wrap=malloc

.PHONY: bench-region
bench-region: build/tests/bench_region
	./build/tests/bench_region

build/tests/bench_region: tests/bench_region.c build/prod/region.o
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -DTP_NATIVE_PRODUCTION -o $@ $< build/prod/region.o

PRESENT_BENCH_PROTOCOLS = xdg-shell presentation-time
PRESENT_BENCH_HEADERS = $(addprefix build/wire/client/,$(addsuffix -client-protocol.h,$(PRESENT_BENCH_PROTOCOLS)))
PRESENT_BENCH_REFS = $(addprefix build/wire/client/,$(addsuffix .o,$(PRESENT_BENCH_PROTOCOLS)))

build/tests/bench_present: tests/bench_present.c tests/wire_shell_client.h tests/wire_seat_client.h $(PRESENT_BENCH_HEADERS) $(PRESENT_BENCH_REFS)
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -Ibuild/wire/client -o $@ $< $(PRESENT_BENCH_REFS) $(shell $(PKG_CONFIG) --libs $(CLIENT_PKGS))
