LUA ?= lua5.5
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
SUBMAKE      = $(MAKE) $(PAR) --no-print-directory

# tam-pane: a Wayland compositor. Plain Make; no other build system.
#
#   make            build build/tam-pane and build/tam-pane-output
#   make test       unit, smoke, headless input and native server checks
#   make test-unit  one group of them; TEST_GROUPS below names the others
#   make check-protocols   check generated tables and Wayland ABI parity
#   make bench-region      run tests/bench_region.c; so for each bench_*.c
#   make install    install to PREFIX (default $HOME/.local)
#   make uninstall  remove what install put there
#   make clean      remove build/
#
# SANITIZE=1 with any of these uses ASan and UBSan (UBSan fatal).
#
# Production uses the native platform, libtam, vendored Lua and
# EGL/GLES, GBM and libinput. See arch/dependencies.md for test tools.

PREFIX ?= $(HOME)/.local
BINDIR ?= $(PREFIX)/bin
LIBTAM_PREFIX ?= $(HOME)/.local
LIBTAM_SRC ?= ../libtam
VERSION := $(strip $(file < VERSION))

# "make" alone builds the programs.
.DEFAULT_GOAL := all

# ---------------------------------------------------------------------------
# Flags

PKG_CONFIG ?= pkg-config
pkg = $(shell $(PKG_CONFIG) $(1) 2>/dev/null)
PANE_PKGS = egl glesv2 gbm libinput
# Used only by the tests, never linked into the compositor.
TEST_PKGS = wayland-client xkbcommon dbus-1
PANE_CFLAGS := $(call pkg,--cflags $(PANE_PKGS))
PANE_LIBS := $(call pkg,--libs $(PANE_PKGS))
TEST_CFLAGS := $(call pkg,--cflags $(TEST_PKGS))
TEST_LIBS := $(call pkg,--libs $(TEST_PKGS))
WAYLAND_SCANNER := $(or $(call pkg,--variable=wayland_scanner wayland-scanner),wayland-scanner)

# Sanitized objects have their own folder, so switching compiles nothing again.
SANITIZE ?= 0
ifeq ($(SANITIZE),1)
O = build/san
OPT = -Og
SAN_FLAGS = -fsanitize=address,undefined -fno-sanitize-recover=undefined \
	-fno-omit-frame-pointer
override LDFLAGS += $(SAN_FLAGS)
else
O = build/obj
OPT = -O2
endif

CFLAGS ?= $(OPT) -g
override CFLAGS += -std=c17 -Wall -Wextra -Wpedantic -Wno-unused-parameter \
	-D_POSIX_C_SOURCE=200809L -Iinclude \
	-I$(LIBTAM_PREFIX)/include -Ithird_party/lua \
	-ffile-prefix-map=$(CURDIR)=. $(SAN_FLAGS)
# Vendored Lua 5.5: static object set, hidden visibility, no dlopen (-rdynamic
# is never used), so lua_* symbols never collide with libinput's liblua 5.4.
# LUAI_PATTERNCHECK names the deadline check that tam-pane's one patch to
# lstrlib.c calls from the pattern matcher (UPSTREAM.md).
LUA_CFLAGS = $(OPT) -g -std=c99 -Wall -Wextra -fvisibility=hidden \
	-DLUA_USE_POSIX -DLUAI_PATTERNCHECK=tp_lua_pattern_check \
	-ffile-prefix-map=$(CURDIR)=. $(SAN_FLAGS)

# libtam's archives, in link order.
LIBTAM_LIBS = $(patsubst %,$(LIBTAM_PREFIX)/lib/libtam%.a,-kms -vte -actions \
	-keymap -session -wire) $(LIBTAM_PREFIX)/lib/libtam.a

# ---------------------------------------------------------------------------
# Sources
#
# Every C file in src/ belongs to the compositor, except the one that is a
# program of its own. From Lua it takes the core and the safe standard
# libraries only (no io, os, package or debug).

