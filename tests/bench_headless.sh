#!/usr/bin/env bash
# Runs the bench against its own headless Weston, started and stopped here.
#
# Why a private compositor per run: a Weston left over from an earlier run can
# stop answering frame callbacks; then every FIFO present (any client, even
# weston-simple-shm) blocks forever. Seen and proven with WAYLAND_DEBUG=client:
# frame requests, zero "done" events. A compositor that lives exactly as long
# as this script can't be stale.
#
# usage: tests/bench_headless.sh <build-dir> [frames] [windows]
set -euo pipefail
build="${1:?build dir, e.g. build/clang-debug}"
frames="${2:-60}"
windows="${3:-2}"

export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-$(mktemp -d)}"
socket="vkl-bench-$$"
weston --backend=headless --renderer=pixman --socket="$socket" --width=2300 --height=820 >/dev/null 2>&1 &
compositor=$!
trap 'kill "$compositor" 2>/dev/null || true' EXIT

# Wait for the socket, then prove the compositor answers frame callbacks
for _ in $(seq 50); do [ -S "$XDG_RUNTIME_DIR/$socket" ] && break; sleep 0.1; done
answered=$(WAYLAND_DISPLAY="$socket" WAYLAND_DEBUG=client timeout -s KILL 2 weston-simple-shm 2>&1 | grep -c 'frame(new id' || true)
if [ "$answered" -lt 10 ]; then
    echo "compositor not repainting ($answered frame requests in 2 s): not running the bench" >&2
    exit 3
fi

cd "$build/bin"
WAYLAND_DISPLAY="$socket" SDL_VIDEO_DRIVER=wayland timeout -s KILL 120 ./vkl_bench --frames "$frames" --windows "$windows"
