#!/bin/sh
# macOS regression check for the 0.3.1 browser crash on reddit.com (REL-012; tests/stability/fedcm_cdp.mjs). Two runs:
# Chrome-style tabs (the default since 2026-12-14, ADR-0002 "macOS"): a FedCM sign-in request reaches the identity
# provider (Chromium's account chooser, as on Windows) and the browser lives; Alloy-style tabs (--veyra-alloy-tabs,
# which have no chooser): the request is refused and the browser lives. Fresh profile under /tmp each
# (--use-mock-keychain --veyra-test-file-keystore), the test-only CDP port, loopback servers only, never OS input.
#
#   tests/stability/fedcm_e2e_mac.sh [path/to/Veyra.app]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }
export PATH=/opt/homebrew/bin:$PATH
ok=1
# run_one <mode for fedcm_cdp.mjs> [extra args]
run_one() {
  mode=$1; shift
  echo "== $mode tabs"
  run=$(mktemp -d /tmp/veyra-fedcm-XXXXXX)
  profile="$run/profile"
  mkdir -p "$profile"
  port=$(node -e 'const s = require("net").createServer(); s.listen(0, "127.0.0.1", () => { console.log(s.address().port); s.close(); })')
  open -n "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
    "--veyra-test-remote-debugging-port=$port" --veyra-shields-no-update --disable-backgrounding-occluded-windows "$@"
  pid=""
  i=0
  while [ $i -lt 600 ]; do
    pid=$(pgrep -f -- "MacOS/Veyra --veyra-user-data-dir=$profile" | head -1)
    [ -n "$pid" ] && break
    sleep 0.1; i=$((i + 1))
  done
  [ -n "$pid" ] || { echo "FAIL  Veyra did not start"; ok=0; return; }
  node --no-warnings "$here/fedcm_cdp.mjs" "$port" "$mode"
  code=$?
  kill "$pid" 2>/dev/null
  i=0
  while kill -0 "$pid" 2>/dev/null && [ $i -lt 100 ]; do sleep 0.1; i=$((i + 1)); done
  kill -0 "$pid" 2>/dev/null && kill -9 "$pid"
  j=0
  while pgrep -f -- "--user-data-dir=$profile" >/dev/null && [ $j -lt 100 ]; do sleep 0.1; j=$((j + 1)); done
  if [ $code -eq 0 ]; then rm -rf "$run"; else ok=0; echo "(profile kept: $run)"; fi
}
run_one chrome
run_one mac --veyra-alloy-tabs
if [ $ok -eq 1 ]; then echo "FedCM regression check (macOS): PASS"; exit 0; fi
echo "FedCM regression check (macOS): FAIL"
exit 1