PROGRAMS = build/tam-pane build/tam-pane-output
PANE_SRCS = $(filter-out src/tam-pane-output.c,$(sort $(wildcard src/*.c src/*/*.c)))
LUA_SRCS = $(patsubst %,third_party/lua/%.c,lapi lauxlib lbaselib lcode lcorolib \
	lctype ldebug ldo ldump lfunc lgc llex lmathlib lmem lobject lopcodes \
	lparser lstate lstring lstrlib ltable ltablib ltm lundump lutf8lib lvm lzio)
PANE_OBJS = $(PANE_SRCS:src/%.c=$(O)/%.o) $(LUA_SRCS:third_party/lua/%.c=$(O)/lua/%.o)

# protocols/ holds the pinned XML of each protocol. libtam-wire has the tables
# for these. For the others gen-wire-protocol writes src/wire/<name>.c and
# include/tam-pane/wire/<name>.h, which are checked in.
PROTOCOLS = $(basename $(notdir $(sort $(wildcard protocols/*.xml))))
WIRE_FROM_LIBTAM = xdg-shell viewporter fractional-scale-v1 cursor-shape-v1 \
	tablet-v2 primary-selection-unstable-v1 text-input-unstable-v3 \
	wlr-layer-shell-unstable-v1 keyboard-shortcuts-inhibit-unstable-v1
WIRE_PROTOCOLS = $(filter-out $(WIRE_FROM_LIBTAM),$(PROTOCOLS))

# The test clients use wayland-scanner's code for the same XML, and for one
# protocol that only libtam has. test_wire_protocol compares the two.
CLIENT_PROTOCOLS = $(PROTOCOLS) tam-panel-hover-v1 tam-guide-v1 tam-pointer-warp-v1
CLIENT_HEADERS = $(CLIENT_PROTOCOLS:%=build/protocols/%-client-protocol.h)
CLIENT_CODE = $(CLIENT_PROTOCOLS:%=build/protocols/%-protocol.c)

# ---------------------------------------------------------------------------
# Tests
#
# tests/<name>.c becomes build/tests/<name>. It is linked with
# tests/<name>_client.c if there is one, and with whatever it uses from the
# compositor, libtam and the client protocols. Every test_*.c is in a group.

ALL_TESTS = $(filter-out %_client,$(basename $(notdir $(sort $(wildcard tests/test_*.c)))))
BENCHES = $(basename $(notdir $(sort $(wildcard tests/bench_*.c))))
HEADLESS_TOOLS = build/tests/smoke-xdg-client build/tests/launch-client build/playpen/demo-locker
TEST_BINS = $(ALL_TESTS:%=build/tests/%) $(BENCHES:%=build/tests/%) $(HEADLESS_TOOLS)

# "make test-<group>" builds build-<group> and runs the commands in
# run-<group> side by side. "make test" runs the first two lists; the last
# group needs a GPU's render node.
#   unit         everything not in another group (no Wayland socket)
#   platform     the two platform tests of the unit group
#   retirement   no retired wlr_* or dynamic lua_* symbols in tam-pane
#   wire-server  native server interop with libwayland-client
#   headless     headless smoke run and GLES2 visuals pixel proofs
#   input        headless input suites (desktop selector, scales)
QUICK_GROUPS = unit retirement wire-server
HEADLESS_GROUPS = headless input
TEST_GROUPS = $(QUICK_GROUPS) $(HEADLESS_GROUPS) platform capture-egl

build-platform = $(filter build/tests/test_platform_%,$(TEST_BINS))
build-capture-egl = build/tests/test_capture_egl
build-wire-server = $(filter-out %_protocol %_scene,$(filter build/tests/test_wire_%,$(TEST_BINS)))
build-unit = $(filter-out $(build-wire-server) $(build-capture-egl) %/test_wire_protocol \
	%/test_input_headless %/test_visuals_gles2,$(ALL_TESTS:%=build/tests/%))
build-retirement = $(PROGRAMS)
build-headless = build/tam-pane build/tests/test_visuals_gles2 $(HEADLESS_TOOLS)
build-input = build/tam-pane build/tests/test_input_headless

run-platform = $(build-platform)
run-capture-egl = $(build-capture-egl)
run-unit = $(build-unit)
run-wire-server = "sh tests/check-retirement.sh tests $(build-wire-server)" $(build-wire-server)
run-retirement = "sh tests/check-retirement.sh $(SANITIZE)"
run-headless = "sh tests/smoke-headless.sh build/tam-pane $(VERSION)" \
	"$(LUA) tests/launch.lua build/tam-pane build/tests/launch-client" \
	"$(LUA) tests/swallow.lua build/tam-pane build/tests/launch-client" \
	"sh tests/run-visuals-gles2.sh build/tests/test_visuals_gles2"
run-input = $(foreach s,$(INPUT_SUITES),"sh tests/run-input-headless.sh build/tests/test_input_headless $(subst =, ,$(s))")

# One private compositor each, so they run beside each other. An empty suite
# name is the main suite; --desktop-selector uses the surface-leaf copy op
# (0.7.41). TAM_TEST_INPUT=1 adds the compose suite.
INPUT_SUITES = --native-public --native-scene --native-lock-idle --native-data \
	--native-desktop --native-output-control --native-capture --native-ime --bar-drag --panel-keyboard --composer \
	$(if $(TAM_TEST_INPUT),--native-compose) \
	= --desktop-selector --mirror --tiled-drop build/tam-pane=1 build/tam-pane=1.25 \
	--nested-keys=build/tam-pane

# ---------------------------------------------------------------------------
# Goals

# Each goal here runs its _goal as one timed session.
SESSIONS = all test $(TEST_GROUPS:%=test-%) check-output-client check-protocols \
	install uninstall clean
BENCH_GOALS = $(subst _,-,$(filter-out bench_present,$(BENCHES)))
.PHONY: $(SESSIONS) $(SESSIONS:%=_%) $(BENCH_GOALS) \
	check-generated-protocols regen-protocols FORCE

$(SESSIONS):
	+@$(RUN_SESSION) "tam-pane: $@" $(MAKE) --no-print-directory _$@

_all:
	+@$(RUN_STAGE) "Build tam-pane" $(SUBMAKE) $(PROGRAMS)

# Recurse through source roots, including new files before they enter Git.
c_files = $(wildcard $(1)/*.c) $(foreach d,$(wildcard $(1)/*/),$(call c_files,$(d:%/=%)))
.PHONY: check-source-length
check-source-length:
	@$(LUA) tests/source-length.lua $(filter-out $(WIRE_PROTOCOLS:%=src/wire/%.c),$(foreach d,src tests playpen,$(call c_files,$(d))))

_test: check-source-length
	+@$(RUN_STAGE) "Build programs and tests" $(SUBMAKE) \
		$(sort $(foreach g,$(QUICK_GROUPS) $(HEADLESS_GROUPS),$(build-$(g))))
	@$(RUN_EACH) "Unit, retirement and wire server tests" $(foreach g,$(QUICK_GROUPS),$(run-$(g)))
	@$(RUN_EACH) "Headless suites" $(foreach g,$(HEADLESS_GROUPS),$(run-$(g)))

$(TEST_GROUPS:%=_test-%): _test-%:
	+@$(RUN_STAGE) "Build $* tests" $(SUBMAKE) $(build-$*)
	@$(RUN_EACH) "Run $* tests" $(run-$*)

_check-output-client: _all
	@$(RUN_STAGE) "Check output client" sh tests/output-client-headless.sh

_check-protocols:
	+@$(RUN_STAGE) "Check generated protocols" $(SUBMAKE) check-generated-protocols
	+@$(RUN_STAGE) "Build wire protocol parity test" $(SUBMAKE) build/tests/test_wire_protocol
	@$(RUN_STAGE) "Check wire protocol parity" build/tests/test_wire_protocol

# "make bench-wire-capture CAPTURE_DRM=/dev/dri/renderD128" measures DMA-BUF.
# tests/bench-headless-present.lua runs bench_present.
args-bench-wire-capture = $(CAPTURE_DRM)
$(foreach b,$(BENCHES),$(eval $(subst _,-,$(b)): build/tests/$(b)))
$(BENCH_GOALS):
	./$< $(args-$@)

_install: _all
	@$(RUN_STAGE) "Install tam-pane" install -Dm755 -t $(DESTDIR)$(BINDIR) $(PROGRAMS)

_uninstall:
	@$(RUN_STAGE) "Uninstall tam-pane" rm -f $(PROGRAMS:build/%=$(DESTDIR)$(BINDIR)/%)

_clean:
	@$(RUN_STAGE) "Remove build output" rm -rf build

# ---------------------------------------------------------------------------
# Compiling

# These record the commands. A changed one rebuilds what it made, and an
# unchanged one leaves the file, and so the objects, alone. The second also
# lists the objects, so tam-pane is linked again when a source file goes away.
COMPILE = $(CC) $(CPPFLAGS) $(CFLAGS) $(PANE_CFLAGS)
$(O)/.compile: RECORD = $(COMPILE) $(TEST_CFLAGS) $(LUA_CFLAGS)
build/.link: RECORD = $(CC) $(LDFLAGS) $(PANE_LIBS) $(TEST_LIBS) $(PANE_OBJS)
$(O)/.compile build/.link: FORCE
	@mkdir -p $(@D); echo '$(RECORD)' | cmp -s - $@ || echo '$(RECORD)' > $@

# EXTRA holds the flags of one file. Only these use the version, so a new one
# compiles nothing else.
VERSION_OBJS = $(addprefix $(O)/,main.o ipc.o ipc_queries.o lua.o tests/version.o)
$(VERSION_OBJS): private EXTRA = -DTP_VERSION='"$(VERSION)"'
$(VERSION_OBJS): VERSION
# These tables name an interface from another protocol.
$(O)/wire/ext-image-capture-source-v1.o: private EXTRA = -include include/tam-pane/wire/ext-foreign-toplevel-list-v1.h
$(O)/wire/ext-image-copy-capture-v1.o: private EXTRA = -include include/tam-pane/wire/ext-image-capture-source-v1.h
$(O)/wire/xdg-decoration-unstable-v1.o: private EXTRA = -include tam_wire_xdg_protocol.h
$(O)/tests/test_wire_protocol.o: private EXTRA = $(WIRE_PROTOCOLS:%=-include include/tam-pane/wire/%.h)
$(O)/tests/test_wire_protocol.o: build/protocols/interface-pairs.h

TO_OBJECT = $(EXTRA) -MMD -MP -c -o $@ $<

$(O)/%.o: src/%.c $(O)/.compile
	@mkdir -p $(@D)
	$(COMPILE) $(TO_OBJECT)

$(O)/lua/%.o: third_party/lua/%.c $(O)/.compile
	@mkdir -p $(@D)
	$(CC) $(LUA_CFLAGS) $(TO_OBJECT)

$(O)/protocols/%.o: build/protocols/%.c $(O)/.compile
	@mkdir -p $(@D)
	$(COMPILE) $(TEST_CFLAGS) $(TO_OBJECT)

# Keep fixtures quick to compile. Benchmarks link the optimized compositor.
COMPILE_TEST = $(COMPILE) $(TEST_CFLAGS) -Ibuild/protocols $(if $(filter bench_%,$(*F)),,-O0)
$(O)/tests/%.o: tests/%.c $(O)/.compile | $(CLIENT_HEADERS)
	@mkdir -p $(@D)
	$(COMPILE_TEST) $(TO_OBJECT)

$(O)/playpen/%.o: playpen/%.c $(O)/.compile | $(CLIENT_HEADERS)
	@mkdir -p $(@D)
	$(COMPILE_TEST) $(TO_OBJECT)

# The idle timers count in seconds; in this test a second lasts 100 ms.
$(O)/tests/idle.o: private EXTRA = -DIDLE_SECOND_MS=100
$(O)/tests/idle.o: src/idle.c $(O)/.compile
	@mkdir -p $(@D)
	$(COMPILE) $(TO_OBJECT)

-include $(wildcard $(O)/*.d $(O)/*/*.d)

# ---------------------------------------------------------------------------
# Linking

LINK = $(CC) $(LDFLAGS) -o $@ $(filter %.o,$^) $(filter %.a,$^)

build/tam-pane: private LIBS = $(PANE_LIBS)
build/tam-pane: $(PANE_OBJS) $(LIBTAM_LIBS)
build/tam-pane-output: $(O)/tam-pane-output.o $(O)/wire/wlr-output-management-unstable-v1.o \
	$(LIBTAM_PREFIX)/lib/libtam-wire.a
$(PROGRAMS): build/.link
	$(LINK) $(LIBS) -lm

# Thin archives: they name the objects and do not copy them. The linker takes
# from them only what a test uses and does not define itself.
$(O)/pane.a: $(filter-out $(O)/main.o,$(PANE_OBJS))
$(O)/protocols.a: $(CLIENT_CODE:build/%.c=$(O)/%.o)
$(O)/pane.a $(O)/protocols.a: build/.link
	@rm -f $@
	$(AR) rcsT $@ $(filter %.o,$^)

$(foreach c,$(wildcard tests/test_*_client.c),$(eval \
	$(c:tests/%_client.c=build/tests/%): $(c:tests/%.c=$(O)/tests/%.o)))
$(ALL_TESTS:%=build/tests/%): $(O)/tests/check.o
build/tests/test_lua: $(patsubst tests/%.c,$(O)/tests/%.o,$(wildcard tests/lua_*_test.c))
build/tests/test_input_headless: $(patsubst tests/%.c,$(O)/tests/%.o,$(wildcard tests/ih_*.c))
build/tests/test_input_headless: $(O)/tests/idle.o $(O)/tests/version.o
build/tests/test_region: private WRAP = -Wl,--wrap=realloc -Wl,--wrap=malloc
$(TEST_BINS): build/%: $(O)/%.o $(O)/protocols.a $(O)/pane.a $(LIBTAM_LIBS) build/.link
	@mkdir -p $(@D)
	$(LINK) $(WRAP) -Wl,--as-needed $(PANE_LIBS) $(TEST_LIBS) -lm -pthread

# ---------------------------------------------------------------------------
# Protocols

vpath %.xml protocols $(LIBTAM_SRC)/protocols

build/protocols/%-client-protocol.h: %.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) client-header $< $@

build/protocols/%-protocol.c: %.xml
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) private-code $< $@

