#!/bin/sh
# macOS version of readinglist_e2e.ps1: reading list and reader view end to end, offline (RL-001, RL-003, PG-006).
# Starts readinglist_server.mjs (article fixtures on 127.0.0.1) and Veyra.app (test build: mac-arm64-dev) on a fresh
# profile under /tmp (--use-mock-keychain --veyra-test-file-keystore: nothing touches the login keychain) with a
# test-only CDP port; readinglist_cdp.mjs drives the sidebar and the reader page through their own bridge (no OS
# input). Phase 1 online; then the browser is stopped, the fixture server stopped, and the same profile started again
# with every request sent to a dead proxy (phase 2: the saved article opens from its offline copy). One Veyra window
# for about a minute each phase. Exit code 0 = pass.
# Covers: RL-001, RL-003, PG-006
#
#   tests/readinglist/readinglist_e2e_mac.sh [path/to/Veyra.app] [shots dir]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
shots=${2:-}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }
node=$(command -v node || echo /opt/homebrew/bin/node)

run=$(mktemp -d /tmp/veyra-readlist-XXXXXX)
profile="$run/profile"
mkdir -p "$profile"
port=$((20000 + $$ % 20000))
"$node" "$here/readinglist_server.mjs" --log "$run/requests.jsonl" --port-file "$run/port.txt" > "$run/server.log" 2>&1 &
server=$!
i=0
while [ ! -s "$run/port.txt" ] && [ $i -lt 100 ]; do sleep 0.1; i=$((i + 1)); done
[ -s "$run/port.txt" ] || { echo "fixture server did not start"; kill $server; exit 1; }
base="http://127.0.0.1:$(cat "$run/port.txt")"

launch() {
  open -n "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
    --veyra-shields-no-update --disable-backgrounding-occluded-windows "--veyra-test-remote-debugging-port=$port" "$@"
  pid=""
  i=0
  while [ $i -lt 600 ]; do
    pid=$(pgrep -f -- "MacOS/Veyra --veyra-user-data-dir=$profile" | head -1)
    [ -n "$pid" ] && break
    sleep 0.1; i=$((i + 1))
  done
  [ -n "$pid" ] || { echo "Veyra did not start"; return 1; }
}
stop() {
  [ -n "$pid" ] && kill "$pid" 2>/dev/null
  i=0
  while [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null && [ $i -lt 150 ]; do sleep 0.1; i=$((i + 1)); done
  kill -0 "$pid" 2>/dev/null && kill -9 "$pid"
  pid=""
}

ok=1
echo "== online phase (fixtures $base)"
launch "--veyra-start-url=$base/plain" || ok=0
if [ $ok -eq 1 ]; then
  "$node" --no-warnings "$here/readinglist_cdp.mjs" online "$port" "$base" "$run/state.json" "$shots" || ok=0
fi
stop
kill $server 2>/dev/null
if [ $ok -eq 1 ] && [ -f "$run/state.json" ]; then
  echo "== offline phase (fixture server stopped, every request to a dead proxy)"
  sleep 2
  launch --proxy-server=http://127.0.0.1:9 '--proxy-bypass-list=<-loopback>' --veyra-start-url=veyra://newtab/ || ok=0
  [ $ok -eq 1 ] && { "$node" --no-warnings "$here/readinglist_cdp.mjs" offline "$port" "$base" "$run/state.json" "$shots" || ok=0; }
  stop
else
  ok=0
fi
rm -rf "$run"
if [ $ok -eq 1 ]; then echo "RESULT PASS"; exit 0; fi
echo "RESULT FAIL"
exit 1
