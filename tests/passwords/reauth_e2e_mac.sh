#!/bin/sh
# macOS runner of the password re-authentication check (OSM-004; the counterpart of reauth_e2e.ps1).
# Covers: OSM-004
#
# Starts Veyra.app on a fresh profile under /tmp with --use-mock-keychain --veyra-test-file-keystore (nothing reaches
# the login keychain), --veyra-reauth-test (the Touch ID prompt is replaced by a stand-in: no real prompt) and the
# test-only CDP port, runs reauth_cdp.mjs and stops only the browser it started. Exit code 0 = pass.
#
#   tests/passwords/reauth_e2e_mac.sh [path/to/Veyra.app]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }
command -v node >/dev/null || { echo "node not found (brew install node)"; exit 2; }

run=$(mktemp -d /tmp/veyra-reauth-XXXXXX)
profile="$run/profile"
mkdir -p "$profile"
cdp=$(node -e "const s=require('net').createServer().listen(0,'127.0.0.1',()=>{console.log(s.address().port);s.close()})")
open -n -g "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
  "--veyra-test-remote-debugging-port=$cdp" --veyra-reauth-test --veyra-shields-no-update --disable-backgrounding-occluded-windows --mute-audio
pid=""
i=0
while [ $i -lt 300 ]; do
  pid=$(pgrep -f -- "--veyra-user-data-dir=$profile" | head -1)
  [ -n "$pid" ] && break
  sleep 0.1; i=$((i + 1))
done
node --no-warnings "$here/reauth_cdp.mjs" "$cdp" mac
code=$?
if [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null; then
  kill "$pid"
  i=0
  while kill -0 "$pid" 2>/dev/null && [ $i -lt 100 ]; do sleep 0.1; i=$((i + 1)); done
  kill -0 "$pid" 2>/dev/null && kill -9 "$pid"
fi
rm -rf "$run"
echo "Password re-authentication check (Mac): $([ $code -eq 0 ] && echo PASS || echo FAIL)"
exit $code
