#!/bin/bash
# macOS version of tests/privacy/privacy_e2e.ps1: the built-in privacy self-test (app/features/privacy/privacy_selftest.cc)
# against the local fixture server (tests/privacy/privacy_server.js), run 1 on a fresh profile, then the ":verify"
# run on the same profile (persistence; SEC-022: the user's "automatic" secure DNS choice survives a restart).
# Covers the same checks as the Windows script except the file:// page (phase 3 is skipped here).
#
# Veyra.app (test build: mac-arm64-dev) on a fresh profile under /tmp with --use-mock-keychain
# --veyra-test-file-keystore (no Keychain prompt); no desktop input. The browser quits by itself; a run that hangs
# is stopped with SIGTERM to its own PID. Result lines "PRIVACYTEST ..." come from <profile>/veyra_debug.log.
#
#   tests/privacy/privacy_e2e_mac.sh [path/to/Veyra.app] [timeout seconds]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
timeout=${2:-210}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }
command -v node >/dev/null || { echo "node not found (brew install node)"; exit 2; }

work=$(mktemp -d /tmp/veyra-privacy.XXXXXX)
profile="$work/profile"
mkdir -p "$profile"
pid=''
server=''
stop_run() {
  [ -n "$pid" ] || return
  kill -TERM "$pid" 2>/dev/null
  for _ in $(seq 1 40); do kill -0 "$pid" 2>/dev/null || break; sleep 0.5; done
  kill -0 "$pid" 2>/dev/null && kill -KILL "$pid" 2>/dev/null
  pkill -f -- "--veyra-user-data-dir=$profile" 2>/dev/null  # Helpers of this profile only.
  pid=''
}
cleanup() {
  stop_run
  [ -f "$work/port.txt" ] && touch "$work/port.txt.stop"
  [ -n "$server" ] && { sleep 1; kill "$server" 2>/dev/null; }
  rm -rf "$work"
}
trap cleanup EXIT

node "$here/privacy_server.js" "$work/server.log" "$work/port.txt" &
server=$!
for _ in $(seq 1 100); do [ -s "$work/port.txt" ] && break; sleep 0.1; done
[ -s "$work/port.txt" ] || { echo "fixture server did not start"; exit 1; }
port=$(tr -d '[:space:]' < "$work/port.txt")
echo "Fixture server: http://127.0.0.1:$port"

run() {  # run <label> <switch value>
  local label=$1 value=$2
  open -n "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
    "--veyra-privacy-test=$value" --veyra-shields-no-update --disable-backgrounding-occluded-windows \
    --disable-renderer-backgrounding
  for _ in $(seq 1 60); do
    pid=$(pgrep -f -- "--veyra-user-data-dir=$profile" | head -1)
    [ -n "$pid" ] && break
    sleep 0.5
  done
  [ -n "$pid" ] || { echo "Veyra did not start"; return 1; }
  local waited=0
  while kill -0 "$pid" 2>/dev/null && [ $waited -lt $((timeout * 2)) ]; do sleep 0.5; waited=$((waited + 1)); done
  if kill -0 "$pid" 2>/dev/null; then echo "$label timed out after $timeout s; stopping it"; fi
  stop_run
  local log="$profile/veyra_debug.log"
  echo "--- $label"
  local lines=''
  [ -f "$log" ] && lines=$(grep -a 'PRIVACYTEST \|privacy: ' "$log" | sed -E 's/.*(PRIVACYTEST |privacy: )/\1/')
  echo "$lines"
  [ -f "$log" ] && mv "$log" "$work/debug-$label.log"
  local passes fails
  passes=$(echo "$lines" | grep -cE '^PRIVACYTEST [^R][^ ]* PASS')
  fails=$(echo "$lines" | grep -cE '^PRIVACYTEST [^R][^ ]* FAIL')
  echo "$label: $passes checks passed, $fails failed"
  echo "$lines" | grep -qx 'PRIVACYTEST RESULT PASS'
}

# The verify run always runs (persistence checks are independent of run 1's other results).
ok=1
run run1 "$port"; r1=$?
run verify "$port:verify"; r2=$?
[ $r1 -eq 0 ] && [ $r2 -eq 0 ] && ok=0
echo "Privacy end-to-end check (macOS): $([ $ok -eq 0 ] && echo PASS || echo FAIL)"
exit $ok
