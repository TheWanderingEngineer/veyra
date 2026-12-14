#!/bin/sh
# macOS: clipboard command warning end to end (SAFE-004, ADR-0018; tests/clipguard/clipguard_cdp.mjs, as
# clipguard_e2e.ps1 on Windows). A fixture page from a loopback server copies commands; the test reads the notice
# bar and the clipboard through test hooks. Uses the real pasteboard (emptied at the end); every command in it points
# at 127.0.0.1 or a reserved .example name, and nothing is run.
#
# One fresh profile under /tmp (--use-mock-keychain --veyra-test-file-keystore), the test-only CDP port, never OS
# input. The pasteboard is polled every 500 ms and a copy counts as Veyra's only while Veyra is the active app: run
# it with the Mac unlocked and Veyra in front. Exit code 0 = pass.
#
#   tests/clipguard/clipguard_e2e_mac.sh [path/to/Veyra.app]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }

run=$(mktemp -d /tmp/veyra-clipguard-XXXXXX)
profile="$run/profile"
mkdir -p "$profile"
free_port() { node -e 'const s = require("net").createServer(); s.listen(0, "127.0.0.1", () => { console.log(s.address().port); s.close(); })'; }
port=$(free_port)
pport=$(free_port)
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
  node --no-warnings "$here/clipguard_cdp.mjs" "$port" "$pport" mac
  code=$?
  kill "$pid" 2>/dev/null
  i=0
  while kill -0 "$pid" 2>/dev/null && [ $i -lt 150 ]; do sleep 0.1; i=$((i + 1)); done
  if kill -0 "$pid" 2>/dev/null; then echo "INFO  Veyra did not quit within 15 s: killed"; kill -9 "$pid"; fi
else
  echo "FAIL  Veyra did not start"
fi
rm -rf "$run"
if [ $code -eq 0 ]; then echo "Clipboard command warning (macOS): PASS"; exit 0; fi
echo "Clipboard command warning (macOS): FAIL"; exit 1
