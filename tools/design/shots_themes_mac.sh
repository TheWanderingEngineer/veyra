#!/bin/sh
# macOS runner of shots_themes.mjs (the counterpart of shots_themes.ps1): every built-in theme, light and dark, on the
# sidebar with the tab menu and its submenu, Settings > Appearance, the new tab page and the Quick Wheel. A fresh
# profile under /tmp with --use-mock-keychain --veyra-test-file-keystore, the test-only CDP port and
# --veyra-wheel-test; stops only the browser it started. Optional: a node script instead of shots_themes.mjs (e.g.
# tests/perf/frame_times.mjs) with its arguments after the port.
#   tools/design/shots_themes_mac.sh <out dir> [themes] [path/to/Veyra.app]
#   SCRIPT=tests/perf/frame_times.mjs tools/design/shots_themes_mac.sh "5 /tmp/after.json"
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
out=${1:?out dir}
themes=${2:-}
app=${3:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }
run=$(mktemp -d /tmp/veyra-shots-XXXXXX)
profile="$run/profile"
mkdir -p "$profile"
cdp=$(node -e "const s=require('net').createServer().listen(0,'127.0.0.1',()=>{console.log(s.address().port);s.close()})")
open -n "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
  "--veyra-test-remote-debugging-port=$cdp" --veyra-wheel-test --veyra-shields-no-update \
  --disable-backgrounding-occluded-windows --mute-audio
pid=""
i=0
while [ $i -lt 300 ]; do
  pid=$(pgrep -f -- "--veyra-user-data-dir=$profile" | head -1)
  [ -n "$pid" ] && break
  sleep 0.1; i=$((i + 1))
done
sleep 3
if [ -n "${SCRIPT:-}" ]; then
  # shellcheck disable=SC2086
  node --no-warnings "$root/$SCRIPT" "$cdp" $out
else
  node --no-warnings "$here/shots_themes.mjs" "$cdp" "$out" $themes
fi
code=$?
if [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null; then
  kill "$pid"
  i=0
  while kill -0 "$pid" 2>/dev/null && [ $i -lt 100 ]; do sleep 0.1; i=$((i + 1)); done
  kill -0 "$pid" 2>/dev/null && kill -9 "$pid"
fi
rm -rf "$run"
exit $code
