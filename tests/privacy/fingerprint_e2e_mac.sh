#!/bin/bash
# macOS version of tests/privacy/fingerprint_e2e.ps1 (PRIV-013, PRIV-021, PRIV-010 storage partitioning, PRIV-018
# fingerprint protection and the fingerprint survey). Veyra is started twice on the same profile: the second launch
# checks that a new session gives new canvas/WebGL/audio values.
#
# Veyra.app (test build: mac-arm64-dev) on a fresh profile under /tmp with --use-mock-keychain
# --veyra-test-file-keystore (no Keychain prompt), driven over its test-only CDP port by fingerprint_cdp.mjs (no
# desktop input; its own loopback pages, no outside site). Prints PASS/FAIL/INFO lines. The run is stopped with
# SIGTERM to its own PID.
#
#   tests/privacy/fingerprint_e2e_mac.sh [path/to/Veyra.app] [report.json]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
report=${2:--}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }
command -v node >/dev/null || { echo "node not found (brew install node)"; exit 2; }
node_args=()
[ "$(node -p 'process.versions.node.split(".")[0]')" -lt 22 ] && node_args+=(--experimental-websocket)

profile=$(mktemp -d /tmp/veyra-fingerprint.XXXXXX)
pid=''
stop_run() {
  [ -n "$pid" ] || return
  kill -TERM "$pid" 2>/dev/null
  for _ in $(seq 1 40); do kill -0 "$pid" 2>/dev/null || break; sleep 0.5; done
  kill -0 "$pid" 2>/dev/null && kill -KILL "$pid" 2>/dev/null
  # Helpers of this profile only.
  pkill -f -- "--veyra-user-data-dir=$profile" 2>/dev/null
  pid=''
}
state=$(mktemp /tmp/veyra-fp-state.XXXXXX)
trap 'stop_run; rm -rf "$profile" "$state"' EXIT

free_port() { node -e 'const s=require("net").createServer().listen(0,"127.0.0.1",()=>{console.log(s.address().port);s.close()})'; }
launch() {
  port=$(free_port)
  fixture=$(free_port)
  open -n "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
    "--veyra-test-remote-debugging-port=$port" --disable-backgrounding-occluded-windows --veyra-start-url=about:blank
  for _ in $(seq 1 60); do
    pid=$(pgrep -f -- "--veyra-user-data-dir=$profile" | head -1)
    [ -n "$pid" ] && break
    sleep 0.5
  done
  [ -n "$pid" ] || { echo "Veyra did not start"; exit 1; }
}
launch
node ${node_args[@]+"${node_args[@]}"} --no-warnings "$here/fingerprint_cdp.mjs" "$port" "$fixture" "$report" "$state" full
rc=$?
stop_run
[ $rc -eq 0 ] || exit $rc
echo "--- second launch (PRIV-018: new session key)"
launch
node ${node_args[@]+"${node_args[@]}"} --no-warnings "$here/fingerprint_cdp.mjs" "$port" "$fixture" - "$state" session2
exit $?
