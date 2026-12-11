#!/bin/sh
set -eu
rt=$(mktemp -d /tmp/tam-output-proof.XXXXXX)
trap 'kill "$pid" 2>/dev/null || :; wait "$pid" 2>/dev/null || :; rm -rf "$rt"' EXIT
chmod 700 "$rt"
env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET XDG_RUNTIME_DIR="$rt" XDG_STATE_HOME="$rt" XDG_CONFIG_HOME="$rt/config" WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS=1 ./build/tam-pane >"$rt/log" 2>&1 &
pid=$!
i=0
while :; do
    for socket in "$rt"/tam-pane/wayland-*.sock; do
        [ ! -S "$socket" ] || break 2
    done
    i=$((i+1))
    [ "$i" -lt 100 ]
    sleep 0.05
done
display=${socket##*/}
display=${display%.sock}
XDG_RUNTIME_DIR="$rt" WAYLAND_DISPLAY="$display" ./build/tam-pane-output 'HEADLESS-1,1,1024,768,60000,120,80,1.5,0'
./build/tam-pane msg -S "$socket" monitors | grep -E 'x=120.*y=80.*phys_w=1024.*phys_h=768.*scale=1.50'
if XDG_RUNTIME_DIR="$rt" WAYLAND_DISPLAY="$display" ./build/tam-pane-output 'NONEXISTENT,1,1024,768,60000,0,0,1,0'; then exit 1; fi
printf 'headless apply succeeded; unknown output rejected\n'
