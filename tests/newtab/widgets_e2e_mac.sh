#!/bin/bash
# macOS version of tests/newtab/widgets_e2e.ps1 (NTP-004 reading list widget, MEM-008 usage meters).
#
# Veyra.app (test build: mac-arm64-dev) on a fresh profile under /tmp with --use-mock-keychain
# --veyra-test-file-keystore (no Keychain prompt), showing veyra://newtab/, driven over its test-only CDP port by
# widgets_cdp.mjs (no desktop input; a loopback HTTP server stands in for web pages). Prints PASS/FAIL lines and the
# meters' own CPU cost (METERS_CPU). The run is stopped with SIGTERM to its own PID.
#
#   tests/newtab/widgets_e2e_mac.sh [path/to/Veyra.app] [shotsDir]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
shots=${2:-}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }
command -v node >/dev/null || { echo "node not found (brew install node)"; exit 2; }
node_args=()
[ "$(node -p 'process.versions.node.split(".")[0]')" -lt 22 ] && node_args+=(--experimental-websocket)

profile=$(mktemp -d /tmp/veyra-widgets.XXXXXX)
pid=''
stop_run() {
  [ -n "$pid" ] || return
  kill -TERM "$pid" 2>/dev/null
  for _ in $(seq 1 40); do kill -0 "$pid" 2>/dev/null || break; sleep 0.5; done
  kill -0 "$pid" 2>/dev/null && kill -KILL "$pid" 2>/dev/null
  # Helpers of this profile only.
  pkill -f -- "--veyra-user-data-dir=$profile" 2>/dev/null
  pid=''
}
trap 'stop_run; rm -rf "$profile"' EXIT

port=$(node -e 'const s=require("net").createServer().listen(0,"127.0.0.1",()=>{console.log(s.address().port);s.close()})')
open -n "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
  "--veyra-test-remote-debugging-port=$port" --disable-backgrounding-occluded-windows --veyra-start-url=veyra://newtab/
for _ in $(seq 1 60); do
  pid=$(pgrep -f -- "--veyra-user-data-dir=$profile" | head -1)
  [ -n "$pid" ] && break
  sleep 0.5
done
[ -n "$pid" ] || { echo "Veyra did not start"; exit 1; }
node ${node_args[@]+"${node_args[@]}"} --no-warnings "$here/widgets_cdp.mjs" "$port" "$shots"
rc=$?
exit $rc
