#!/bin/sh
# Headless checks: tam-pane runs on wlroots' headless backend with a
# private XDG_RUNTIME_DIR, so there is no screen, no input device and no
# effect on the running desktop.
#
#   0. -v and --version print identical version lines, exit 0, and match
#      the VERSION passed by make test (when one is given);
#   1. start, open the Wayland socket, exit 0 on SIGTERM;
#   2. windows: map two in-process xdg clients (no PTY) and assert two
#      "window mapped" lines, then exit 0 on SIGTERM;
#   2a. paced: a Chromium/Electron-paced client (draws and acks only in
#       frame callbacks after mapping at its own size) must get the tiled
#       size on screen; a starved one leaves an empty window (B50);
#   2b. tam-last: same two-window check via tam-last when /dev/ptmx works;
#       otherwise skip (agent sandboxes often lack a PTY);
#   3. tam-pane msg queries (version, monitors) and live reload (valid + broken);
#   4. a startup hook runs once, after WAYLAND_DISPLAY and TAM_PANE_SOCKET are
#      set, and not again on reload;
#   5. SIGHUP shuts down cleanly with exit status 0 (R1 finding 17);
#   6. retired wlroots DRM options (TAM_PANE_BACKEND=wlroots, WLR_BACKENDS=drm)
#      are rejected with a diagnostic and non-zero exit status (P8 K5).
set -u
bin=${1:-build/tam-pane}
# make test passes the expected VERSION, so the binary and VERSION file
# cannot drift apart without failing the suite.
expected=${2:-}
fail=0
script_dir=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
pane_root=$(CDPATH= cd -- "$script_dir/.." && pwd)
xdg_client=${XDG_CLIENT:-$pane_root/build/tests/smoke-xdg-client}
# Hold both clients long enough that poll-for-mapped cannot race startup.
client_hold_s=5

# wait_for MAX_TICKS CONDITION_CMD: poll every 50ms until condition succeeds.
wait_for() {
	ticks=$1
	shift
	while [ "$ticks" -gt 0 ]; do
		if "$@" >/dev/null 2>&1; then
			return 0
		fi
		sleep 0.05
		ticks=$((ticks - 1))
	done
	return 1
}

has_socket() {
	ls "$dir"/wayland-* >/dev/null 2>&1
}

# two_mapped: true when $dir/log has >=2 "window mapped: $mapped_app" lines.
two_mapped() {
	[ "$(grep -c "window mapped: $mapped_app" "$dir/log" 2>/dev/null || echo 0)" -ge 2 ]
}

# paced_done: the paced client drew the configured size, or gave up.
paced_done() {
	grep -Eq 'smoke-xdg-client: paced (ok|starved)' "$dir/log" 2>/dev/null
}

have_ptmx() {
	(exec 3<>/dev/ptmx) 2>/dev/null
}

# run NAME MODE [tam-pane args...]: start, poll until ready, SIGTERM, collect.
# MODE=windows polls for two mapped surfaces ($mapped_app must be set).
run() {
	name=$1 mode=$2
	shift 2
	dir=$(mktemp -d "${TMPDIR:-/tmp}/tam-pane-smoke.XXXXXX") || exit 1
	chmod 700 "$dir"
	env -u WAYLAND_DISPLAY -u DISPLAY XDG_RUNTIME_DIR="$dir" XDG_STATE_HOME="$dir" \
		XDG_CONFIG_HOME="$dir/config" \
		WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS=1 \
		"$bin" "$@" >"$dir/log" 2>&1 &
	pid=$!
	wait_for 40 has_socket
	if [ "$mode" = windows ]; then
		# Poll the log for two mapped lines (both clients hold equally long).
		wait_for 100 two_mapped || true
	elif [ "$mode" = paced ]; then
		wait_for 140 paced_done || true
		# Let the matching buffer reach the scene before stopping.
		sleep 0.2
	fi
	socket=no
	has_socket && socket=yes
	kill -TERM "$pid" 2>/dev/null
	wait "$pid"
	status=$?
	log=$(cat "$dir/log")
	rm -rf "$dir"
}

report() {
	if [ "$1" = ok ]; then
		echo "smoke-headless: $name: ok"
	elif [ "$1" = skip ]; then
		if [ -n "${2:-}" ]; then
			echo "smoke-headless: $name: skip ($2)"
		else
			echo "smoke-headless: $name: skip"
		fi
	else
		echo "smoke-headless: $name: FAILED ($2)"
		printf '%s\n' "$log" | grep -E '^\[(INFO|WARN|ERROR|DEBUG)\]|ssert' |
			sed 's/^/  | /'
		fail=1
	fi
}

# 0. Version flags: -v and --version print identical version output and exit 0.
name=version-flags
v_out=$("$bin" -v 2>&1)
v_rc=$?
ver_flag_out=$("$bin" --version 2>&1)
ver_flag_rc=$?
log=$(printf '%s\n%s\n' "$v_out" "$ver_flag_out")
if [ "$v_rc" -eq 0 ] && [ "$ver_flag_rc" -eq 0 ] &&
	[ "$v_out" = "$ver_flag_out" ] &&
	printf '%s\n' "$v_out" | grep -q '^tam-pane ' &&
	{ [ -z "$expected" ] || [ "$v_out" = "tam-pane $expected" ]; }; then
	report ok
else
	report bad "-v rc=$v_rc out='$v_out', --version rc=$ver_flag_rc out='$ver_flag_out', want 'tam-pane $expected'"
fi

run start-stop socket
if [ "$socket" = yes ] && [ "$status" -eq 0 ] &&
	printf '%s\n' "$log" | grep -Eq 'tam-pane startup: lua=[0-9.]+ms init=[0-9.]+ms start=[0-9.]+ms total=[0-9.]+ms'; then
	report ok
else
	report bad "socket: $socket, exit status: $status (expected startup timing log)"
fi

