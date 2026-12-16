#!/bin/sh
# macOS runner of the import end-to-end check (the counterpart of import_e2e.ps1).
# Covers: IMP-001, IMP-002, IMP-003
#
# Starts Veyra.app on a fresh profile under /tmp with --use-mock-keychain --veyra-test-file-keystore, the test-only
# CDP port, --veyra-import-roots-test=<temp folder> (fixture browsers written there by import_cdp.mjs; the Mac's
# real browsers are never looked at) and Settings → Import as the start page; stops only the browser it started.
#
#   tests/import/import_e2e_mac.sh [path/to/Veyra.app]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }
command -v node >/dev/null || { echo "node not found (brew install node)"; exit 2; }

run=$(mktemp -d /tmp/veyra-import-XXXXXX)
profile="$run/profile"
browsers="$run/browsers"
mkdir -p "$profile" "$browsers"
cdp=$(node -e "const s=require('net').createServer().listen(0,'127.0.0.1',()=>{console.log(s.address().port);s.close()})")
open -n "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
  "--veyra-test-remote-debugging-port=$cdp" "--veyra-import-roots-test=$browsers" "--veyra-start-url=veyra://settings/#import" \
  --veyra-shields-no-update --disable-backgrounding-occluded-windows --mute-audio
pid=""
i=0
while [ $i -lt 300 ]; do
  pid=$(pgrep -f -- "--veyra-user-data-dir=$profile" | head -1)
  [ -n "$pid" ] && break
  sleep 0.1; i=$((i + 1))
done
node --no-warnings "$here/import_cdp.mjs" "$cdp" mac "$browsers" "$(command -v sqlite3 || true)" "${OUT:-}"
code=$?
if [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null; then
  kill "$pid"
  i=0
  while kill -0 "$pid" 2>/dev/null && [ $i -lt 100 ]; do sleep 0.1; i=$((i + 1)); done
  kill -0 "$pid" 2>/dev/null && kill -9 "$pid"
fi
rm -rf "$run"
echo "Import end-to-end check (Mac): $([ $code -eq 0 ] && echo PASS || echo FAIL)"
exit $code
