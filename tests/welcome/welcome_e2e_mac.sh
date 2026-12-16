#!/bin/sh
# macOS runner of the welcome page's end-to-end check (the counterpart of welcome_e2e.ps1).
# Covers: ONB-001
#
# Four starts of Veyra.app (--use-mock-keychain --veyra-test-file-keystore, the test-only CDP port, an empty
# --veyra-import-roots-test folder): a new profile with --veyra-welcome-test (the steps), the same again (not shown;
# opened on demand), another new profile without the switch, then with it (a profile from before: not shown).
# Stops only the browsers it started.
#
#   tests/welcome/welcome_e2e_mac.sh [path/to/Veyra.app]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }
command -v node >/dev/null || { echo "node not found (brew install node)"; exit 2; }

run=$(mktemp -d /tmp/veyra-welcome-XXXXXX)
mkdir -p "$run/a" "$run/b" "$run/browsers"
code=0
phase_run() { # <profile> <phase> <switch: 1|0>
  cdp=$(node -e "const s=require('net').createServer().listen(0,'127.0.0.1',()=>{console.log(s.address().port);s.close()})")
  sw=""
  [ "$3" = 1 ] && sw="--veyra-welcome-test"
  # shellcheck disable=SC2086
  open -n "$app" --args "--veyra-user-data-dir=$1" --use-mock-keychain --veyra-test-file-keystore \
    "--veyra-test-remote-debugging-port=$cdp" "--veyra-import-roots-test=$run/browsers" \
    --veyra-shields-no-update --disable-backgrounding-occluded-windows --mute-audio $sw
  pid=""
  i=0
  while [ $i -lt 300 ]; do
    pid=$(pgrep -f -- "--veyra-user-data-dir=$1" | head -1)
    [ -n "$pid" ] && break
    sleep 0.1; i=$((i + 1))
  done
  node --no-warnings "$here/welcome_cdp.mjs" "$cdp" mac "$2" "${OUT:-}" || code=1
  if [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null; then
    kill "$pid"
    i=0
    while kill -0 "$pid" 2>/dev/null && [ $i -lt 100 ]; do sleep 0.1; i=$((i + 1)); done
    kill -0 "$pid" 2>/dev/null && kill -9 "$pid"
  fi
}
phase_run "$run/a" fresh 1
phase_run "$run/a" again 1
phase_run "$run/b" plain 0
phase_run "$run/b" existing 1
rm -rf "$run"
echo "Welcome end-to-end check (Mac): $([ $code -eq 0 ] && echo PASS || echo FAIL)"
exit $code
