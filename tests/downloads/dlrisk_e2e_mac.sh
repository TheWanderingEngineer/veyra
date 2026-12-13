#!/bin/sh
# macOS: risky downloads end to end (DL-010, security audit 2026-12-12 S7; tests/downloads/dlrisk_cdp.mjs, as
# dlrisk_e2e.ps1 on Windows). Pages and files from 127.0.0.1, downloads started by a click (DevTools input into the
# tab) or by the page's script alone; checks com.apple.quarantine on saved files.
#
# One fresh profile under /tmp (--use-mock-keychain --veyra-test-file-keystore), the test-only CDP port, a run-own
# download folder (--veyra-download-dir), never OS input. Exit code 0 = pass.
#
#   tests/downloads/dlrisk_e2e_mac.sh [path/to/Veyra.app] [phase]     (phase: e2e (default) or probe)
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
phase=${2:-e2e}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }

run=$(mktemp -d /tmp/veyra-dlrisk-XXXXXX)
profile="$run/profile"
downloads="$run/downloads"
mkdir -p "$profile" "$downloads"
port=$(node -e 'const s = require("net").createServer(); s.listen(0, "127.0.0.1", () => { console.log(s.address().port); s.close(); })')
open -n "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
  "--veyra-test-remote-debugging-port=$port" "--veyra-download-dir=$downloads" --veyra-shields-no-update \
  --disable-backgrounding-occluded-windows
pid=""
i=0
while [ $i -lt 600 ]; do
  pid=$(pgrep -f -- "MacOS/Veyra --veyra-user-data-dir=$profile" | head -1)
  [ -n "$pid" ] && break
  sleep 0.1; i=$((i + 1))
done
code=1
if [ -n "$pid" ]; then
  node --no-warnings "$here/dlrisk_cdp.mjs" "$port" mac "$phase" "$downloads"
  code=$?
  kill "$pid" 2>/dev/null
  i=0
  while kill -0 "$pid" 2>/dev/null && [ $i -lt 150 ]; do sleep 0.1; i=$((i + 1)); done
  if kill -0 "$pid" 2>/dev/null; then echo "INFO  Veyra did not quit within 15 s: killed"; kill -9 "$pid"; fi
  if [ "$phase" = e2e ] || [ "$phase" = heldquit ]; then
    # A download still held at the quit is cancelled: Chromium deletes its temporary file (POSIX: a hidden
    # ".<bundle id>.XXXXXX" file in the download folder, ".app.veyra.browser.XXXXXX" for Veyra).
    sleep 0.5
    left=$(ls -A "$downloads" | grep -E "^\\.|\\.tmp\$" || true)
    if [ -z "$left" ]; then echo "PASS  held-at-quit: no temporary file left after the quit"
    else echo "FAIL  held-at-quit: temporary file left after the quit: $left"; code=1; fi
  fi
else
  echo "FAIL  Veyra did not start"
fi
rm -rf "$run"
if [ $code -eq 0 ]; then echo "Risky downloads ($phase, macOS): PASS"; exit 0; fi
echo "Risky downloads ($phase, macOS): FAIL"; exit 1
