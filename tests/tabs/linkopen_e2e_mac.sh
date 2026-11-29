#!/bin/sh
# macOS (Alloy tabs): what a plain click on a link does (TAB-015, app/core/linkopen_selftest.cc; Windows:
# linkopen_e2e.ps1). Runs Veyra.app --veyra-linkopen-test --veyra-test-fixtures on a fresh profile under /tmp
# (--use-mock-keychain --veyra-test-file-keystore: nothing touches the login keychain). Clicks and keys are DevTools
# Input events into the tab (no OS input). One Veyra window for about a minute. Exit code 0 = pass.
# Covers: TAB-015
#
#   tests/tabs/linkopen_e2e_mac.sh [path/to/Veyra.app] [--keep]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
keep=${2:-}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }

run=$(mktemp -d /tmp/veyra-linkopen-XXXXXX)
profile="$run/profile"
downloads="$run/downloads"
mkdir -p "$profile" "$downloads"
echo "Work folder: $run"
log="$profile/veyra_debug.log"
open -n "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
  --veyra-linkopen-test --veyra-test-fixtures "--veyra-download-dir=$downloads" --veyra-shields-no-update \
  --disable-backgrounding-occluded-windows
pid=""
i=0
while [ $i -lt 600 ]; do
  pid=$(pgrep -f -- "MacOS/Veyra --veyra-user-data-dir=$profile" | head -1)
  [ -n "$pid" ] && break
  sleep 0.1; i=$((i + 1))
done
i=0
while [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null && [ $i -lt 1500 ]; do sleep 0.1; i=$((i + 1)); done
ok=1
if [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null; then
  echo "  timed out; stopping the launched browser"
  kill "$pid"; sleep 3; ok=0
fi
if [ -f "$log" ]; then
  grep -o 'LINKTEST .*' "$log" | sed 's/^/  /'
  grep -q 'LINKTEST RESULT PASS' "$log" || ok=0
else
  echo "  FAIL  no log at $log"; ok=0
fi
if grep -q 'Veyra link test download' "$downloads/veyra-link-test.txt" 2>/dev/null; then
  echo "  download-link-file-saved PASS"
else
  echo "  download-link-file-saved FAIL"; ok=0
fi
[ "$keep" = "--keep" ] || rm -rf "$run"
if [ $ok -eq 1 ]; then echo "RESULT PASS"; exit 0; fi
echo "RESULT FAIL"
exit 1
