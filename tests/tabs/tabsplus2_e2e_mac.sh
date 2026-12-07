#!/bin/sh
# macOS: the tabs pack 2 end to end (tests/tabs/tabsplus2_cdp.mjs, as tabsplus2_e2e.ps1 on Windows): undo (close,
# close others, move, groups, pin, move to a new window, the toast, the tab menu), ghost tabs (mark, hover card, no
# history, send refused, expiry on the test clock, across a restart), shorter titles, the hover card picture of the
# page (ScreenCaptureKit, the app's own window, no permission prompt), Settings > Tabs.
# Covers: TAB-016, TAB-017, TAB-018, TAB-008
#
# One fresh profile under /tmp (--use-mock-keychain --veyra-test-file-keystore: nothing touches the login keychain),
# the test-only CDP port; input is bridge commands and DevTools Input events into the sidebar page, never OS input.
# Two runs: "main", then "restart" with --veyra-ghost-test-minutes=1500. Prints PASS / FAIL / INFO lines; exit code
# 0 = pass.
#
#   tests/tabs/tabsplus2_e2e_mac.sh [path/to/Veyra.app] [--keep]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
keep=${2:-}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }

run=$(mktemp -d /tmp/veyra-tabsplus2-XXXXXX)
profile="$run/profile"
mkdir -p "$profile"
free_port() { node -e 'const s = require("net").createServer(); s.listen(0, "127.0.0.1", () => { console.log(s.address().port); s.close(); })'; }
pages=$(free_port)
echo "Profile: $profile (pages port $pages)"
# A locked screen: no key window (Cmd+Z) and no page pictures, so those checks are skipped (reported as INFO).
if ioreg -n Root -d1 -a | grep -A1 CGSSessionScreenIsLocked | grep -q true; then
  export VEYRA_SCREEN_LOCKED=1
  echo "INFO  the screen is locked"
fi

code=0
for phase in main restart; do
  port=$(free_port)
  extra=""
  [ "$phase" = restart ] && extra="--veyra-ghost-test-minutes=1500"
  echo "--- phase $phase (CDP port $port)"
  open -n "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
    "--veyra-test-remote-debugging-port=$port" --veyra-shields-no-update --disable-backgrounding-occluded-windows $extra
  pid=""
  i=0
  while [ $i -lt 600 ]; do
    pid=$(pgrep -f -- "MacOS/Veyra --veyra-user-data-dir=$profile" | head -1)
    [ -n "$pid" ] && break
    sleep 0.1; i=$((i + 1))
  done
  [ -n "$pid" ] || { echo "FAIL  Veyra did not start"; code=1; break; }
  node --no-warnings "$here/tabsplus2_cdp.mjs" "$port" mac "$phase" "$pages"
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
grep -o 'TABSPLUS thumb.*' "$profile/veyra_debug.log" 2>/dev/null | tail -4 | sed 's/^/LOG   /'
[ "$keep" = "--keep" ] || rm -rf "$run"
if [ $code -eq 0 ]; then echo "Tabs pack 2 end-to-end check (macOS): PASS"; exit 0; fi
echo "Tabs pack 2 end-to-end check (macOS): FAIL"; exit 1
