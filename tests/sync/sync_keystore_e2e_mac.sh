#!/bin/bash
# macOS version of tests/sync/sync_keystore_e2e.ps1 (KNOWN_GAPS #16): a refused keystore keeps the sync enrollment
# ("Try again"), keys that are really gone sign out and the old enrollment is removed after signing in again.
#
# Veyra.app (test build: mac-arm64-dev) on a fresh profile under /tmp with --use-mock-keychain
# --veyra-test-file-keystore (the test keystore: files in <profile>/TestKeystore, never the login keychain, no
# Keychain prompt), driven over its test-only CDP port by sync_keystore_cdp.mjs (no desktop input). The refusal is
# simulated with --veyra-keystore-locked-test and <profile>/keystore-locked.test. Needs a reachable Veyra Sync server
# (creates and deletes a veyratest-* account). Each run is stopped with SIGTERM to its own PID.
#
#   tests/sync/sync_keystore_e2e_mac.sh <serverUrl> [path/to/Veyra.app]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
server=${1:?usage: sync_keystore_e2e_mac.sh <serverUrl> [Veyra.app]}
app=${2:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }
command -v node >/dev/null || { echo "node not found (brew install node)"; exit 2; }
node_args=()
[ "$(node -p 'process.versions.node.split(".")[0]')" -lt 22 ] && node_args+=(--experimental-websocket)

user="veyratest-$(LC_ALL=C tr -dc 'a-km-np-z2-9' </dev/urandom | head -c 8)"
password='copper meadow 31 hums'
profile=$(mktemp -d /tmp/veyra-synckeys.XXXXXX)
failures=0
pid=''

start_run() {
  port=$(node -e 'const s=require("net").createServer().listen(0,"127.0.0.1",()=>{console.log(s.address().port);s.close()})')
  open -n "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
    "--veyra-test-remote-debugging-port=$port" --disable-backgrounding-occluded-windows \
    --veyra-start-url=veyra://settings/ "$@"
  pid=''
  for _ in $(seq 1 60); do
    pid=$(pgrep -f -- "--veyra-user-data-dir=$profile" | head -1)
    [ -n "$pid" ] && break
    sleep 0.5
  done
  [ -n "$pid" ] || { echo "Veyra did not start"; exit 1; }
}
stop_run() {
  [ -n "$pid" ] || return
  kill -TERM "$pid" 2>/dev/null
  for _ in $(seq 1 40); do kill -0 "$pid" 2>/dev/null || break; sleep 0.5; done
  if kill -0 "$pid" 2>/dev/null; then echo "   (forced)"; kill -KILL "$pid" 2>/dev/null; sleep 1; else echo "   (stopped)"; fi
  # Helpers of this profile only.
  pkill -f -- "--veyra-user-data-dir=$profile" 2>/dev/null
  pid=''
}
phase() {  # phase <name> [device id]; prints the output, returns the DEVICE line's id in $device_out
  echo "== $1"
  out=$(node ${node_args[@]+"${node_args[@]}"} --no-warnings "$here/sync_keystore_cdp.mjs" "$port" "$1" "$server" "$user" "$password" "${2:-}")
  rc=$?
  echo "$out"
  [ $rc -eq 0 ] || failures=$((failures + 1))
  device_out=$(echo "$out" | sed -n 's/^DEVICE //p' | tail -1)
}
check() {
  if [ "$1" = 0 ]; then echo "PASS  $2"; else echo "FAIL  $2"; failures=$((failures + 1)); fi
}
hashes() { (cd "$profile/TestKeystore" && shasum ./* | sort); }

trap 'stop_run; rm -rf "$profile"' EXIT
echo "Account $user on $server"
start_run
phase register
device=$device_out
[ -n "$device" ]; check $? 'registered, device id known'
stop_run
[ -n "$device" ] || exit 1

[ -f "$profile/TestKeystore/item-sync.ark.bin" ]; check $? 'sync keys in the test keystore (not the login keychain)'
before=$(hashes)
touch "$profile/keystore-locked.test"
start_run --veyra-keystore-locked-test
phase locked "$device"
[ "$(hashes)" = "$before" ]; check $? 'keystore files untouched while refused'
rm -f "$profile/keystore-locked.test"
phase unlock "$device"
stop_run

rm -f "$profile"/TestKeystore/item-sync.*
start_run
phase missing "$device"
[ -n "$device_out" ] && [ "$device_out" != "$device" ]; check $? 'signed in again with a new enrollment'
before_cleanup=$failures
phase cleanup
stop_run
[ $failures -ne $before_cleanup ] && echo "The test account $user may be left on the server (veyra-sync admin delete-account $user)"
if [ $failures -eq 0 ]; then echo 'ALL PASSED'; exit 0; fi
echo "FAILED ($failures)"
exit 1