# 2. windows: PTY-free in-process xdg clients (sandbox-safe).
mapped_app=tam-pane-smoke
if [ -x "$xdg_client" ]; then
	run windows windows -d -s "$xdg_client $client_hold_s & $xdg_client $client_hold_s"
	mapped=$(printf '%s\n' "$log" | grep -c "window mapped: $mapped_app")
	if [ "$mapped" -eq 2 ] && [ "$status" -eq 0 ]; then report ok
	else report bad "windows mapped: $mapped of 2, exit status: $status"; fi
else
	name=windows
	report bad "smoke-xdg-client missing at $xdg_client (build with make)"
fi

# 2a. paced: Electron-like client must not be starved of frame callbacks
#     while its content waits for the size configure (B50).
name=paced
if [ -x "$xdg_client" ]; then
	run paced paced -d -s "$xdg_client --paced $client_hold_s"
	if printf '%s\n' "$log" | grep -q 'smoke-xdg-client: paced ok' &&
		printf '%s\n' "$log" | grep -q 'content visible.*app=tam-pane-smoke-paced' &&
		[ "$status" -eq 0 ]; then report ok
	else
		why=$(printf '%s\n' "$log" | grep -E 'smoke-xdg-client: paced|app=tam-pane-smoke-paced' | tail -3)
		report bad "paced client content never shown (exit status $status): $why"
	fi
else
	report bad "smoke-xdg-client missing at $xdg_client (build with make)"
fi

# 2b. tam-last: needs a PTY; skip (not fail) when /dev/ptmx is unavailable.
name=tam-last
mapped_app=tam-last
if ! command -v tam-last >/dev/null 2>&1; then
	report skip "tam-last is not installed"
elif ! have_ptmx; then
	report skip "no /dev/ptmx"
else
	run tam-last windows -d -s "tam-last -e sh -c 'sleep $client_hold_s' & tam-last -e sh -c 'sleep $client_hold_s'"
	mapped=$(printf '%s\n' "$log" | grep -c "window mapped: $mapped_app")
	if [ "$mapped" -eq 2 ] && [ "$status" -eq 0 ]; then report ok
	else report bad "windows mapped: $mapped of 2, exit status: $status"; fi
fi

# 3. IPC queries and live reload via `tam-pane msg`: valid reload succeeds,
#    broken reload returns non-zero with diagnostic and keeps running.
name=ipc-msg-reload
dir=$(mktemp -d "${TMPDIR:-/tmp}/tam-pane-smoke.XXXXXX") || exit 1
chmod 700 "$dir"
cfg="$dir/init.lua"
printf 'tp.config{ gaps = 10 }\n' >"$cfg"
env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET XDG_RUNTIME_DIR="$dir" XDG_STATE_HOME="$dir" \
	XDG_CONFIG_HOME="$dir/config" \
	WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS=1 \
	"$bin" -c "$cfg" >"$dir/log" 2>&1 &
pid=$!
wait_for 40 has_socket
wsock=$(basename "$(ls "$dir"/wayland-* 2>/dev/null | head -n 1)")
ipcsock="$dir/tam-pane/$wsock.sock"
wait_for 40 test -S "$ipcsock"
ver_out=$("$bin" msg -S "$ipcsock" version 2>&1)
ver_rc=$?
mon_out=$("$bin" msg -S "$ipcsock" monitors 2>&1)
mon_rc=$?
printf 'tp.config{ gaps = 24 }\n' >"$cfg"
rel_ok_out=$("$bin" msg -S "$ipcsock" reload 2>&1)
rel_ok_rc=$?
printf 'tp.config{ gaps = \n' >"$cfg"
rel_bad_out=$("$bin" msg -S "$ipcsock" reload 2>&1)
rel_bad_rc=$?
# A subscriber whose reader has gone away exits at once, even with no
# events coming (it used to wait for the next event, or forever).
timeout 3 sh -c '"$1" msg -S "$2" subscribe | true' sh "$bin" "$ipcsock"
sub_rc=$?
kill -TERM "$pid" 2>/dev/null
wait "$pid"
status=$?
sock_gone=no
[ ! -e "$ipcsock" ] && sock_gone=yes
log=$(cat "$dir/log")
rm -rf "$dir"
if [ "$ver_rc" -eq 0 ] && printf '%s\n' "$ver_out" | grep -q '^version	' &&
	[ "$mon_rc" -eq 0 ] && printf '%s\n' "$mon_out" | grep -q '^monitor	' &&
	[ "$rel_ok_rc" -eq 0 ] && [ "$rel_bad_rc" -ne 0 ] &&
	[ -n "$rel_bad_out" ] && [ "$sock_gone" = yes ] &&
	[ "$sub_rc" -ne 124 ] && [ "$status" -eq 0 ]; then
	report ok
else
	report bad "ver_rc=$ver_rc mon_rc=$mon_rc rel_ok=$rel_ok_rc rel_bad=$rel_bad_rc sub_rc=$sub_rc sock_gone=$sock_gone status=$status"
fi

# 4. Startup hook: runs once, after tam-pane's own WAYLAND_DISPLAY and
#    TAM_PANE_SOCKET are set, and not again on reload.
name=startup-once
dir=$(mktemp -d "${TMPDIR:-/tmp}/tam-pane-smoke.XXXXXX") || exit 1
chmod 700 "$dir"
cfg="$dir/init.lua"
started="$dir/started"
cat >"$cfg" <<EOF
tp.on('startup', function()
	tp.spawn{'sh', '-c', 'printf "%s|%s\n" "\$WAYLAND_DISPLAY" "\$TAM_PANE_SOCKET" >> "\$1"', 'sh', '$started'}
end)
EOF
env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET XDG_RUNTIME_DIR="$dir" XDG_STATE_HOME="$dir" \
	XDG_CONFIG_HOME="$dir/config" \
	WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS=1 \
	"$bin" -c "$cfg" >"$dir/log" 2>&1 &
