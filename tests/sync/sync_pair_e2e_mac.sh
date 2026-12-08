#!/bin/bash
# macOS version of the two-device sync e2e tests (the Windows wrappers are tests/sync/<suite>_e2e.ps1).
#
# Starts the test build twice (A and B), each on a fresh profile under /tmp with --use-mock-keychain
# --veyra-test-file-keystore (keys in <profile>/TestKeystore, never the login keychain, no Keychain prompt) and its
# own test-only CDP port, then runs the suite's node driver against both (no desktop input). Each instance is
# stopped with SIGTERM to its own PID; only helpers of its own profile are touched.
#
#   tests/sync/sync_pair_e2e_mac.sh <suite> <serverUrl> [path/to/Veyra.app]
#
# suite: syncpin (pinned tabs SYNC-020 + ambient mixes AMB-011; B is restarted on its profile without a start URL to
#        check session restore), syncpin-youtube (the same plus a YouTube source; needs the network),
#        sharedgroups, readinglist, clipboard, tabs.
# Needs a reachable Veyra Sync server with registration open. The account veyratest-<random> is deleted by the
# driver at the end of a passing run (syncpin also on a failing one).
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
suite=${1:?usage: sync_pair_e2e_mac.sh <suite> <serverUrl> [Veyra.app]}
server=${2:?usage: sync_pair_e2e_mac.sh <suite> <serverUrl> [Veyra.app]}
app=${3:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }
command -v node >/dev/null || { echo "node not found (brew install node)"; exit 2; }
node_args=()
[ "$(node -p 'process.versions.node.split(".")[0]')" -lt 22 ] && node_args+=(--experimental-websocket)

extra_args=()
case "$suite" in
  syncpin|syncpin-youtube) driver=syncpin_cdp.mjs ;;
  sharedgroups) driver=sharedgroups_cdp.mjs ;;
  readinglist) driver=sync_readinglist_cdp.mjs ;;
  tabs) driver=sync_tabs_cdp.mjs ;;
  clipboard) driver=clipboard_cdp.mjs; extra_args=(--veyra-clipboard-test --veyra-clipboard-lifetime-test=20000) ;;
  *) echo "unknown suite: $suite"; exit 2 ;;
esac

user="veyratest-$(LC_ALL=C tr -dc 'a-km-np-z2-9' </dev/urandom | head -c 8)"
profA=$(mktemp -d /tmp/veyra-pairA.XXXXXX)
profB=$(mktemp -d /tmp/veyra-pairB.XXXXXX)
free_port() { node -e 'const s=require("net").createServer().listen(0,"127.0.0.1",()=>{console.log(s.address().port);s.close()})'; }
portA=$(free_port)
portB=$(free_port)
pidA=''
pidB=''

start_one() {  # start_one <profile> <port> [args...]; prints the pid
  local profile=$1 port=$2 pid=''
  shift 2
  open -n "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
    "--veyra-test-remote-debugging-port=$port" --disable-backgrounding-occluded-windows --mute-audio \
    --veyra-sounds-null-sink --veyra-ambient-null-sink --veyra-shields-no-update \
    ${extra_args[@]+"${extra_args[@]}"} "$@"
  for _ in $(seq 1 60); do
    pid=$(pgrep -f -- "MacOS/Veyra --veyra-user-data-dir=$profile" | head -1)
    [ -n "$pid" ] && break
    sleep 0.5
  done
  echo "$pid"
}
stop_one() {  # stop_one <pid> <profile>
  local pid=$1 profile=$2
  if [ -n "$pid" ]; then
    kill -TERM "$pid" 2>/dev/null
    for _ in $(seq 1 40); do kill -0 "$pid" 2>/dev/null || break; sleep 0.5; done
    if kill -0 "$pid" 2>/dev/null; then echo "   (forced)"; kill -KILL "$pid" 2>/dev/null; sleep 1; fi
  fi
  pkill -f -- "--veyra-user-data-dir=$profile" 2>/dev/null
}
finish() {
  stop_one "$pidB" "$profB"
  stop_one "$pidA" "$profA"
  rm -rf "$profA" "$profB"
}
trap finish EXIT
drive() { node ${node_args[@]+"${node_args[@]}"} --no-warnings "$here/$driver" "$@"; }

start_url=--veyra-start-url=veyra://settings/
pidA=$(start_one "$profA" "$portA" "$start_url")
[ -n "$pidA" ] || { echo "A did not start"; exit 1; }
pidB=$(start_one "$profB" "$portB" "$start_url")
[ -n "$pidB" ] || { echo "B did not start"; exit 1; }
echo "== $suite: $user on $server (A pid $pidA port $portA, B pid $pidB port $portB)"

case "$suite" in
  syncpin|syncpin-youtube)
    yt=''
    [ "$suite" = syncpin-youtube ] && yt=youtube
    drive main "$portA" "$portB" "$server" "$user" "$yt"
    code=$?
    if [ $code -eq 0 ]; then
      echo '== B restarts on the same profile (session restore)'
      stop_one "$pidB" "$profB"
      pidB=$(start_one "$profB" "$portB")
      [ -n "$pidB" ] || { echo "B did not start again"; code=1; }
      [ $code -eq 0 ] && { drive restart "$portA" "$portB" "$server" "$user"; code=$?; }
    fi
    if [ $code -ne 0 ]; then
      echo "== cleanup: A deletes the test account $user"
      drive cleanup "$portA" "$portB" "$server" "$user" ||
        echo "FAILED: the test account $user may be left on the server (veyra-sync admin delete-account $user)"
    fi ;;
  clipboard)
    drive "$portA" "$portB" "$server" "$user" 20000
    code=$? ;;
  *)
    drive "$portA" "$portB" "$server" "$user" ''
    code=$? ;;
esac
[ $code -eq 0 ] && echo "$suite: ALL PASSED" || echo "$suite: FAILED (exit $code)"
exit $code
