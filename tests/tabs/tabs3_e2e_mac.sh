#!/bin/sh
# macOS: tabs pack 3 (tests/tabs/tabs3_cdp.mjs, as tabs3_e2e.ps1 on Windows): closing a tab shows the tab used before
# it (TAB-019), "Never sleep this tab" (MEM-009), a tab's name wins over every page title change (TAB-014), clean
# shorter titles (TAB-018), the auto-hiding sidebar (VT-006, its pointer simulated by sidebar.autoHideTest) and closing
# the last tab keeping the window (TAB-001). Two runs on one profile (the second after a restart). Bridge calls and
# DevTools input into the sidebar page only, never input to the desktop.
#
# One fresh profile under /tmp (--use-mock-keychain --veyra-test-file-keystore), the test-only CDP port.
#
#   tests/tabs/tabs3_e2e_mac.sh [path/to/Veyra.app] [shots dir]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
shots=${2:-}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }
[ -n "$shots" ] && mkdir -p "$shots"

run=$(mktemp -d /tmp/veyra-tabs3-XXXXXX)
profile="$run/profile"
mkdir -p "$profile"
code=0
for phase in one two; do
  port=$(node -e 'const s = require("net").createServer(); s.listen(0, "127.0.0.1", () => { console.log(s.address().port); s.close(); })')
  open -n "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
    "--veyra-test-remote-debugging-port=$port" --veyra-shields-no-update --disable-backgrounding-occluded-windows
  pid=""
  i=0
  while [ $i -lt 600 ]; do
    pid=$(pgrep -f -- "MacOS/Veyra --veyra-user-data-dir=$profile" | head -1)
    [ -n "$pid" ] && break
    sleep 0.1; i=$((i + 1))
  done
  if [ -z "$pid" ]; then echo "FAIL  Veyra did not start"; code=1; break; fi
  echo "Run $phase"
  node --no-warnings "$here/tabs3_cdp.mjs" "$port" mac "$phase" "$pid" $shots || code=1
  if [ "$phase" = one ]; then
    i=0
    while kill -0 "$pid" 2>/dev/null && [ $i -lt 150 ]; do sleep 0.1; i=$((i + 1)); done
    if kill -0 "$pid" 2>/dev/null; then echo "FAIL  the app did not quit after its window closed"; code=1
    else echo "PASS  the app quit after its window closed"; fi
  fi
  kill "$pid" 2>/dev/null
  i=0
  while kill -0 "$pid" 2>/dev/null && [ $i -lt 150 ]; do sleep 0.1; i=$((i + 1)); done
  kill -0 "$pid" 2>/dev/null && kill -9 "$pid"
  [ $code -eq 0 ] || break
done
rm -rf "$run"
if [ $code -eq 0 ]; then echo "Tabs pack 3 end-to-end check (macOS): PASS"; exit 0; fi
echo "Tabs pack 3 end-to-end check (macOS): FAIL"; exit 1
