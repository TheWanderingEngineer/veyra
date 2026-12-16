#!/bin/sh
# macOS: split view and the link preview end to end (tests/splitview/splitview_cdp.mjs, as splitview_e2e.ps1 on
# Windows): split view (open, panes, joined rows, focus, divider, swap, top and bottom, drag onto the page area,
# separate, closing one tab, restore after a restart) and the link preview (Shift+click, the card and its page, Esc,
# Open as tab, Open in split view, pop-ups as tabs, the setting off and "alt", the 50-preview leak loop).
# Covers: WS-001
#
# One fresh profile under /tmp (--use-mock-keychain --veyra-test-file-keystore: nothing touches the login keychain),
# the test-only CDP port; input is bridge commands, DevTools Input events into the pages and the test hooks' events
# posted to Veyra's own windows, never OS input. Two runs: "main", then "restart". Prints PASS / FAIL / INFO /
# MEASURE lines; exit code 0 = pass. --chrome-tabs runs it with Chrome-style tabs (--veyra-chrome-tabs).
#
#   tests/splitview/splitview_e2e_mac.sh [path/to/Veyra.app] [--chrome-tabs] [--keep]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app="$root/out/mac-arm64-dev/app/Release/Veyra.app"
chrome=""
keep=""
for a in "$@"; do
  case "$a" in
    --chrome-tabs) chrome="--veyra-chrome-tabs" ;;
    --keep) keep=1 ;;
    *) app="$a" ;;
  esac
done
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }

run=$(mktemp -d /tmp/veyra-splitview-XXXXXX)
profile="$run/profile"
mkdir -p "$profile"
export VEYRA_PROFILE_DIR="$profile"
free_port() { node -e 'const s = require("net").createServer(); s.listen(0, "127.0.0.1", () => { console.log(s.address().port); s.close(); })'; }
pages=$(free_port)
echo "Profile: $profile (pages port $pages) ${chrome:-alloy tabs}"

code=0
for phase in main restart; do
  port=$(free_port)
  echo "--- phase $phase (CDP port $port)"
  open -n "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
    "--veyra-test-remote-debugging-port=$port" --veyra-shields-no-update --disable-backgrounding-occluded-windows $chrome
  pid=""
  i=0
  while [ $i -lt 600 ]; do
    pid=$(pgrep -f -- "MacOS/Veyra --veyra-user-data-dir=$profile" | head -1)
    [ -n "$pid" ] && break
    sleep 0.1; i=$((i + 1))
  done
  [ -n "$pid" ] || { echo "FAIL  Veyra did not start"; code=1; break; }
  node --no-warnings "$here/splitview_cdp.mjs" "$port" mac "$phase" "$pages" "$pid"
  code=$?
  if [ "$phase" = main ]; then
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
[ -n "$keep" ] || rm -rf "$run"
if [ $code -eq 0 ]; then echo "Split view end-to-end check (macOS${chrome:+, Chrome-style tabs}): PASS"; exit 0; fi
echo "Split view end-to-end check (macOS${chrome:+, Chrome-style tabs}): FAIL"; exit 1
