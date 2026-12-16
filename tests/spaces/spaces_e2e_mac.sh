#!/bin/sh
# macOS: spaces and tab tidying end to end (tests/spaces/spaces_cdp.mjs, as spaces_e2e.ps1 on Windows): one space
# at first, new / switch (buttons, commands, a two-finger swipe posted as trackpad NSEvents to Veyra's own queue),
# moving tabs (bridge, tab menu, drag onto a space button, groups, pinned, several), undo across spaces, editing and
# deleting, sort, the cleanup sheet, the automatic cleanup, private windows; then a restart restores the spaces.
# Covers: WS-002, TAB-013, THM-008
#
# One fresh profile under /tmp (--use-mock-keychain --veyra-test-file-keystore: nothing touches the login keychain),
# the test-only CDP port; input is bridge commands, DevTools Input events into the sidebar page and events posted to
# Veyra's own queue, never system input. Prints PASS / FAIL / INFO lines; exit code 0 = pass.
#
#   tests/spaces/spaces_e2e_mac.sh [path/to/Veyra.app] [--keep]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
keep=${2:-}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }

run=$(mktemp -d /tmp/veyra-spaces-XXXXXX)
profile="$run/profile"
mkdir -p "$profile"
free_port() { node -e 'const s = require("net").createServer(); s.listen(0, "127.0.0.1", () => { console.log(s.address().port); s.close(); })'; }
pages=$(free_port)
echo "Profile: $profile (pages port $pages)"

code=0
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
  node --no-warnings "$here/spaces_cdp.mjs" "$port" mac "$phase" "$pages"
  code=$?
  if [ "$phase" = main ]; then
    # The script quit the browser (app.quit): wait for it, the session is saved for the restart.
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
if [ $code -eq 0 ]; then echo "Spaces end-to-end check (macOS): PASS"; exit 0; fi
echo "Spaces end-to-end check (macOS): FAIL"; exit 1
