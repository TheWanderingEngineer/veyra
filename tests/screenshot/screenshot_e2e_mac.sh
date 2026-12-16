#!/bin/sh
# macOS runner of the screenshot tool's end-to-end check (the counterpart of screenshot_e2e.ps1).
# Covers: PG-007
#
# Starts Veyra.app on a fresh profile under /tmp with --use-mock-keychain --veyra-test-file-keystore, the test-only
# CDP port, --veyra-screenshot-test (copies recorded, never the system clipboard) and --veyra-download-dir, runs
# screenshot_cdp.mjs once with each tab style (Veyra's own tabs, then Chrome-style tabs: --veyra-chrome-tabs) and
# stops only the browser it started. Exit code 0 = pass.
#
#   tests/screenshot/screenshot_e2e_mac.sh [path/to/Veyra.app]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }
command -v node >/dev/null || { echo "node not found (brew install node)"; exit 2; }

code=0
for style in alloy chrome; do
  run=$(mktemp -d /tmp/veyra-shot-XXXXXX)
  profile="$run/profile"
  downloads="$run/downloads"
  mkdir -p "$profile" "$downloads"
  extra=""
  [ "$style" = chrome ] && extra="--veyra-chrome-tabs"
  cdp=$(node -e "const s=require('net').createServer().listen(0,'127.0.0.1',()=>{console.log(s.address().port);s.close()})")
  # shellcheck disable=SC2086
  open -n "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
    "--veyra-test-remote-debugging-port=$cdp" --veyra-screenshot-test "--veyra-download-dir=$downloads" \
    --veyra-shields-no-update --disable-backgrounding-occluded-windows --mute-audio $extra
  pid=""
  i=0
  while [ $i -lt 300 ]; do
    pid=$(pgrep -f -- "--veyra-user-data-dir=$profile" | head -1)
    [ -n "$pid" ] && break
    sleep 0.1; i=$((i + 1))
  done
  echo "INFO  tab style: $style"
  node --no-warnings "$here/screenshot_cdp.mjs" "$cdp" mac "$downloads" "${pid:-0}" "${OUT:-/tmp/veyra-shot-shots}/$style"
  c=$?
  [ $c -eq 0 ] || code=1
  if [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null; then
    kill "$pid"
    i=0
    while kill -0 "$pid" 2>/dev/null && [ $i -lt 100 ]; do sleep 0.1; i=$((i + 1)); done
    kill -0 "$pid" 2>/dev/null && kill -9 "$pid"
  fi
  rm -rf "$run"
done
echo "Screenshot tool end-to-end check (Mac): $([ $code -eq 0 ] && echo PASS || echo FAIL)"
exit $code
