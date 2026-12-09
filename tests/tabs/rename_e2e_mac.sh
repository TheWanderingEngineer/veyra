#!/bin/sh
# macOS: renaming a tab (TAB-014) with real clicks and keys (tests/tabs/rename_cdp.mjs, as rename_e2e.ps1 on Windows):
# double-click a loaded and a sleeping tab that are not active, the tab menu, the command palette; the keys must stay
# in the sidebar while the name field is open (the 0.2.9 bug: the page took them). The clicks and keys are NSEvents
# posted to Veyra's own window (window.macInputTest, test builds only), never to the desktop; the window may not
# become the key window while someone uses the Mac, the posted events still reach it.
#
# One fresh profile under /tmp (--use-mock-keychain --veyra-test-file-keystore), the test-only CDP port.
#
#   tests/tabs/rename_e2e_mac.sh [path/to/Veyra.app]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }

run=$(mktemp -d /tmp/veyra-rename-XXXXXX)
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
  node --no-warnings "$here/rename_cdp.mjs" "$port" mac
  code=$?
  kill "$pid" 2>/dev/null
  i=0
  while kill -0 "$pid" 2>/dev/null && [ $i -lt 150 ]; do sleep 0.1; i=$((i + 1)); done
  kill -0 "$pid" 2>/dev/null && kill -9 "$pid"
else
  echo "FAIL  Veyra did not start"
fi
rm -rf "$run"
if [ $code -eq 0 ]; then echo "Tab rename end-to-end check (macOS): PASS"; exit 0; fi
echo "Tab rename end-to-end check (macOS): FAIL"; exit 1
