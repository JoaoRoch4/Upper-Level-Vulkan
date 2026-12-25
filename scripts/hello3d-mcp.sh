#!/usr/bin/env bash
# The "hello3d" MCP server (.mcp.json): vendor/hello3dmcp-server on stdio, and
# its page (vendor/hello3dmcp-frontend) on http://localhost:5173.
#
# stdout is the MCP protocol's: everything else goes to stderr, or to the logs
# in $TMPDIR/hello3d-<uid>/.
set -euo pipefail

here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
vendor=$here/../vendor
state=${TMPDIR:-/tmp}/hello3d-$(id -u)
(umask 077 && mkdir -p "$state")

# install <folder> [npm option...]: what its package-lock.json says, only when
# missing. npm writes node_modules/.package-lock.json last, so an install cut
# short is done again. The lock is for two sessions starting at once.
install() {
  local folder=$1
  shift
  (
    flock 8
    [ -f "$folder/node_modules/.package-lock.json" ] && exit 0
    cd "$folder"
    npm ci --no-audit --no-fund --loglevel=error "$@" >&2
  ) 8< "$folder"
}

# The page's half, started by the other one below. The lock is held by Vite
# itself, for as long as it runs: a second one never starts.
if [ "${1:-}" = --page ]; then
  exec 9> "$state/vite.lock"
  flock -n 9 || exit 0
  exec > "$state/vite.log" 2>&1
  install "$vendor/hello3dmcp-frontend"
  cd "$vendor/hello3dmcp-frontend"
  exec node node_modules/vite/bin/vite.js --host 127.0.0.1 --port 5173 --strictPort
fi

install "$vendor/hello3dmcp-server" --omit=dev
# In a session of its own: it outlives this server, for the next one.
setsid nice -n 10 "$here/hello3d-mcp.sh" --page < /dev/null > /dev/null 2>&1 &

exec node "$vendor/hello3dmcp-server/server.js"
