#!/bin/sh
# macOS version of vpn_e2e.ps1: Veyra's VPN end to end (VPN-001..VPN-010, VPN-012), offline, with leak checks.
# stub: builds tests/vpn/stub_engine.rs with rustc and starts Veyra.app with --veyra-vpn-engine-test=<stub>;
# real: the bundled Contents/MacOS/veyra-vpn and veyra-vpn-testpeer from the build folder (next to Veyra.app).
# Fresh profile under /tmp, --use-mock-keychain --veyra-test-file-keystore (nothing touches the login keychain),
# test-only CDP port; vpn_cdp.mjs drives everything (no OS input).
#
#   tests/vpn/vpn_e2e_mac.sh [path/to/Veyra.app] [stub|real|both] [shots dir]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
modes=${2:-both}
shots=${3:-}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }
app="$(cd "$(dirname "$app")" && pwd)/$(basename "$app")"
node=$(command -v node || echo /opt/homebrew/bin/node)
rustc=$(command -v rustc || true)
for c in "$HOME/.cargo/bin/rustc" /opt/homebrew/opt/rustup/bin/rustc /opt/homebrew/bin/rustc; do
  [ -n "$rustc" ] && break
  [ -x "$c" ] && rustc=$c
done
[ "$modes" = both ] && modes="stub real"

all=1
for mode in $modes; do
  run=$(mktemp -d /tmp/veyra-vpn-XXXXXX)
  profile="$run/profile"
  mkdir -p "$profile"
  cdp=$((20000 + $$ % 15000))
  extra=""
  envs=""
  peer=""
  if [ "$mode" = stub ]; then
    "$rustc" -O --edition 2021 "$here/stub_engine.rs" -o "$run/veyra-vpn-stub" || { echo "stub did not build"; exit 1; }
    extra="--veyra-vpn-engine-test=$run/veyra-vpn-stub"
    envs="--env VEYRA_VPN_STUB_LOG=$run/stub.log --env VEYRA_VPN_STUB_CTL=$run/stub.ctl"
  else
    peer="$(dirname "$app")/veyra-vpn-testpeer"
    [ -x "$app/Contents/MacOS/veyra-vpn" ] || { echo "no Contents/MacOS/veyra-vpn in $app"; exit 2; }
    [ -x "$peer" ] || { echo "no veyra-vpn-testpeer next to $app (a test build has it)"; exit 2; }
  fi
  # shellcheck disable=SC2086
  open -n $envs "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
    --veyra-shields-no-update --disable-backgrounding-occluded-windows "--veyra-test-remote-debugging-port=$cdp" $extra
  pid=""
  i=0
  while [ $i -lt 600 ]; do
    pid=$(pgrep -f -- "MacOS/Veyra --veyra-user-data-dir=$profile" | head -1)
    [ -n "$pid" ] && break
    sleep 0.1; i=$((i + 1))
  done
  ok=1
  if [ -z "$pid" ]; then
    echo "Veyra did not start"; ok=0
  else
    "$node" --no-warnings "$here/vpn_cdp.mjs" "$cdp" "$mode" "$run" "${shots:--}" "$peer" || ok=0
    kill "$pid" 2>/dev/null
    i=0
    while kill -0 "$pid" 2>/dev/null && [ $i -lt 150 ]; do sleep 0.1; i=$((i + 1)); done
    kill -0 "$pid" 2>/dev/null && kill -9 "$pid"
  fi
  rm -rf "$run"
  if [ $ok -eq 1 ]; then echo "VPN ($mode): PASS"; else echo "VPN ($mode): FAIL"; all=0; fi
done
if [ $all -eq 1 ]; then echo "RESULT PASS"; exit 0; fi
echo "RESULT FAIL"
exit 1
