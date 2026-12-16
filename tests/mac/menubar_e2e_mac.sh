#!/bin/sh
# macOS menu bar end to end (UI-051, OSM-001): menubar_cdp.mjs twice, with Alloy tabs (the default) and with
# Chrome-style tabs (--veyra-chrome-tabs).
# Covers: UI-051, OSM-001
#
# Starts Veyra.app on a fresh profile under /tmp with --use-mock-keychain --veyra-test-file-keystore (nothing reaches
# the login keychain) and the test-only CDP port. The menu is used through Veyra's own test hook (menubar.test: the
# NSMenu items' actions, key events posted to Veyra's own queue; never AppleScript or system-wide input). Veyra is
# made the active app for the key checks: a Veyra window shows in front for about a minute per run. Stops only the
# browser it started. Exit code 0 = pass.
#
#   tests/mac/menubar_e2e_mac.sh [path/to/Veyra.app]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }
command -v node >/dev/null || { echo "node not found (brew install node)"; exit 2; }

code=0
for mode in alloy chrome; do
  run=$(mktemp -d /tmp/veyra-menubar-XXXXXX)
  profile="$run/profile"
  mkdir -p "$profile"
  cdp=$(node -e "const s=require('net').createServer().listen(0,'127.0.0.1',()=>{console.log(s.address().port);s.close()})")
  tabs_flag=""
  [ "$mode" = "chrome" ] && tabs_flag="--veyra-chrome-tabs"
  # shellcheck disable=SC2086  # tabs_flag is empty or one flag.
  open -n "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
    "--veyra-test-remote-debugging-port=$cdp" --veyra-shields-no-update --disable-backgrounding-occluded-windows \
    --mute-audio $tabs_flag
  pid=""
  i=0
  while [ $i -lt 300 ]; do
    pid=$(pgrep -f -- "--veyra-user-data-dir=$profile" | head -1)
    [ -n "$pid" ] && break
    sleep 0.1; i=$((i + 1))
  done
  node --no-warnings "$here/menubar_cdp.mjs" "$cdp" "$mode" || code=1
  if [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null; then
    kill "$pid"
    i=0
    while kill -0 "$pid" 2>/dev/null && [ $i -lt 100 ]; do sleep 0.1; i=$((i + 1)); done
    kill -0 "$pid" 2>/dev/null && kill -9 "$pid"
  fi
  rm -rf "$run"
done
echo "Menu bar end-to-end check (Mac): $([ $code -eq 0 ] && echo PASS || echo FAIL)"
exit $code
