#!/bin/sh
# macOS: the Mind map page end to end (tests/workspace/mindmap_cdp.mjs, as mindmap_e2e.ps1 on Windows): a new map,
# Tab / Enter add topics, fold, mouse drag re-parents, undo / redo, arrows, Delete, note, zoom and fit, PNG and SVG
# export (files in a test download folder), reload, two tabs in step, bad data, back after a restart.
# Covers: WRK-004
#
# One fresh profile under /tmp (--use-mock-keychain --veyra-test-file-keystore: nothing touches the login keychain),
# the test-only CDP port; input is bridge commands and DevTools Input events, never OS input. Two runs: "main", then
# "restart". Prints PASS / FAIL / INFO lines; exit code 0 = pass.
#
#   tests/workspace/mindmap_e2e_mac.sh [path/to/Veyra.app] [--keep]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
keep=${2:-}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }

run=$(mktemp -d /tmp/veyra-mindmap-XXXXXX)
profile="$run/profile"
downloads="$run/downloads"
mkdir -p "$profile" "$downloads"
free_port() { node -e 'const s = require("net").createServer(); s.listen(0, "127.0.0.1", () => { console.log(s.address().port); s.close(); })'; }
echo "Profile: $profile"

code=0
VEYRA_MM_IDS='{}'
export VEYRA_MM_IDS
for phase in main restart; do
  port=$(free_port)
  echo "--- phase $phase (CDP port $port)"
  open -n "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
    "--veyra-test-remote-debugging-port=$port" --veyra-shields-no-update --disable-backgrounding-occluded-windows \
    "--veyra-download-dir=$downloads"
  pid=""
  i=0
  while [ $i -lt 600 ]; do
    pid=$(pgrep -f -- "MacOS/Veyra --veyra-user-data-dir=$profile" | head -1)
    [ -n "$pid" ] && break
    sleep 0.1; i=$((i + 1))
  done
  [ -n "$pid" ] || { echo "FAIL  Veyra did not start"; code=1; break; }
  node --no-warnings "$here/mindmap_cdp.mjs" "$port" mac "$phase" "$downloads" > "$run/$phase.out" 2>&1
  code=$?
  cat "$run/$phase.out"
  ids=$(sed -n 's/^IDS //p' "$run/$phase.out" | tail -1)
  [ -n "$ids" ] && VEYRA_MM_IDS=$ids && export VEYRA_MM_IDS
  if [ "$phase" = main ]; then
    i=0
    while kill -0 "$pid" 2>/dev/null && [ $i -lt 300 ]; do sleep 0.1; i=$((i + 1)); done
    kill -0 "$pid" 2>/dev/null && { echo "FAIL  the browser did not quit"; code=1; }
  fi
  if kill -0 "$pid" 2>/dev/null; then
    kill "$pid" 2>/dev/null
    i=0
    while kill -0 "$pid" 2>/dev/null && [ $i -lt 150 ]; do sleep 0.1; i=$((i + 1)); done
    kill -0 "$pid" 2>/dev/null && kill -9 "$pid"
  fi
  [ $code -eq 0 ] || break
done
[ "$keep" = "--keep" ] || rm -rf "$run"
if [ $code -eq 0 ]; then echo "Mind map end-to-end check (macOS): PASS"; exit 0; fi
echo "Mind map end-to-end check (macOS): FAIL"; exit 1
