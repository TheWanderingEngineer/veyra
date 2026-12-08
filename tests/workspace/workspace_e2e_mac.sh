#!/bin/sh
# macOS: workspace tabs end to end (tests/workspace/workspace_cdp.mjs, as workspace_e2e.ps1 on Windows): the
# sidebar's right-click "new" menu, every kind opens a new document in a tab, Customize, the workspace.* commands,
# the tabs behave like tabs (rename, pin, history, sleep and wake, move to a new window, reopen closed, session
# restore), the Pomodoro page (runs, rings on time in the background, timeline, resumes).
# Covers: WRK-001, WRK-006
#
# One fresh profile under /tmp (--use-mock-keychain --veyra-test-file-keystore: nothing touches the login keychain),
# the test-only CDP port; input is bridge commands and DevTools Input events, never OS input. Two runs: "main", then
# "restart". Prints PASS / FAIL / INFO lines; exit code 0 = pass.
#
#   tests/workspace/workspace_e2e_mac.sh [path/to/Veyra.app] [--keep]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
keep=${2:-}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }

run=$(mktemp -d /tmp/veyra-workspace-XXXXXX)
profile="$run/profile"
mkdir -p "$profile"
free_port() { node -e 'const s = require("net").createServer(); s.listen(0, "127.0.0.1", () => { console.log(s.address().port); s.close(); })'; }
echo "Profile: $profile"

code=0
VEYRA_WS_IDS='{}'
export VEYRA_WS_IDS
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
  node --no-warnings "$here/workspace_cdp.mjs" "$port" mac "$phase" > "$run/$phase.out" 2>&1
  code=$?
  cat "$run/$phase.out"
  ids=$(sed -n 's/^IDS //p' "$run/$phase.out" | tail -1)
  [ -n "$ids" ] && VEYRA_WS_IDS=$ids && export VEYRA_WS_IDS
  [ -n "$(find "$profile" -name workspace.db 2>/dev/null | head -1)" ] || { echo "FAIL  workspace.db is in the profile"; code=1; }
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
if [ $code -eq 0 ]; then echo "Workspace tabs end-to-end check (macOS): PASS"; exit 0; fi
echo "Workspace tabs end-to-end check (macOS): FAIL"; exit 1
