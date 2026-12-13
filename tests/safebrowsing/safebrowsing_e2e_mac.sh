#!/bin/sh
# macOS: dangerous-site warnings end to end (SAFE-001..003, ADR-0016; tests/safebrowsing/safebrowsing_cdp.mjs, as
# safebrowsing_e2e.ps1 on Windows). Test lists and *.localhost test sites from a loopback server.
#
# One fresh profile under /tmp (--use-mock-keychain --veyra-test-file-keystore), the test-only CDP port, never OS
# input. Exit code 0 = pass.
#
#   tests/safebrowsing/safebrowsing_e2e_mac.sh [path/to/Veyra.app]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }

run=$(mktemp -d /tmp/veyra-safebrowsing-XXXXXX)
profile="$run/profile"
mkdir -p "$profile"
free_port() { node -e 'const s = require("net").createServer(); s.listen(0, "127.0.0.1", () => { console.log(s.address().port); s.close(); })'; }
port=$(free_port)
lport=$(free_port)
open -n "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
  "--veyra-test-remote-debugging-port=$port" "--veyra-safebrowsing-lists-test=http://127.0.0.1:$lport/lists/" \
  --veyra-shields-no-update '--host-resolver-rules=MAP *.example 127.0.0.1' --disable-backgrounding-occluded-windows
pid=""
i=0
while [ $i -lt 600 ]; do
  pid=$(pgrep -f -- "MacOS/Veyra --veyra-user-data-dir=$profile" | head -1)
  [ -n "$pid" ] && break
  sleep 0.1; i=$((i + 1))
done
code=1
if [ -n "$pid" ]; then
  node --no-warnings "$here/safebrowsing_cdp.mjs" "$port" "$lport"
  code=$?
  kill "$pid" 2>/dev/null
  i=0
  while kill -0 "$pid" 2>/dev/null && [ $i -lt 150 ]; do sleep 0.1; i=$((i + 1)); done
  if kill -0 "$pid" 2>/dev/null; then echo "INFO  Veyra did not quit within 15 s: killed"; kill -9 "$pid"; fi
  if [ -f "$profile/DangerousSites/phishing.txt" ]; then echo "PASS  lists stored in the run's user data folder"
  else echo "FAIL  no stored list under $profile/DangerousSites"; code=1; fi
else
  echo "FAIL  Veyra did not start"
fi
rm -rf "$run"
if [ $code -eq 0 ]; then echo "Dangerous sites (macOS): PASS"; exit 0; fi
echo "Dangerous sites (macOS): FAIL"; exit 1
