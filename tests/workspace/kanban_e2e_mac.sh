#!/bin/sh
# macOS: the Kanban board page end to end (tests/workspace/kanban_cdp.mjs, as kanban_e2e.ps1 on Windows): a new
# board, cards, mouse drags, keys, colors, undo / redo, reload, two tabs in step, deleted then restored, bad data,
# checklists inside cards, colors under every theme / finish / palette, priority labels, the card menu (kanban_looks.mjs),
# a 320-card board with no slow frame, back after a restart. VEYRA_KB_SHOTS=<folder> saves light and dark screenshots.
# Covers: WRK-002
#
# One fresh profile under /tmp (--use-mock-keychain --veyra-test-file-keystore: nothing touches the login keychain),
# the test-only CDP port; input is bridge commands and DevTools Input events, never OS input. Two runs: "main", then
# "restart". Prints PASS / FAIL / INFO lines; exit code 0 = pass.
#
#   tests/workspace/kanban_e2e_mac.sh [path/to/Veyra.app] [--keep]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
keep=${2:-}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }

run=$(mktemp -d /tmp/veyra-kanban-XXXXXX)
profile="$run/profile"
mkdir -p "$profile"
free_port() { node -e 'const s = require("net").createServer(); s.listen(0, "127.0.0.1", () => { console.log(s.address().port); s.close(); })'; }
echo "Profile: $profile"

code=0
VEYRA_KB_IDS='{}'
export VEYRA_KB_IDS
for phase in main restart; do
  port=$(free_port)
  echo "--- phase $phase (CDP port $port)"
  open -n "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
    "--veyra-test-remote-debugging-port=$port" --veyra-shields-no-update --disable-backgrounding-occluded-windows
  pid=""
  i=0
  while [ $i -lt 600 ]; do
    pid=$(pgrep -f -- "MacOS/Veyra --veyra-user-data-dir=$profile" | head -1)
    [ -n "$pid" ] && break
    sleep 0.1; i=$((i + 1))
  done
  [ -n "$pid" ] || { echo "FAIL  Veyra did not start"; code=1; break; }
  node --no-warnings "$here/kanban_cdp.mjs" "$port" mac "$phase" > "$run/$phase.out" 2>&1
  code=$?
  cat "$run/$phase.out"
  ids=$(sed -n 's/^IDS //p' "$run/$phase.out" | tail -1)
  [ -n "$ids" ] && VEYRA_KB_IDS=$ids && export VEYRA_KB_IDS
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
if [ $code -eq 0 ]; then echo "Kanban board end-to-end check (macOS): PASS"; exit 0; fi
echo "Kanban board end-to-end check (macOS): FAIL"; exit 1
