#!/bin/sh
# macOS crash sweep over about 25 heavy live sites (REL-012; tests/stability/sweep_cdp.mjs, as sweep_e2e.ps1 on
# Windows): fast switching, hover cards, sleep and wake, close and reopen, then a restart that brings every tab back.
# Fresh profile under /tmp (--use-mock-keychain --veyra-test-file-keystore), the test-only CDP port, never OS input.
# Needs the internet. Afterwards veyra_debug.log is searched for renderer / GPU process deaths (INFO).
#
#   tests/stability/sweep_e2e_mac.sh [path/to/Veyra.app] [--keep]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
keep=${2:-}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }
export PATH=/opt/homebrew/bin:$PATH

run=$(mktemp -d /tmp/veyra-sweep-XXXXXX)
profile="$run/profile"
state="$run/state.json"
mkdir -p "$profile"
free_port() { node -e 'const s = require("net").createServer(); s.listen(0, "127.0.0.1", () => { console.log(s.address().port); s.close(); })'; }
echo "Profile: $profile"

code=0
for phase in sweep restore; do
  port=$(free_port)
  echo "--- $phase (CDP port $port)"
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
  node --no-warnings "$here/sweep_cdp.mjs" "$port" mac "$phase" "$state" || code=1
  i=0
  while kill -0 "$pid" 2>/dev/null && [ $i -lt 450 ]; do sleep 0.1; i=$((i + 1)); done
  if kill -0 "$pid" 2>/dev/null; then
    echo "FAIL  the browser did not quit"
    code=1
    kill "$pid" 2>/dev/null
    sleep 2
    kill -0 "$pid" 2>/dev/null && kill -9 "$pid"
  fi
  j=0
  while pgrep -f -- "--user-data-dir=$profile" >/dev/null && [ $j -lt 100 ]; do sleep 0.1; j=$((j + 1)); done
  [ $code -eq 0 ] || break
done
log=$(find "$profile" -name veyra_debug.log 2>/dev/null | head -1)
if [ -n "$log" ]; then
  if grep -E "renderer terminated|Renderer of tab|Render process|GPU process|crashed|Unexpected close of tab" "$log" | head -20 | sed 's/^/INFO  log: /' | grep .; then :; else echo "INFO  log: no process deaths logged"; fi
fi
[ "$keep" = "--keep" ] || [ $code -ne 0 ] || rm -rf "$run"
if [ $code -eq 0 ]; then echo "Crash sweep (macOS): PASS"; exit 0; fi
echo "Crash sweep (macOS): FAIL (profile kept: $run)"
exit 1