pid=$!
wait_for 40 has_socket
wait_for 40 test -s "$started"
wsock=$(basename "$(ls "$dir"/wayland-* 2>/dev/null | head -n 1)")
ipcsock="$dir/tam-pane/$wsock.sock"
"$bin" msg -S "$ipcsock" reload >/dev/null 2>&1
wait_for 40 grep -q 'reloaded config:' "$dir/log"
sleep 0.2
kill -TERM "$pid" 2>/dev/null
wait "$pid"
status=$?
lines=$(cat "$started" 2>/dev/null)
log=$(cat "$dir/log")
rm -rf "$dir"
case $lines in
wayland-*\|"$dir"/tam-pane/wayland-*.sock) once=yes ;;
*) once=no ;;
esac
if [ "$once" = yes ] && [ "$(printf '%s\n' "$lines" | wc -l)" -eq 1 ] &&
	[ "$status" -eq 0 ]; then
	report ok
else
	report bad "startup hook output '$lines' (want one wayland-N|sock line), exit status: $status"
fi

# 5. SIGHUP shuts down cleanly (R1 finding 17), not reload.
name=sighup-shutdown
dir=$(mktemp -d "${TMPDIR:-/tmp}/tam-pane-smoke.XXXXXX") || exit 1
chmod 700 "$dir"
env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET XDG_RUNTIME_DIR="$dir" XDG_STATE_HOME="$dir" \
	XDG_CONFIG_HOME="$dir/config" \
	WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS=1 \
	"$bin" >"$dir/log" 2>&1 &
pid=$!
wait_for 40 has_socket
kill -HUP "$pid" 2>/dev/null
wait_for 40 sh -c "! kill -0 $pid 2>/dev/null"
still_alive=no
if kill -0 "$pid" 2>/dev/null; then
	still_alive=yes
	kill -TERM "$pid" 2>/dev/null
fi
wait "$pid"
status=$?
log=$(cat "$dir/log")
rm -rf "$dir"
if [ "$still_alive" = no ] && [ "$status" -eq 0 ]; then
	report ok
else
	report bad "still_alive=$still_alive exit_status=$status"
fi

# 6. Retired wlroots DRM backend options are rejected (P8 K5).
name=retired-wlroots-drm-env
dir=$(mktemp -d "${TMPDIR:-/tmp}/tam-pane-smoke.XXXXXX") || exit 1
chmod 700 "$dir"
env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET XDG_RUNTIME_DIR="$dir" XDG_STATE_HOME="$dir" \
	XDG_CONFIG_HOME="$dir/config" \
	TAM_PANE_BACKEND=wlroots WLR_BACKENDS=headless WLR_RENDERER=pixman \
	"$bin" >"$dir/log1" 2>&1
rc1=$?
env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET -u TAM_PANE_BACKEND XDG_RUNTIME_DIR="$dir" XDG_STATE_HOME="$dir" \
	XDG_CONFIG_HOME="$dir/config" \
	WLR_BACKENDS=drm WLR_RENDERER=pixman \
	"$bin" >"$dir/log2" 2>&1
rc2=$?
env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET -u TAM_PANE_BACKEND XDG_RUNTIME_DIR="$dir" XDG_STATE_HOME="$dir" \
	XDG_CONFIG_HOME="$dir/config" \
	WLR_BACKENDS=drm,libinput WLR_RENDERER=pixman \
	"$bin" >"$dir/log3" 2>&1
rc3=$?
log=$(cat "$dir/log1" "$dir/log2" "$dir/log3")
ok6=yes
if [ "$rc1" -eq 0 ] || ! grep -q 'TAM_PANE_BACKEND=wlroots was retired' "$dir/log1"; then
	ok6=no
fi
if [ "$rc2" -eq 0 ] || ! grep -q 'retired wlroots DRM backend' "$dir/log2"; then
	ok6=no
fi
if [ "$rc3" -eq 0 ] || ! grep -q 'retired wlroots DRM backend' "$dir/log3"; then
	ok6=no
fi
rm -rf "$dir"
if [ "$ok6" = yes ]; then
	report ok
else
	report bad "rc1=$rc1 rc2=$rc2 rc3=$rc3 (expected non-zero and retirement diagnostic)"
fi

# 7. Retired wlroots libinput option and invalid TAM_PANE_INPUT values are rejected (P6 0.6.2).
name=retired-wlr-libinput-env
dir=$(mktemp -d "${TMPDIR:-/tmp}/tam-pane-smoke.XXXXXX") || exit 1
chmod 700 "$dir"
env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET -u TAM_PANE_BACKEND XDG_RUNTIME_DIR="$dir" XDG_STATE_HOME="$dir" \
	XDG_CONFIG_HOME="$dir/config" \
	TAM_PANE_INPUT=wlr WLR_BACKENDS=headless WLR_RENDERER=pixman \
	"$bin" >"$dir/log1" 2>&1
rc7a=$?
env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET -u TAM_PANE_BACKEND XDG_RUNTIME_DIR="$dir" XDG_STATE_HOME="$dir" \
	XDG_CONFIG_HOME="$dir/config" \
	TAM_PANE_INPUT=bogus WLR_BACKENDS=headless WLR_RENDERER=pixman \
	"$bin" >"$dir/log2" 2>&1
rc7b=$?
log=$(cat "$dir/log1" "$dir/log2")
ok7=yes
if [ "$rc7a" -eq 0 ] || ! grep -q 'TAM_PANE_INPUT=wlr was retired' "$dir/log1"; then
	ok7=no
fi
if [ "$rc7b" -eq 0 ] || ! grep -q "unknown TAM_PANE_INPUT='bogus'" "$dir/log2"; then
	ok7=no
fi
rm -rf "$dir"
if [ "$ok7" = yes ]; then
	report ok
else
	report bad "rc7a=$rc7a rc7b=$rc7b (expected non-zero and retirement/unknown TAM_PANE_INPUT diagnostic)"
fi

