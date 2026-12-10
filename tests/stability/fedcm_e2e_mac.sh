#!/bin/sh
# macOS regression check for the 0.3.1 browser crash on reddit.com (REL-012; tests/stability/fedcm_cdp.mjs): a FedCM
# sign-in request is refused and the browser lives. Fresh profile under /tmp (--use-mock-keychain
# --veyra-test-file-keystore), the test-only CDP port, loopback servers only, never OS input.
#
#   tests/stability/fedcm_e2e_mac.sh [path/to/Veyra.app]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }
export PATH=/opt/homebrew/bin:$PATH
run=$(mktemp -d /tmp/veyra-fedcm-XXXXXX)
profile="$run/profile"
mkdir -p "$profile"
port=$(node -e 'const s = require("net").createServer(); s.listen(0, "127.0.0.1", () => { console.log(s.address().port); s.close(); })')
open -n "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
  "--veyra-test-remote-debugging-port=$port" --veyra-shields-no-update --disable-backgrounding-occluded-windows
pid=""
i=0
while [ $i -lt 600 ]; do
  pid=$(pgrep -f -- "MacOS/Veyra --veyra-user-data-dir=$profile" | head -1)
  [ -n "$pid" ] && break
  sleep 0.1; i=$((i + 1))
done
[ -n "$pid" ] || { echo "FAIL  Veyra did not start"; exit 1; }
node --no-warnings "$here/fedcm_cdp.mjs" "$port" mac
code=$?
kill "$pid" 2>/dev/null
i=0
while kill -0 "$pid" 2>/dev/null && [ $i -lt 100 ]; do sleep 0.1; i=$((i + 1)); done
kill -0 "$pid" 2>/dev/null && kill -9 "$pid"
j=0
while pgrep -f -- "--user-data-dir=$profile" >/dev/null && [ $j -lt 100 ]; do sleep 0.1; j=$((j + 1)); done
[ $code -ne 0 ] || rm -rf "$run"
if [ $code -eq 0 ]; then echo "FedCM regression check (macOS): PASS"; exit 0; fi
echo "FedCM regression check (macOS): FAIL (profile kept: $run)"
exit 1
