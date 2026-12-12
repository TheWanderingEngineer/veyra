#!/bin/bash
# macOS version of tests/newtab/livebg_e2e.ps1 (NTP-003 live backgrounds, NTP-006 library, NTP-007 only the clip in
# use on disk).
#
# The Mac has no ffmpeg: make the fixture on Windows (node tests/newtab/livebg_fixture.mjs <dir>) and copy the folder
# over. Serves it with livebg_server.js on 127.0.0.1 (cutting the first transfer of the test clip), starts Veyra.app
# (test build: mac-arm64-dev) on a fresh profile under /tmp with --use-mock-keychain --veyra-test-file-keystore (no
# Keychain prompt) and the test catalog/feed switches, and runs tools/design/shots_livebg.mjs over the test-only
# CDP port (no desktop input). Prints PASS/FAIL lines; screenshots go to <shotsDir>. Only processes started here are
# stopped.
#
#   tests/newtab/livebg_e2e_mac.sh <fixture dir> [path/to/Veyra.app] [shotsDir]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
fixture=${1:?usage: livebg_e2e_mac.sh <fixture dir> [Veyra.app] [shotsDir]}
app=${2:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
shots=${3:-/tmp/livebg-shots}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }
[ -f "$fixture/catalog.json" ] || { echo "no catalog.json in $fixture"; exit 2; }
command -v node >/dev/null || { echo "node not found (brew install node)"; exit 2; }
node_args=()
[ "$(node -p 'process.versions.node.split(".")[0]')" -lt 22 ] && node_args+=(--experimental-websocket)

profile=$(mktemp -d /tmp/veyra-livebg.XXXXXX)
work=$(mktemp -d /tmp/veyra-livebg-feed.XXXXXX)
pid=''
server=''
stop_run() {
  if [ -n "$pid" ]; then
    kill -TERM "$pid" 2>/dev/null
    for _ in $(seq 1 40); do kill -0 "$pid" 2>/dev/null || break; sleep 0.5; done
    kill -0 "$pid" 2>/dev/null && kill -KILL "$pid" 2>/dev/null
    # Helpers of this profile only.
    pkill -f -- "--veyra-user-data-dir=$profile" 2>/dev/null
    pid=''
  fi
  [ -n "$server" ] && kill "$server" 2>/dev/null
  server=''
}
trap 'stop_run; rm -rf "$profile" "$work"' EXIT

log="$work/server.log"
: > "$log"
clip=$(node -p "JSON.parse(require('fs').readFileSync('$fixture/catalog.json','utf8')).items.find((x) => x.id === 'test-clip').file")
node "$here/livebg_server.js" "$fixture/feed" "$log" "$work/port.txt" 1048576 "$clip" &
server=$!
for _ in $(seq 1 50); do [ -s "$work/port.txt" ] && break; sleep 0.1; done
[ -s "$work/port.txt" ] || { echo "livebg_server.js did not start"; exit 1; }
feed="http://127.0.0.1:$(cat "$work/port.txt")/"

port=$(node -e 'const s=require("net").createServer().listen(0,"127.0.0.1",()=>{console.log(s.address().port);s.close()})')
open -n "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
  "--veyra-test-remote-debugging-port=$port" --disable-backgrounding-occluded-windows --mute-audio \
  "--veyra-livebg-base-test=$feed" "--veyra-livebg-catalog-test=$fixture/catalog.json" --veyra-start-url=veyra://newtab/
for _ in $(seq 1 60); do
  pid=$(pgrep -f -- "--veyra-user-data-dir=$profile" | head -1)
  [ -n "$pid" ] && break
  sleep 0.5
done
[ -n "$pid" ] || { echo "Veyra did not start"; exit 1; }
mkdir -p "$shots"
VEYRA_SHOTS_PROFILE="$profile" node ${node_args[@]+"${node_args[@]}"} --no-warnings "$root/tools/design/shots_livebg.mjs" \
  "$port" "$feed" "$shots" livebg-mac all "$log" "$fixture/catalog.json"
rc=$?
exit $rc
