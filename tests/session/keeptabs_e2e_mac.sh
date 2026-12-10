#!/bin/sh
# macOS: tabs are never lost (tests/session/keeptabs_cdp.mjs, as keeptabs_e2e.ps1 on Windows): quick restarts, runs
# killed within a second (SIGKILL), quick Cmd+Q-style quits (app.quit), a crash loop. Covers: SES-012, SES-007,
# PIN-002 + WRK-001 (a pinned Kanban board survives all of it).
#
# One fresh profile under /tmp (--use-mock-keychain --veyra-test-file-keystore: nothing touches the login keychain),
# the test-only CDP port, never OS input. No crash_reporter.cfg is added to the bundle: Crashpad writes no reports.
#
#   tests/session/keeptabs_e2e_mac.sh [path/to/Veyra.app] [--keep]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
keep=${2:-}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }
export PATH=/opt/homebrew/bin:$PATH

run=$(mktemp -d /tmp/veyra-keeptabs-XXXXXX)
profile="$run/profile"
state="$run/state.json"
mkdir -p "$profile"
free_port() { node -e 'const s = require("net").createServer(); s.listen(0, "127.0.0.1", () => { console.log(s.address().port); s.close(); })'; }
pages=$(free_port)
echo "Profile: $profile (pages port $pages)"

steps="setup kill kill check quickquit quickquit quickquit check crash crash crash afterloop final"
code=0
n=0
for phase in $steps; do
  n=$((n + 1))
  port=$(free_port)
  echo "--- $n $phase (CDP port $port)"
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
  if [ "$phase" = kill ]; then
    sleep 0.9
    if kill -0 "$pid" 2>/dev/null; then kill -9 "$pid"; echo "PASS  killed after about a second"; else echo "FAIL  the browser exited by itself"; code=1; fi
  else
    node --no-warnings "$here/keeptabs_cdp.mjs" "$port" mac "$phase" "$pages" "$state"
    code=$?
  fi
  i=0
  while kill -0 "$pid" 2>/dev/null && [ $i -lt 300 ]; do sleep 0.1; i=$((i + 1)); done
  if kill -0 "$pid" 2>/dev/null; then
    echo "FAIL  the browser did not $([ "$phase" = crash ] && echo crash || echo quit)"
    code=1
    kill "$pid" 2>/dev/null
    sleep 1
    kill -0 "$pid" 2>/dev/null && kill -9 "$pid"
  fi
  # Helpers of a killed browser go on their own; wait for them so the next run gets the profile.
  j=0
  while pgrep -f -- "--user-data-dir=$profile" >/dev/null && [ $j -lt 100 ]; do sleep 0.1; j=$((j + 1)); done
  [ $code -eq 0 ] || break
done
[ "$keep" = "--keep" ] || [ $code -ne 0 ] || rm -rf "$run"
if [ $code -eq 0 ]; then echo "Keep-tabs end-to-end check (macOS): PASS"; exit 0; fi
echo "Keep-tabs end-to-end check (macOS): FAIL (profile kept: $run)"
exit 1
