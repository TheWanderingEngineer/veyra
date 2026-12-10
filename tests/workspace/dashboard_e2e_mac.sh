#!/bin/sh
# macOS: the Dashboard page end to end (tests/workspace/dashboard_cdp.mjs, as dashboard_e2e.ps1 on Windows):
# dashboard.fetch's rules, the page (picker, edit mode, undo, the name), live widgets on a local fixture server
# (dashboard_server.mjs) and their changes, everything kept across a reload and a restart.
# Covers: WRK-005
#
# One fresh profile under /tmp (--use-mock-keychain --veyra-test-file-keystore: nothing touches the login keychain),
# the test-only CDP port, --veyra-test-dashboard-fast, the Shields test rule ||ads.dashboard.test^ and *.test mapped
# to 127.0.0.1; input is bridge commands and DevTools Input events, never OS input. Two runs: "main", then
# "restart". Prints PASS / FAIL / INFO lines; exit code 0 = pass. VEYRA_DASH_LIVE=1 adds the real web services.
#
# A third run, "look", checks the layout of the Dashboard and the Pomodoro page in the light and dark themes (no text
# near an edge of its background, under a control or over other text); VEYRA_SHOTS=<dir> keeps its screenshots.
# VEYRA_DASH_PHASES="look" runs only some phases.
#
#   tests/workspace/dashboard_e2e_mac.sh [path/to/Veyra.app] [--keep]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
keep=${2:-}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }

run=$(mktemp -d /tmp/veyra-dashboard-XXXXXX)
profile="$run/profile"
mkdir -p "$profile"
free_port() { node -e 'const s = require("net").createServer(); s.listen(0, "127.0.0.1", () => { console.log(s.address().port); s.close(); })'; }
echo "Profile: $profile"

node "$here/dashboard_server.mjs" "$run/port.txt" "$run/requests.log" &
server=$!
i=0
while [ ! -s "$run/port.txt" ] && [ $i -lt 100 ]; do sleep 0.1; i=$((i + 1)); done
[ -s "$run/port.txt" ] || { echo "FAIL  dashboard_server.mjs did not start"; kill "$server" 2>/dev/null; exit 1; }
fport=$(cat "$run/port.txt")

code=0
VEYRA_WS_IDS='{}'
export VEYRA_WS_IDS
phases=${VEYRA_DASH_PHASES:-"main restart look"}
for phase in $phases; do
  port=$(free_port)
  echo "--- phase $phase (CDP port $port, fixtures on $fport)"
  open -n "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
    "--veyra-test-remote-debugging-port=$port" --veyra-shields-no-update --disable-backgrounding-occluded-windows \
    --veyra-test-dashboard-fast "--veyra-test-shields-rules=$here/fixtures/dashboard_rules.txt" \
    "--host-resolver-rules=MAP *.test 127.0.0.1"
  pid=""
  i=0
  while [ $i -lt 600 ]; do
    pid=$(pgrep -f -- "MacOS/Veyra --veyra-user-data-dir=$profile" | head -1)
    [ -n "$pid" ] && break
    sleep 0.1; i=$((i + 1))
  done
  [ -n "$pid" ] || { echo "FAIL  Veyra did not start"; code=1; break; }
  node --no-warnings "$here/dashboard_cdp.mjs" "$port" "$fport" mac "$phase" > "$run/$phase.out" 2>&1
  code=$?
  cat "$run/$phase.out"
  ids=$(sed -n 's/^IDS //p' "$run/$phase.out" | tail -1)
  [ -n "$ids" ] && VEYRA_WS_IDS=$ids && export VEYRA_WS_IDS
  if [ "$phase" = main ]; then
    i=0
    while kill -0 "$pid" 2>/dev/null && [ $i -lt 300 ]; do sleep 0.1; i=$((i + 1)); done
    kill -0 "$pid" 2>/dev/null && { echo "FAIL  the browser did not quit"; code=1; }
    if grep -q '"cookie":"[^"]' "$run/requests.log"; then echo "FAIL  a request carried a cookie"; code=1
    else echo "PASS  none of the $(wc -l < "$run/requests.log" | tr -d ' ') requests to the fixture server carried a cookie"; fi
    if grep -q '"host":"ads.dashboard.test' "$run/requests.log"; then echo "FAIL  a request blocked by Shields reached the server"; code=1
    else echo "PASS  the request blocked by Shields never left the browser"; fi
  fi
  if kill -0 "$pid" 2>/dev/null; then
    kill "$pid" 2>/dev/null
    i=0
    while kill -0 "$pid" 2>/dev/null && [ $i -lt 150 ]; do sleep 0.1; i=$((i + 1)); done
    kill -0 "$pid" 2>/dev/null && kill -9 "$pid"
  fi
  [ $code -eq 0 ] || break
done
kill "$server" 2>/dev/null
[ "$keep" = "--keep" ] || rm -rf "$run"
if [ $code -eq 0 ]; then echo "Dashboard end-to-end check (macOS): PASS"; exit 0; fi
echo "Dashboard end-to-end check (macOS): FAIL"; exit 1