# 8. Retired xkb rule compilation (TAM_PANE_KEYMAP=xkb) and invalid values are rejected (P6 0.6.5).
name=retired-xkb-keymap-env
dir=$(mktemp -d "${TMPDIR:-/tmp}/tam-pane-smoke.XXXXXX") || exit 1
chmod 700 "$dir"
env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET XDG_RUNTIME_DIR="$dir" XDG_STATE_HOME="$dir" \
	XDG_CONFIG_HOME="$dir/config" \
	TAM_PANE_KEYMAP=xkb WLR_BACKENDS=headless WLR_RENDERER=pixman \
	"$bin" >"$dir/log1" 2>&1
rc8a=$?
env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET XDG_RUNTIME_DIR="$dir" XDG_STATE_HOME="$dir" \
	XDG_CONFIG_HOME="$dir/config" \
	TAM_PANE_KEYMAP=bogus WLR_BACKENDS=headless WLR_RENDERER=pixman \
	"$bin" >"$dir/log2" 2>&1
rc8b=$?
log=$(cat "$dir/log1" "$dir/log2")
ok8=yes
if [ "$rc8a" -eq 0 ] || ! grep -q 'TAM_PANE_KEYMAP=xkb was retired' "$dir/log1"; then
	ok8=no
fi
if [ "$rc8b" -eq 0 ] || ! grep -q "unknown TAM_PANE_KEYMAP='bogus'" "$dir/log2"; then
	ok8=no
fi
rm -rf "$dir"
if [ "$ok8" = yes ]; then
	report ok
else
	report bad "rc8a=$rc8a rc8b=$rc8b (expected non-zero and retirement/unknown TAM_PANE_KEYMAP diagnostic)"
fi

# 9. Retired wlr_session option (TAM_PANE_SESSION=wlr) and invalid values are rejected (P6 0.7.2).
name=retired-wlr-session-env
dir=$(mktemp -d "${TMPDIR:-/tmp}/tam-pane-smoke.XXXXXX") || exit 1
chmod 700 "$dir"
env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET XDG_RUNTIME_DIR="$dir" XDG_STATE_HOME="$dir" \
	XDG_CONFIG_HOME="$dir/config" \
	TAM_PANE_SESSION=wlr WLR_BACKENDS=headless WLR_RENDERER=pixman \
	"$bin" >"$dir/log1" 2>&1
rc9a=$?
env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET XDG_RUNTIME_DIR="$dir" XDG_STATE_HOME="$dir" \
	XDG_CONFIG_HOME="$dir/config" \
	TAM_PANE_SESSION=bogus WLR_BACKENDS=headless WLR_RENDERER=pixman \
	"$bin" >"$dir/log2" 2>&1
rc9b=$?
log=$(cat "$dir/log1" "$dir/log2")
ok9=yes
if [ "$rc9a" -eq 0 ] || ! grep -q 'TAM_PANE_SESSION=wlr was retired' "$dir/log1"; then
	ok9=no
fi
if [ "$rc9b" -eq 0 ] || ! grep -q "unknown TAM_PANE_SESSION='bogus'" "$dir/log2"; then
	ok9=no
fi
rm -rf "$dir"
if [ "$ok9" = yes ]; then
	report ok
else
	report bad "rc9a=$rc9a rc9b=$rc9b (expected non-zero and retirement/unknown TAM_PANE_SESSION diagnostic)"
fi

# 10. Retired TAM_PANE_ALLOCATOR=wlr and invalid values are rejected (P6 0.7.5).
name=retired-wlr-allocator-env
dir=$(mktemp -d "${TMPDIR:-/tmp}/tam-pane-smoke.XXXXXX") || exit 1
chmod 700 "$dir"
env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET XDG_RUNTIME_DIR="$dir" XDG_STATE_HOME="$dir" \
	XDG_CONFIG_HOME="$dir/config" \
	TAM_PANE_ALLOCATOR=wlr WLR_BACKENDS=headless WLR_RENDERER=pixman \
	"$bin" >"$dir/log1" 2>&1
rc10a=$?
env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET XDG_RUNTIME_DIR="$dir" XDG_STATE_HOME="$dir" \
	XDG_CONFIG_HOME="$dir/config" \
	TAM_PANE_ALLOCATOR=bogus WLR_BACKENDS=headless WLR_RENDERER=pixman \
	"$bin" >"$dir/log2" 2>&1
rc10b=$?
log1=$(cat "$dir/log1")
log2=$(cat "$dir/log2")
rm -rf "$dir"
if [ "$rc10a" -ne 0 ] && [ "$rc10b" -ne 0 ] \
	&& printf '%s\n' "$log1" | grep -q "TAM_PANE_ALLOCATOR=wlr was retired" \
	&& printf '%s\n' "$log2" | grep -q "unknown TAM_PANE_ALLOCATOR='bogus'"; then
	report ok
else
	report bad "rc10a=$rc10a rc10b=$rc10b (expected non-zero and retirement/unknown TAM_PANE_ALLOCATOR diagnostic)"
fi

# 11. Retired TAM_PANE_RENDERER=wlr (P6 0.7.8) and =tam (P6 0.7.54) and
# invalid values are rejected, and the default (unset TAM_PANE_RENDERER)
# boots headless on the direct renderer (0.7.51 opt-in, 0.7.52 default).
name=retired-wlr-renderer-env
dir=$(mktemp -d "${TMPDIR:-/tmp}/tam-pane-smoke.XXXXXX") || exit 1
chmod 700 "$dir"
env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET XDG_RUNTIME_DIR="$dir" XDG_STATE_HOME="$dir" \
	XDG_CONFIG_HOME="$dir/config" \
	TAM_PANE_RENDERER=wlr WLR_BACKENDS=headless WLR_RENDERER=pixman \
	"$bin" >"$dir/log1" 2>&1
rc11a=$?
env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET XDG_RUNTIME_DIR="$dir" XDG_STATE_HOME="$dir" \
	XDG_CONFIG_HOME="$dir/config" \
	TAM_PANE_RENDERER=bogus WLR_BACKENDS=headless WLR_RENDERER=pixman \
	"$bin" >"$dir/log2" 2>&1
