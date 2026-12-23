#!/usr/bin/env bash
# Runs both SDL cubes against a headless Weston of their own, started and stopped here (why: tests/bench_headless.sh).
#
# usage: tests/examples/sdl_cube/headless.sh <build-dir> [folder for the pictures]
set -euo pipefail
build="${1:?build dir, e.g. build/clang-debug}"
[ $# -ge 2 ] && { mkdir -p "$2"; pictures="$(realpath "$2")"; }

export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-$(mktemp -d)}"
socket="vkl-cube-$$"
weston --backend=headless --renderer=pixman --socket="$socket" --width=1024 --height=768 >/dev/null 2>&1 &
compositor=$!
trap 'kill "$compositor" 2>/dev/null || true' EXIT

for _ in $(seq 50); do [ -S "$XDG_RUNTIME_DIR/$socket" ] && break; sleep 0.1; done
answered=$(WAYLAND_DISPLAY="$socket" WAYLAND_DEBUG=client timeout -s KILL 2 weston-simple-shm 2>&1 | grep -c 'frame(new id' || true)
if [ "$answered" -lt 10 ]; then
    echo "compositor not repainting ($answered frame requests in 2 s): not running the cubes" >&2
    exit 3
fi

cd "$build/bin"
for cube in vkl_example_sdl_cube vkl_example_sdl_cube_vulkan; do
    [ -n "${pictures:-}" ] && { mkdir -p "$pictures/$cube"; export VKL_CUBE_SHOTS="$pictures/$cube"; }
    WAYLAND_DISPLAY="$socket" timeout -s KILL 60 "./$cube" --check
done
