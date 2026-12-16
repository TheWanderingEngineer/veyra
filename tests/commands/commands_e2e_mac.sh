#!/bin/sh
# macOS: commands from the address bar and custom keyboard shortcuts end to end (tests/commands/commands_cdp.mjs, as
# commands_e2e.ps1 on Windows): the Actions section, ">" mode, Settings > Keyboard shortcuts (record, conflicts,
# reserved keys, reset), the new keys live in the window, the palette list, the menus and the table the menu bar
# reads (commands::ShortcutFor).
# Covers: OMN-011, KEY-002, KEY-005
#
# One fresh profile under /tmp (--use-mock-keychain --veyra-test-file-keystore: nothing touches the login keychain),
# the test-only CDP port and --veyra-commands-test; typing goes in as DevTools Input events, shortcut keys are posted
# to Veyra's own browsers (commands.testKey: CefBrowserHost::SendKeyEvent), never OS input. Prints PASS / FAIL /
# INFO lines; exit code 0 = pass.
#
#   tests/commands/commands_e2e_mac.sh [path/to/Veyra.app] [--keep]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
keep=${2:-}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }

run=$(mktemp -d /tmp/veyra-commands-XXXXXX)
profile="$run/profile"
mkdir -p "$profile"
free_port() { node -e 'const s = require("net").createServer(); s.listen(0, "127.0.0.1", () => { console.log(s.address().port); s.close(); })'; }
port=$(free_port)
echo "Profile: $profile (CDP port $port)"
open -n "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
  "--veyra-test-remote-debugging-port=$port" --veyra-commands-test --veyra-shields-no-update \
  --disable-backgrounding-occluded-windows
pid=""
i=0
while [ $i -lt 600 ]; do
  pid=$(pgrep -f -- "MacOS/Veyra --veyra-user-data-dir=$profile" | head -1)
  [ -n "$pid" ] && break
  sleep 0.1; i=$((i + 1))
done
code=1
if [ -n "$pid" ]; then
  node --no-warnings "$here/commands_cdp.mjs" "$port" mac
  code=$?
  kill "$pid" 2>/dev/null
  i=0
  while kill -0 "$pid" 2>/dev/null && [ $i -lt 150 ]; do sleep 0.1; i=$((i + 1)); done
  kill -0 "$pid" 2>/dev/null && kill -9 "$pid"
else
  echo "FAIL  Veyra did not start"
fi
[ "$keep" = "--keep" ] || rm -rf "$run"
if [ $code -eq 0 ]; then echo "Commands and shortcuts end-to-end check (macOS): PASS"; exit 0; fi
echo "Commands and shortcuts end-to-end check (macOS): FAIL"; exit 1