rc11b=$?
env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET XDG_RUNTIME_DIR="$dir" XDG_STATE_HOME="$dir" \
	XDG_CONFIG_HOME="$dir/config" \
	TAM_PANE_RENDERER=tam WLR_BACKENDS=headless WLR_RENDERER=pixman \
	"$bin" >"$dir/log3" 2>&1
rc11c=$?
log1=$(cat "$dir/log1")
log2=$(cat "$dir/log2")
log3=$(cat "$dir/log3")
rm -rf "$dir"
if [ "$rc11a" -ne 0 ] && [ "$rc11b" -ne 0 ] && [ "$rc11c" -ne 0 ] \
	&& printf '%s\n' "$log1" | grep -q "TAM_PANE_RENDERER=wlr was retired" \
	&& printf '%s\n' "$log3" | grep -q "TAM_PANE_RENDERER=tam was retired" \
	&& printf '%s\n' "$log2" | grep -q "unknown TAM_PANE_RENDERER='bogus'"; then
	dir=$(mktemp -d "${TMPDIR:-/tmp}/tam-pane-smoke.XXXXXX") || exit 1
	chmod 700 "$dir"
	env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET -u TAM_PANE_RENDERER \
		XDG_RUNTIME_DIR="$dir" XDG_STATE_HOME="$dir" \
		XDG_CONFIG_HOME="$dir/config" \
		WLR_BACKENDS=headless WLR_RENDERER=pixman \
		WLR_HEADLESS_OUTPUTS=1 \
		"$bin" >"$dir/log" 2>&1 &
	pid=$!
	wait_for 40 has_socket
	socket=no
	has_socket && socket=yes
	kill -TERM "$pid" 2>/dev/null
	wait "$pid"
	status=$?
	log=$(cat "$dir/log")
	rm -rf "$dir"
	if [ "$socket" = yes ] && [ "$status" -eq 0 ] &&
		printf '%s\n' "$log" | grep -q "renderer: tam egl (direct Mesa EGL/GLES2)"; then
		report ok
	else
		report bad "socket=$socket status=$status (expected tam-egl headless boot)"
	fi
else
	report bad "rc11a=$rc11a rc11b=$rc11b rc11c=$rc11c (expected non-zero and retirement/unknown TAM_PANE_RENDERER diagnostic)"
fi

# 12. Retired TAM_PANE_XCURSOR=wlr and invalid values are rejected, and a
# default boot loads a fixture theme through the tam loader (P6 0.7.12).
name=xcursor-env
dir=$(mktemp -d "${TMPDIR:-/tmp}/tam-pane-smoke.XXXXXX") || exit 1
chmod 700 "$dir"
env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET XDG_RUNTIME_DIR="$dir" XDG_STATE_HOME="$dir" \
	XDG_CONFIG_HOME="$dir/config" \
	TAM_PANE_XCURSOR=wlr WLR_BACKENDS=headless WLR_RENDERER=pixman \
	"$bin" >"$dir/log1" 2>&1
rc12a=$?
env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET XDG_RUNTIME_DIR="$dir" XDG_STATE_HOME="$dir" \
	XDG_CONFIG_HOME="$dir/config" \
	TAM_PANE_XCURSOR=bogus WLR_BACKENDS=headless WLR_RENDERER=pixman \
	"$bin" >"$dir/log2" 2>&1
rc12b=$?
log1=$(cat "$dir/log1")
log2=$(cat "$dir/log2")
mkdir -p "$dir/icons/default/cursors"
dump_rc=1
if [ -x build/tests/test_xcursor ]; then
	build/tests/test_xcursor --dump "$dir/icons/default/cursors/default" >"$dir/dump" 2>&1
	dump_rc=$?
fi
rm -rf "$dir"
if [ "$rc12a" -ne 0 ] && [ "$rc12b" -ne 0 ] \
	&& printf '%s\n' "$log1" | grep -q "TAM_PANE_XCURSOR=wlr was retired" \
	&& printf '%s\n' "$log2" | grep -q "unknown TAM_PANE_XCURSOR='bogus'" \
	&& [ "$dump_rc" -eq 0 ]; then
	fixdir=$(mktemp -d "${TMPDIR:-/tmp}/tam-pane-xcursor.XXXXXX") || exit 1
	chmod 700 "$fixdir"
	mkdir -p "$fixdir/icons/default/cursors"
	build/tests/test_xcursor --dump "$fixdir/icons/default/cursors/default" >/dev/null 2>&1
	export XCURSOR_PATH="$fixdir/icons"
	run xcursor-tam socket -d
	unset XCURSOR_PATH
	rm -rf "$fixdir"
	if [ "$socket" = yes ] && [ "$status" -eq 0 ] &&
		printf '%s\n' "$log" | grep -q "tam xcursor: loaded 'default'"; then
		report ok
	else
		report bad "socket=$socket status=$status dump_rc=$dump_rc (expected tam xcursor load on default headless boot)"
	fi
else
	log=$(printf '%s\n%s\n' "$log1" "$log2")
	report bad "rc12a=$rc12a rc12b=$rc12b dump_rc=$dump_rc (expected non-zero and retirement/unknown TAM_PANE_XCURSOR diagnostics)"
fi

# 13. Retired TAM_PANE_CURSOR=wlr and invalid values are rejected, and an
# unset default boots headless on the tam cursor path (P6 0.7.18).
name=cursor-env
dir=$(mktemp -d "${TMPDIR:-/tmp}/tam-pane-smoke.XXXXXX") || exit 1
chmod 700 "$dir"
env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET -u TAM_PANE_CURSOR \
	XDG_RUNTIME_DIR="$dir" XDG_STATE_HOME="$dir" \
	XDG_CONFIG_HOME="$dir/config" \
	TAM_PANE_CURSOR=wlr WLR_BACKENDS=headless WLR_RENDERER=pixman \
	"$bin" >"$dir/log1" 2>&1