# Derive the test cases from the reference definitions. Every interface in
# each pinned XML gets a parity check without a second hand-maintained list.
build/protocols/interface-pairs.h: $(CLIENT_CODE)
	@set -eu; for source in $^; do \
		pairs=$$(sed -n 's/^WL_PRIVATE const struct wl_interface \([a-z0-9_]*\)_interface = {/TP_WIRE_PAIR(\1)/p' "$$source"); \
		test -n "$$pairs" || { echo "No reference interfaces in $$source" >&2; exit 1; }; \
		printf '%s\n' "$$pairs"; \
	done > $@.tmp
	@mv $@.tmp $@

build/gen-wire-protocol: $(LIBTAM_SRC)/tools/gen-wire-protocol.c
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) -std=c17 -O2 -Wall -Wextra -Wpedantic -Werror -o $@ $<

check-generated-protocols: WIRE_GEN_FLAGS = --check
regen-protocols check-generated-protocols: build/gen-wire-protocol
	@set -eu; for protocol in $(WIRE_PROTOCOLS); do \
		guard=$$(printf 'TP_WIRE_%s_H' "$$protocol" | tr 'a-z-' 'A-Z_'); \
		$< $(WIRE_GEN_FLAGS) --guard "$$guard" \
			-o "src/wire/$$protocol.c" --header "include/tam-pane/wire/$$protocol.h" \
			"protocols/$$protocol.xml"; \
	done
