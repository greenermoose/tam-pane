#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu
export LC_ALL=C
# "tests <program>...": the native server tests must not use the old server
# libraries either.
if [ "$1" = tests ]; then
	shift
	for file in "$@"; do
		if readelf -d "$file" | grep -E 'NEEDED.*(wlroots|wayland-server|xkbcommon|pixman)'; then
			echo "Retired library in $file" >&2
			exit 1
		fi
	done
	exit 0
fi
# "0", or "1" for a sanitizer build: the two programs.
for file in build/tam-pane build/tam-pane-output; do
	needed=$(readelf -d "$file" | sed -n 's/.*(NEEDED).*\[\(.*\)\].*/\1/p' | sort | xargs)
	case $file in
		build/tam-pane) expected='libEGL.so.1 libGLESv2.so.2 libc.so.6 libgbm.so.1 libinput.so.10 libm.so.6' ;;
		*) expected='libc.so.6 libm.so.6' ;;
	esac
	# musl names its C library libc.so and has no separate libm.
	case " $needed " in
		*' libc.so '*) expected=$(echo "$expected" | sed 's/libc\.so\.6/libc.so/; s/ libm\.so\.6//') ;;
	esac
	if [ "$1" = 1 ]; then
		needed=$(echo "$needed" | tr ' ' '\n' | grep -Ev '^lib(asan|ubsan)\.so\.' | xargs)
	fi
	if [ "$needed" != "$expected" ]; then
		echo "Unexpected direct dependencies in $file: $needed" >&2
		exit 1
	fi
	if nm "$file" | grep -E ' [TtUWw] (wl_|wlr_|pixman_|xkb_)' ||
		nm -D "$file" | grep -E ' luaL?_'; then
		echo "Retired dependency in $file" >&2
		exit 1
	fi
done
