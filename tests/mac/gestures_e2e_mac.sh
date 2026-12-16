#!/bin/sh
# macOS two-finger swipe between pages end to end (OSM-002): gestures_cdp.mjs.
# Covers: OSM-002
#
# Starts Veyra.app on a fresh profile under /tmp with --use-mock-keychain --veyra-test-file-keystore (nothing reaches
# the login keychain) and the test-only CDP port. Trackpad events are made from CGEvents and posted to Veyra's own
# queue by gestures.test (never to the system: the cursor and other apps are untouched). Stops only the browser it
# started. Exit code 0 = pass.
#
#   tests/mac/gestures_e2e_mac.sh [path/to/Veyra.app]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }
command -v node >/dev/null || { echo "node not found (brew install node)"; exit 2; }

run=$(mktemp -d /tmp/veyra-gestures-XXXXXX)
profile="$run/profile"
mkdir -p "$profile"
cdp=$(node -e "const s=require('net').createServer().listen(0,'127.0.0.1',()=>{console.log(s.address().port);s.close()})")
open -n "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
  "--veyra-test-remote-debugging-port=$cdp" --veyra-shields-no-update --disable-backgrounding-occluded-windows --mute-audio
pid=""
i=0
while [ $i -lt 300 ]; do
  pid=$(pgrep -f -- "--veyra-user-data-dir=$profile" | head -1)
  [ -n "$pid" ] && break
  sleep 0.1; i=$((i + 1))
done
node --no-warnings "$here/gestures_cdp.mjs" "$cdp"
code=$?
if [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null; then
  kill "$pid"
  i=0
  while kill -0 "$pid" 2>/dev/null && [ $i -lt 100 ]; do sleep 0.1; i=$((i + 1)); done
  kill -0 "$pid" 2>/dev/null && kill -9 "$pid"
fi
rm -rf "$run"
echo "Swipe between pages end-to-end check (Mac): $([ $code -eq 0 ] && echo PASS || echo FAIL)"
exit $code
