#!/bin/sh
# macOS: a video's full screen inside a full screen window (WIN-005; tests/window/fullscreen_cdp.mjs, as
# fullscreen_e2e.ps1 on Windows). The window goes to the system full screen (the green button's way, through the
# test-only window.stateTest), a page enters and leaves full screen with a user gesture over CDP: the window must stay
# in full screen; the same in Veyra's own full screen (Ctrl+Cmd+F); a normal window goes back to normal. The full
# screen takes over the display for about 20 seconds.
#
# One fresh profile under /tmp (--use-mock-keychain --veyra-test-file-keystore), the test-only CDP port, never OS
# input. Exit code 0 = pass.
#
#   tests/window/fullscreen_e2e_mac.sh [path/to/Veyra.app]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }

run=$(mktemp -d /tmp/veyra-fullscreen-XXXXXX)
profile="$run/profile"
mkdir -p "$profile"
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
code=1
if [ -n "$pid" ]; then
  node --no-warnings "$here/fullscreen_cdp.mjs" "$port" mac
  code=$?
  kill "$pid" 2>/dev/null
  i=0
  while kill -0 "$pid" 2>/dev/null && [ $i -lt 150 ]; do sleep 0.1; i=$((i + 1)); done
  kill -0 "$pid" 2>/dev/null && kill -9 "$pid"
else
  echo "FAIL  Veyra did not start"
fi
rm -rf "$run"
if [ $code -eq 0 ]; then echo "Full screen (page inside a full screen window) end-to-end check (macOS): PASS"; exit 0; fi
echo "Full screen (page inside a full screen window) end-to-end check (macOS): FAIL"; exit 1