rc13a=$?
env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET -u TAM_PANE_CURSOR \
	XDG_RUNTIME_DIR="$dir" XDG_STATE_HOME="$dir" \
	XDG_CONFIG_HOME="$dir/config" \
	TAM_PANE_CURSOR=bogus WLR_BACKENDS=headless WLR_RENDERER=pixman \
	"$bin" >"$dir/log2" 2>&1
rc13b=$?
log1=$(cat "$dir/log1")
log2=$(cat "$dir/log2")
rm -rf "$dir"
if [ "$rc13a" -ne 0 ] && [ "$rc13b" -ne 0 ] \
	&& printf '%s\n' "$log1" | grep -q "TAM_PANE_CURSOR=wlr was retired" \
	&& printf '%s\n' "$log2" | grep -q "unknown TAM_PANE_CURSOR='bogus'"; then
	dir=$(mktemp -d "${TMPDIR:-/tmp}/tam-pane-smoke.XXXXXX") || exit 1
	chmod 700 "$dir"
	env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET -u TAM_PANE_CURSOR \
		XDG_RUNTIME_DIR="$dir" XDG_STATE_HOME="$dir" \
		XDG_CONFIG_HOME="$dir/config" \
		WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS=1 \
		"$bin" >"$dir/log" 2>&1 &
	pid=$!
	wait_for 40 has_socket
	socket=no
	has_socket && socket=yes
	kill -TERM "$pid" 2>/dev/null
	wait "$pid"
	status=$?
	log=$(cat "$dir/log")
	rm -rf "$dir"
	if [ "$socket" = yes ] && [ "$status" -eq 0 ] &&
		printf '%s\n' "$log" | grep -q "cursor: tam (layout-constrained, own output cursors)"; then
		report ok
	else
		report bad "socket=$socket status=$status (expected default cursor: tam headless boot)"
	fi
else
	log=$(printf '%s\n%s\n' "$log1" "$log2")
	report bad "rc13a=$rc13a rc13b=$rc13b (expected non-zero and retirement/unknown TAM_PANE_CURSOR diagnostics)"
fi

# 14. Retired TAM_PANE_SCENE=wlr and invalid values are rejected, and an
# unset default boots headless on the tam present path (P6 0.7.23).
name=scene-env
dir=$(mktemp -d "${TMPDIR:-/tmp}/tam-pane-smoke.XXXXXX") || exit 1
chmod 700 "$dir"
env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET -u TAM_PANE_SCENE \
	XDG_RUNTIME_DIR="$dir" XDG_STATE_HOME="$dir" \
	XDG_CONFIG_HOME="$dir/config" \
	TAM_PANE_SCENE=wlr WLR_BACKENDS=headless WLR_RENDERER=pixman \
	"$bin" >"$dir/log1" 2>&1
rc14a=$?
env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET -u TAM_PANE_SCENE \
	XDG_RUNTIME_DIR="$dir" XDG_STATE_HOME="$dir" \
	XDG_CONFIG_HOME="$dir/config" \
	TAM_PANE_SCENE=bogus WLR_BACKENDS=headless WLR_RENDERER=pixman \
	"$bin" >"$dir/log2" 2>&1
rc14b=$?
log1=$(cat "$dir/log1")
log2=$(cat "$dir/log2")
rm -rf "$dir"
if [ "$rc14a" -ne 0 ] && [ "$rc14b" -ne 0 ] \
	&& printf '%s\n' "$log1" | grep -q "TAM_PANE_SCENE=wlr was retired" \
	&& printf '%s\n' "$log2" | grep -q "unknown TAM_PANE_SCENE='bogus'"; then
	dir=$(mktemp -d "${TMPDIR:-/tmp}/tam-pane-smoke.XXXXXX") || exit 1
	chmod 700 "$dir"
	env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET -u TAM_PANE_SCENE \
		XDG_RUNTIME_DIR="$dir" XDG_STATE_HOME="$dir" \
		XDG_CONFIG_HOME="$dir/config" \
		WLR_BACKENDS=headless WLR_RENDERER=pixman \
		WLR_HEADLESS_OUTPUTS=1 \
		"$bin" >"$dir/log" 2>&1 &
	pid=$!
	wait_for 40 has_socket
	socket=no
	has_socket && socket=yes
	kill -TERM "$pid" 2>/dev/null
	wait "$pid"
	status=$?
	log=$(cat "$dir/log")
	rm -rf "$dir"
	if [ "$socket" = yes ] && [ "$status" -eq 0 ] &&
		printf '%s\n' "$log" | grep -q "scene: tam (render list)"; then
		report ok
	else
		report bad "socket=$socket status=$status (expected default scene: tam headless boot)"
	fi
else
	log=$(printf '%s\n%s\n' "$log1" "$log2")
	report bad "rc14a=$rc14a rc14b=$rc14b (expected non-zero and retirement/unknown TAM_PANE_SCENE diagnostics)"
fi

# 15. Retired TAM_PANE_HEADLESS=wlr and invalid values are rejected, and an
# unset default boots the own headless backend (P6 0.7.26).
name=headless-env
dir=$(mktemp -d "${TMPDIR:-/tmp}/tam-pane-smoke.XXXXXX") || exit 1
chmod 700 "$dir"
env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET -u TAM_PANE_HEADLESS \
	XDG_RUNTIME_DIR="$dir" XDG_STATE_HOME="$dir" \
	XDG_CONFIG_HOME="$dir/config" \
	TAM_PANE_HEADLESS=wlr WLR_BACKENDS=headless WLR_RENDERER=pixman \
	"$bin" >"$dir/log1" 2>&1
rc15a=$?
env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET -u TAM_PANE_HEADLESS \
	XDG_RUNTIME_DIR="$dir" XDG_STATE_HOME="$dir" \
	XDG_CONFIG_HOME="$dir/config" \
	TAM_PANE_HEADLESS=bogus WLR_BACKENDS=headless WLR_RENDERER=pixman \
	"$bin" >"$dir/log2" 2>&1
