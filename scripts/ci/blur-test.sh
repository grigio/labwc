#!/usr/bin/env bash
# Build a tiny ext-background-effect-v1 client, run it against a headless
# labwc instance and check that the compositor created a blur node for it.
set -eu

if [ $# -ne 1 ]; then
	echo "usage: $0 <builddir>" >&2
	exit 2
fi

builddir=$(cd "$1" && pwd)
repo=$(cd "$(dirname "$0")/../.." && pwd)
tmp=$(mktemp -d)
runtime="$tmp/runtime"
config="$tmp/config"
mkdir -p "$runtime" "$config"

pid=
cleanup() {
	if [ -n "$pid" ]; then
		kill -TERM "$pid" 2>/dev/null || true
		wait "$pid" 2>/dev/null || true
	fi
	rm -rf "$tmp"
}
trap cleanup EXIT

wayland_scanner=${WAYLAND_SCANNER:-wayland-scanner}
wayland_protocols_dir=$(pkg-config --variable=pkgdatadir wayland-protocols)
xdg_shell_xml="$wayland_protocols_dir/stable/xdg-shell/xdg-shell.xml"
background_effect_xml="$repo/protocols/ext-background-effect-v1.xml"

"$wayland_scanner" client-header "$xdg_shell_xml" \
	"$tmp/xdg-shell-client-protocol.h"
"$wayland_scanner" private-code "$xdg_shell_xml" \
	"$tmp/xdg-shell-protocol.c"
"$wayland_scanner" client-header "$background_effect_xml" \
	"$tmp/ext-background-effect-v1-client-protocol.h"
"$wayland_scanner" private-code "$background_effect_xml" \
	"$tmp/ext-background-effect-v1-protocol.c"

client="$tmp/labwc-blur-test"
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror \
	-I"$tmp" $(pkg-config --cflags wayland-client) \
	"$repo/scripts/ci/blur-test-client.c" \
	"$tmp/xdg-shell-protocol.c" \
	"$tmp/ext-background-effect-v1-protocol.c" \
	$(pkg-config --libs wayland-client) -o "$client"

export XDG_RUNTIME_DIR="$runtime"
export WLR_BACKENDS=headless
export WLR_RENDERER_FORCE_SOFTWARE=1
export XCURSOR_THEME=Adwaita
socket=labwc-blur-test
log="$tmp/labwc.log"
"$builddir/labwc" -C "$config" --socket "$socket" -d >"$log" 2>&1 &
pid=$!

for _ in $(seq 1 100); do
	if [ -S "$runtime/$socket" ]; then
		break
	fi
	if ! kill -0 "$pid" 2>/dev/null; then
		cat "$log" >&2
		echo "labwc exited before creating the Wayland socket" >&2
		exit 1
	fi
	sleep 0.05
done
if [ ! -S "$runtime/$socket" ]; then
	cat "$log" >&2
	echo "timed out waiting for the Wayland socket" >&2
	exit 1
fi

if ! WAYLAND_DISPLAY="$socket" "$client"; then
	cat "$log" >&2
	echo "blur test client failed" >&2
	exit 1
fi

if ! grep -q "ext-background-effect-v1: created 1 blur node(s)" "$log"; then
	cat "$log" >&2
	echo "labwc did not create a blur node for the test client" >&2
	exit 1
fi

echo "blur runtime test passed"
