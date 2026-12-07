#!/bin/sh
# macOS: end-to-end check of Shields v3 (the Mac twin of shields_v3_e2e.ps1).
# Covers: SEC-023, SHLD-002, SHLD-007
#
# Starts Veyra.app on a fresh profile under /tmp (--use-mock-keychain --veyra-test-file-keystore: nothing touches
# the login keychain) with the test-only loopback CDP port (test builds), extra filter rules from
# tests/shields/fixtures/rules_v3.txt, http:// list addresses allowed for the local list server and *.test mapped to
# 127.0.0.1, then tests/shields/shields_v3_cdp.mjs serves the fixture pages and drives the tabs with CDP events (no
# input is posted to the desktop). No network. A Veyra window appears for about a minute. Exit code 0 = pass.
#
#   tests/shields/shields_v3_e2e_mac.sh [path/to/Veyra.app] [shots dir]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
shots=${2:-}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }
command -v node >/dev/null 2>&1 || { echo "node not found"; exit 2; }

free_port() { node -e 'const s=require("net").createServer().listen(0,"127.0.0.1",()=>{console.log(s.address().port);s.close()})'; }
cdp=$(free_port)
fixture=$(free_port)
profile=$(mktemp -d /tmp/veyra-shields3-XXXXXX)

open -n "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
  "--veyra-test-remote-debugging-port=$cdp" "--veyra-test-shields-rules=$here/fixtures/rules_v3.txt" \
  --veyra-shields-no-update --veyra-test-shields-http-lists '--host-resolver-rules=MAP *.test 127.0.0.1' \
  --disable-backgrounding-occluded-windows
pid=""
i=0
while [ $i -lt 600 ]; do
  pid=$(pgrep -f -- "MacOS/Veyra --veyra-user-data-dir=$profile" | head -1)
  [ -n "$pid" ] && break
  sleep 0.1; i=$((i + 1))
done
[ -n "$pid" ] || { echo "Veyra did not start"; rm -rf "$profile"; exit 1; }

node --no-warnings "$here/shields_v3_cdp.mjs" "$cdp" "$fixture" "$shots"
code=$?

kill "$pid" 2>/dev/null
i=0
while kill -0 "$pid" 2>/dev/null && [ $i -lt 100 ]; do sleep 0.1; i=$((i + 1)); done
kill -9 "$pid" 2>/dev/null
if [ -n "$shots" ] && [ -f "$profile/veyra_debug.log" ]; then mkdir -p "$shots"; cp "$profile/veyra_debug.log" "$shots/"; fi
rm -rf "$profile"
exit $code