rc15b=$?
log1=$(cat "$dir/log1")
log2=$(cat "$dir/log2")
rm -rf "$dir"
if [ "$rc15a" -ne 0 ] && [ "$rc15b" -ne 0 ] \
	&& printf '%s\n' "$log1" | grep -q "TAM_PANE_HEADLESS=wlr was retired" \
	&& printf '%s\n' "$log2" | grep -q "unknown TAM_PANE_HEADLESS='bogus'"; then
	dir=$(mktemp -d "${TMPDIR:-/tmp}/tam-pane-smoke.XXXXXX") || exit 1
	chmod 700 "$dir"
	env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET -u TAM_PANE_HEADLESS \
		XDG_RUNTIME_DIR="$dir" XDG_STATE_HOME="$dir" \
		XDG_CONFIG_HOME="$dir/config" \
		WLR_BACKENDS=headless WLR_RENDERER=pixman \
		WLR_HEADLESS_OUTPUTS=1 \
		"$bin" >"$dir/log" 2>&1 &
	pid=$!
	wait_for 40 has_socket
	socket=no
	has_socket && socket=yes
	kill -TERM "$pid" 2>/dev/null
	wait "$pid"
	status=$?
	log=$(cat "$dir/log")
	rm -rf "$dir"
	if [ "$socket" = yes ] && [ "$status" -eq 0 ] &&
		printf '%s\n' "$log" | grep -q "headless: tam ("; then
		report ok
	else
		report bad "socket=$socket status=$status (expected default tam headless boot)"
	fi
else
	log=$(printf '%s\n%s\n' "$log1" "$log2")
	report bad "rc15a=$rc15a rc15b=$rc15b (expected non-zero and retirement/unknown TAM_PANE_HEADLESS diagnostics)"
fi

# 16. Retired/unknown TAM_PANE_NESTED is rejected, and unset TAM_PANE_NESTED
# boots a nested compositor under a headless host (P6 0.7.29).
name=nested-env
dir=$(mktemp -d "${TMPDIR:-/tmp}/tam-pane-smoke.XXXXXX") || exit 1
chmod 700 "$dir"
env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET -u TAM_PANE_NESTED \
	XDG_RUNTIME_DIR="$dir" XDG_STATE_HOME="$dir" \
	XDG_CONFIG_HOME="$dir/config" \
	TAM_PANE_NESTED=wlr WLR_BACKENDS=headless WLR_RENDERER=pixman \
	"$bin" >"$dir/log1" 2>&1
rc16a=$?
env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET -u TAM_PANE_NESTED \
	XDG_RUNTIME_DIR="$dir" XDG_STATE_HOME="$dir" \
	XDG_CONFIG_HOME="$dir/config" \
	TAM_PANE_NESTED=bogus WLR_BACKENDS=headless WLR_RENDERER=pixman \
	"$bin" >"$dir/log2" 2>&1
rc16b=$?
log1=$(cat "$dir/log1")
log2=$(cat "$dir/log2")
rm -rf "$dir"
if [ "$rc16a" -ne 0 ] && [ "$rc16b" -ne 0 ] \
	&& printf '%s\n' "$log1" | grep -q "TAM_PANE_NESTED=wlr was retired" \
	&& printf '%s\n' "$log2" | grep -q "unknown TAM_PANE_NESTED='bogus'"; then
	hostdir=$(mktemp -d "${TMPDIR:-/tmp}/tam-pane-nested-host.XXXXXX") || exit 1
	childdir=$(mktemp -d "${TMPDIR:-/tmp}/tam-pane-nested-child.XXXXXX") || exit 1
	chmod 700 "$hostdir" "$childdir"
	env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET -u TAM_PANE_NESTED \
		XDG_RUNTIME_DIR="$hostdir" XDG_STATE_HOME="$hostdir" \
		XDG_CONFIG_HOME="$hostdir/config" \
		WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS=1 \
		"$bin" >"$hostdir/log" 2>&1 &
	hostpid=$!
	dir=$hostdir
	wait_for 40 has_socket
	host_socket=no
	has_socket && host_socket=yes
	child_socket=no
	child_log=
	if [ "$host_socket" = yes ]; then
		host_display=$(ls -1 "$hostdir"/wayland-* 2>/dev/null | head -1 || true)
		env -u DISPLAY -u TAM_PANE_SOCKET -u TAM_PANE_NESTED \
			XDG_RUNTIME_DIR="$childdir" XDG_STATE_HOME="$childdir" \
			XDG_CONFIG_HOME="$childdir/config" \
			WAYLAND_DISPLAY="$host_display" \
			WLR_BACKENDS=wayland WLR_WL_OUTPUTS=1 WLR_RENDERER=pixman \
			"$bin" >"$childdir/log" 2>&1 &
		childpid=$!
		dir=$childdir
		wait_for 40 has_socket
		has_socket && child_socket=yes
		kill -TERM "$childpid" 2>/dev/null
		wait "$childpid" 2>/dev/null || true
		child_log=$(cat "$childdir/log")
	fi
	kill -TERM "$hostpid" 2>/dev/null
	wait "$hostpid" 2>/dev/null || true
	rm -rf "$hostdir" "$childdir"
	if [ "$child_socket" = yes ] &&
		printf '%s\n' "$child_log" | grep -q "nested: tam ("; then
		log=$child_log
		report ok
	else
		log=$child_log
		report bad "host_socket=$host_socket child_socket=$child_socket (expected default nested: tam boot)"
	fi
else
	log=$(printf '%s\n%s\n' "$log1" "$log2")
	report bad "rc16a=$rc16a rc16b=$rc16b (expected non-zero and retirement/unknown TAM_PANE_NESTED diagnostics)"
fi

