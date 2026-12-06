#!/bin/sh
# macOS runner of the Veyra Translation end-to-end check (the counterpart of translate_e2e.ps1).
# Covers: TRN-001, TRN-002, TRN-004, TRN-005, TRN-006, TRN-009, TRN-011
#
# Starts translate_server.mjs (fixture pages + AI mocks) on 127.0.0.1 and Veyra.app on a fresh profile under /tmp
# with --use-mock-keychain --veyra-test-file-keystore (nothing reaches the login keychain), the test-only CDP port,
# the update feed (the language files come from it) and the Anthropic mock; then runs translate_e2e.mjs and stops
# only the browser it started. A Veyra window appears for about a minute. Exit code 0 = pass.
#
#   tests/translate/translate_e2e_mac.sh [path/to/Veyra.app] [feed url]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
feed=${2:-"http://100.74.232.97:8787/"}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }
command -v node >/dev/null || { echo "node not found (brew install node)"; exit 2; }

run=$(mktemp -d /tmp/veyra-translate-XXXXXX)
profile="$run/profile"
mkdir -p "$profile"
: > "$run/server.log"
node "$here/translate_server.mjs" "$here/fixtures" "$run/server.log" "$run/port.txt" &
server=$!
i=0
while [ ! -s "$run/port.txt" ] && [ $i -lt 100 ]; do sleep 0.1; i=$((i + 1)); done
[ -s "$run/port.txt" ] || { echo "server did not start"; kill $server; exit 1; }
base="http://127.0.0.1:$(tr -d '[:space:]' < "$run/port.txt")/"
cdp=$(node -e "const s=require('net').createServer().listen(0,'127.0.0.1',()=>{console.log(s.address().port);s.close()})")

open -n "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
  "--veyra-test-remote-debugging-port=$cdp" "--veyra-update-feed=$feed" \
  "--veyra-translate-anthropic-url-test=${base}anthropic/v1/messages" --veyra-translate-verbose-test \
  --veyra-shields-no-update --disable-backgrounding-occluded-windows --mute-audio
pid=""
i=0
while [ $i -lt 300 ]; do
  pid=$(pgrep -f -- "--veyra-user-data-dir=$profile" | head -1)
  [ -n "$pid" ] && break
  sleep 0.1; i=$((i + 1))
done

node --no-warnings "$here/translate_e2e.mjs" "$cdp" "$base" "$run/server.log" "${OUT:-/tmp/veyra-translate-shots}"
code=$?

if [ -f "$profile/veyra_debug.log" ]; then
  echo
  echo "Engine timings (veyra_debug.log):"
  grep -oE 'TRN(TIME|ENGINE).*' "$profile/veyra_debug.log" | grep -E 'TRNTIME|ready|loaded|error' | head -60
fi
if [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null; then
  kill "$pid"
  i=0
  while kill -0 "$pid" 2>/dev/null && [ $i -lt 100 ]; do sleep 0.1; i=$((i + 1)); done
  kill -0 "$pid" 2>/dev/null && kill -9 "$pid"
fi
kill $server 2>/dev/null
rm -rf "$run"
exit $code
