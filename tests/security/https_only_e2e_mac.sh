#!/bin/sh
# macOS: "Always use secure connections" end to end (SEC-020 HTTPS-Only; tests/security/https_only_cdp.mjs, as
# https_only_e2e.ps1 on Windows). The Mac runs tabs Alloy-style, so the hold / https / warning page path is checked
# there too. Loopback http + https servers (a throwaway self-signed certificate from /usr/bin/openssl),
# --host-resolver-rules maps *.example and *.test to 127.0.0.1, --ignore-certificate-errors (test runs only).
#
# One fresh profile under /tmp (--use-mock-keychain --veyra-test-file-keystore), the test-only CDP port, never OS
# input. Exit code 0 = pass.
#
#   tests/security/https_only_e2e_mac.sh [path/to/Veyra.app]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }

run=$(mktemp -d /tmp/veyra-httpsonly-XXXXXX)
profile="$run/profile"
work="$run/srv"
mkdir -p "$profile" "$work"
free_port() { node -e 'const s = require("net").createServer(); s.listen(0, "127.0.0.1", () => { console.log(s.address().port); s.close(); })'; }
cdp=$(free_port); http=$(free_port); plain=$(free_port); https=$(free_port)
open -n "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
  "--veyra-test-remote-debugging-port=$cdp" "--host-resolver-rules=MAP *.example 127.0.0.1, MAP *.test 127.0.0.1" \
  --ignore-certificate-errors "--veyra-https-only-test=$http:$https" --veyra-shields-no-update \
  --disable-backgrounding-occluded-windows --veyra-start-url=about:blank
pid=""
i=0
while [ $i -lt 600 ]; do
  pid=$(pgrep -f -- "MacOS/Veyra --veyra-user-data-dir=$profile" | head -1)
  [ -n "$pid" ] && break
  sleep 0.1; i=$((i + 1))
done
code=1
if [ -n "$pid" ]; then
  OPENSSL=${OPENSSL:-/usr/bin/openssl} node --no-warnings "$here/https_only_cdp.mjs" "$cdp" "$http" "$plain" "$https" "$work"
  code=$?
  kill "$pid" 2>/dev/null
  i=0
  while kill -0 "$pid" 2>/dev/null && [ $i -lt 150 ]; do sleep 0.1; i=$((i + 1)); done
  if kill -0 "$pid" 2>/dev/null; then echo "INFO  Veyra did not quit within 15 s: killed"; kill -9 "$pid"; fi
else
  echo "FAIL  Veyra did not start"
fi
rm -rf "$run"
if [ $code -eq 0 ]; then echo "Always use secure connections (macOS): PASS"; exit 0; fi
echo "Always use secure connections (macOS): FAIL"; exit 1