# 17. Retired TAM_PANE_NODES=wlr and invalid values are rejected, and an
# unset default boots tam nodes (P6 0.7.44).
name=nodes-env
dir=$(mktemp -d "${TMPDIR:-/tmp}/tam-pane-smoke.XXXXXX") || exit 1
chmod 700 "$dir"
env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET -u TAM_PANE_NODES \
	XDG_RUNTIME_DIR="$dir" XDG_STATE_HOME="$dir" \
	XDG_CONFIG_HOME="$dir/config" \
	TAM_PANE_NODES=wlr WLR_BACKENDS=headless WLR_RENDERER=pixman \
	"$bin" >"$dir/log1" 2>&1
rc17a=$?
env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET -u TAM_PANE_NODES \
	XDG_RUNTIME_DIR="$dir" XDG_STATE_HOME="$dir" \
	XDG_CONFIG_HOME="$dir/config" \
	TAM_PANE_NODES=bogus WLR_BACKENDS=headless WLR_RENDERER=pixman \
	"$bin" >"$dir/log2" 2>&1
rc17b=$?
log1=$(cat "$dir/log1")
log2=$(cat "$dir/log2")
rm -rf "$dir"
if [ "$rc17a" -ne 0 ] && [ "$rc17b" -ne 0 ] \
	&& printf '%s\n' "$log1" | grep -q "TAM_PANE_NODES=wlr was retired" \
	&& printf '%s\n' "$log2" | grep -q "unknown TAM_PANE_NODES='bogus'"; then
	dir=$(mktemp -d "${TMPDIR:-/tmp}/tam-pane-smoke.XXXXXX") || exit 1
	chmod 700 "$dir"
	env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET -u TAM_PANE_NODES \
		XDG_RUNTIME_DIR="$dir" XDG_STATE_HOME="$dir" \
		XDG_CONFIG_HOME="$dir/config" \
		WLR_BACKENDS=headless WLR_RENDERER=pixman \
		WLR_HEADLESS_OUTPUTS=1 \
		"$bin" >"$dir/log" 2>&1 &
	pid=$!
	wait_for 40 has_socket
	socket=no
	has_socket && socket=yes
	kill -TERM "$pid" 2>/dev/null
	wait "$pid"
	status=$?
	log=$(cat "$dir/log")
	rm -rf "$dir"
	if [ "$socket" = yes ] && [ "$status" -eq 0 ] &&
		printf '%s\n' "$log" | grep -q "nodes: tam (freeze, lock, chrome, live clients)"; then
		report ok
	else
		report bad "socket=$socket status=$status (expected default nodes: tam headless boot)"
	fi
else
	log=$(printf '%s\n%s\n' "$log1" "$log2")
	report bad "rc17a=$rc17a rc17b=$rc17b (expected non-zero and retirement/unknown TAM_PANE_NODES diagnostics)"
fi

# 18. Retired backend autocreate: other WLR_BACKENDS values and DISPLAY
# probing are rejected instead of guessed (P6 0.7.56).
name=retired-backend-autocreate
dir=$(mktemp -d "${TMPDIR:-/tmp}/tam-pane-smoke.XXXXXX") || exit 1
chmod 700 "$dir"
env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET XDG_RUNTIME_DIR="$dir" XDG_STATE_HOME="$dir" \
	XDG_CONFIG_HOME="$dir/config" \
	WLR_BACKENDS=bogus WLR_RENDERER=pixman \
	"$bin" >"$dir/log1" 2>&1
rc18a=$?
env -u WAYLAND_DISPLAY -u TAM_PANE_SOCKET XDG_RUNTIME_DIR="$dir" XDG_STATE_HOME="$dir" \
	XDG_CONFIG_HOME="$dir/config" \
	DISPLAY=:99 WLR_RENDERER=pixman \
	"$bin" >"$dir/log2" 2>&1
rc18b=$?
log1=$(cat "$dir/log1")
log2=$(cat "$dir/log2")
rm -rf "$dir"
if [ "$rc18a" -ne 0 ] && [ "$rc18b" -ne 0 ] \
	&& printf '%s\n' "$log1" | grep -q "backend autocreate was retired" \
	&& printf '%s\n' "$log2" | grep -q "backend autocreate was retired"; then
	report ok
else
	log=$(printf '%s\n%s\n' "$log1" "$log2")
	report bad "rc18a=$rc18a rc18b=$rc18b (expected non-zero and autocreate retirement diagnostic)"
fi

# 19. IPC insert-text (KB04, 0.9.0): replies focus-changed with no focused
# window and rejects an over-limit length.
name=ipc-insert-text
dir=$(mktemp -d "${TMPDIR:-/tmp}/tam-pane-smoke.XXXXXX") || exit 1
chmod 700 "$dir"
env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET XDG_RUNTIME_DIR="$dir" XDG_STATE_HOME="$dir" \
	XDG_CONFIG_HOME="$dir/config" \
	WLR_BACKENDS=headless WLR_RENDERER=pixman \
	WLR_HEADLESS_OUTPUTS=1 \
	"$bin" >"$dir/log" 2>&1 &
pid=$!
wait_for 40 has_socket
sock=""
for s in "$dir"/tam-pane/*.sock; do
	[ -S "$s" ] && sock="$s" && break
done
if [ -n "$sock" ]; then
	out19=$(printf 'hello' | "$bin" msg -S "$sock" insert-text 0x1 2>&1)
	rc19a=$?
	printf '' | "$bin" msg -S "$sock" insert-text 0x1 40001 >/dev/null 2>&1
	rc19b=$?
else
	out19=""
	rc19a=1
	rc19b=0
fi
kill -TERM "$pid" 2>/dev/null
wait "$pid"
log=$(cat "$dir/log")
rm -rf "$dir"
if [ "$rc19a" -eq 0 ] && [ "$out19" = "focus-changed" ] && [ "$rc19b" -ne 0 ]; then
	report ok
else
	report bad "rc19a=$rc19a out19='$out19' rc19b=$rc19b (expected focus-changed and over-limit reject)"
fi

exit "$fail"
