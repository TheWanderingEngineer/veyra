#!/bin/bash
# macOS version of tests/newtab/layouts_e2e.ps1 (NTP-008 layouts, NTP-009 clock faces, NTP-010 favorites that last).
#
# The Mac has no ffmpeg: make the live backgrounds fixture on Windows (node tests/newtab/livebg_fixture.mjs <dir>) and
# copy the folder over. Serves it with livebg_server.js on 127.0.0.1, starts Veyra.app (test build: mac-arm64-dev) on a
# fresh profile under /tmp with --use-mock-keychain --veyra-test-file-keystore (no Keychain prompt) and runs
# tests/newtab/layouts_cdp.mjs "first" over the test-only CDP port (no desktop input), quits that instance, starts it
# again on the same profile and runs "second" (the configuration and a favorite survived). Prints PASS/FAIL and CPU
# lines; screenshots go to <shotsDir>. Only processes started here are stopped.
#
#   tests/newtab/layouts_e2e_mac.sh <fixture dir> [path/to/Veyra.app] [shotsDir]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
fixture=${1:?usage: layouts_e2e_mac.sh <fixture dir> [Veyra.app] [shotsDir]}
app=${2:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
shots=${3:-}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }
[ -f "$fixture/catalog.json" ] || { echo "no catalog.json in $fixture"; exit 2; }
command -v node >/dev/null || { echo "node not found (brew install node)"; exit 2; }
node_args=()
[ "$(node -p 'process.versions.node.split(".")[0]')" -lt 22 ] && node_args+=(--experimental-websocket)

profile=$(mktemp -d /tmp/veyra-layouts.XXXXXX)
work=$(mktemp -d /tmp/veyra-layouts-feed.XXXXXX)
pid=''
server=''
stop_browser() {
  if [ -n "$pid" ]; then
    kill -TERM "$pid" 2>/dev/null
    for _ in $(seq 1 40); do kill -0 "$pid" 2>/dev/null || break; sleep 0.5; done
    kill -0 "$pid" 2>/dev/null && kill -KILL "$pid" 2>/dev/null
    # Helpers of this profile only.
    pkill -f -- "--veyra-user-data-dir=$profile" 2>/dev/null
    pid=''
  fi
}
trap 'stop_browser; [ -n "$server" ] && kill "$server" 2>/dev/null; rm -rf "$profile" "$work"' EXIT

: > "$work/server.log"
node "$here/livebg_server.js" "$fixture/feed" "$work/server.log" "$work/port.txt" 67108864 none &
server=$!
for _ in $(seq 1 50); do [ -s "$work/port.txt" ] && break; sleep 0.1; done
[ -s "$work/port.txt" ] || { echo "livebg_server.js did not start"; exit 1; }
feed="http://127.0.0.1:$(cat "$work/port.txt")/"
read -r clip poster fav < <(node -e "
  const items = JSON.parse(require('fs').readFileSync('$fixture/catalog.json', 'utf8')).items;
  const c = items.find((x) => x.id === 'test-clip');
  const f = items.find((x) => x.id !== 'test-clip' && x.id !== 'bad-clip');
  console.log(c.id, c.poster, f.id);")
port=$(node -e 'const s=require("net").createServer().listen(0,"127.0.0.1",()=>{console.log(s.address().port);s.close()})')

rc=0
for phase in first second; do
  open -n "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
    "--veyra-test-remote-debugging-port=$port" --disable-backgrounding-occluded-windows --mute-audio \
    "--veyra-livebg-base-test=$feed" "--veyra-livebg-catalog-test=$fixture/catalog.json" --veyra-start-url=veyra://newtab/
  for _ in $(seq 1 60); do
    pid=$(pgrep -f -- "--veyra-user-data-dir=$profile" | head -1)
    [ -n "$pid" ] && break
    sleep 0.5
  done
  [ -n "$pid" ] || { echo "Veyra did not start"; exit 1; }
  echo "--- $phase run"
  node ${node_args[@]+"${node_args[@]}"} --no-warnings "$here/layouts_cdp.mjs" "$port" "$shots" "$phase" \
    "$fixture/feed/backgrounds/$poster" "$clip" "$fav"
  rc=$?
  stop_browser
  [ "$rc" -ne 0 ] && break
done
exit $rc
