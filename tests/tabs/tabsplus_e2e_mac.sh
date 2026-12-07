#!/bin/sh
# macOS: the tabs pack end to end (tests/tabs/tabsplus_cdp.mjs, as tabsplus_e2e.ps1 on Windows): hover cards (text
# cards here: no page pictures on macOS), several selected tabs with Cmd/Shift-click, the "Already open" notice, focus
# mode, then the idle CPU of the Veyra process tree.
# Covers: TAB-008, TAB-011, TAB-012, WIN-007, TAB-006
#
# One fresh profile under /tmp (--use-mock-keychain --veyra-test-file-keystore: nothing touches the login keychain),
# the test-only CDP port; input is DevTools Input events into the sidebar page, never OS input. Pages come from a
# loopback server the script starts. Prints PASS / FAIL / INFO lines; exit code 0 = pass.
#
#   tests/tabs/tabsplus_e2e_mac.sh [path/to/Veyra.app] [shots dir] [--keep]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
shots=${2:-}
keep=${3:-}
IDLE_SEC=${IDLE_SEC:-10}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }

run=$(mktemp -d /tmp/veyra-tabsplus-XXXXXX)
profile="$run/profile"
mkdir -p "$profile"
port=$(python3 -c 'import socket; s = socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1]); s.close()')
echo "Profile: $profile (CDP port $port)"
# A locked screen: no page pictures (ScreenCaptureKit), so those checks are skipped (reported as INFO).
if ioreg -n Root -d1 -a | grep -A1 CGSSessionScreenIsLocked | grep -q true; then
  export VEYRA_SCREEN_LOCKED=1
  echo "INFO  the screen is locked"
fi
open -n "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
  "--veyra-test-remote-debugging-port=$port" --veyra-shields-no-update --disable-backgrounding-occluded-windows
pid=""
i=0
while [ $i -lt 600 ]; do
  pid=$(pgrep -f -- "MacOS/Veyra --veyra-user-data-dir=$profile" | head -1)
  [ -n "$pid" ] && break
  sleep 0.1; i=$((i + 1))
done
[ -n "$pid" ] || { echo "FAIL  Veyra did not start"; exit 1; }

node --no-warnings "$here/tabsplus_cdp.mjs" "$port" mac "$pid" $shots
code=$?

# Idle CPU of the browser and its child processes (seconds of CPU over IDLE_SEC).
tree_cpu() {
  ps -axo pid=,ppid=,time= | awk -v root="$pid" '
    function secs(t,   n, a) { n = split(t, a, ":"); return n == 3 ? a[1]*3600 + a[2]*60 + a[3] : a[1]*60 + a[2] }
    { parent[$1] = $2; cpu[$1] = secs($3) }
    END { for (p in cpu) { q = p; while (q != "" && q != root && q in parent && q != 1) q = parent[q]; if (q == root) s += cpu[p] } printf "%.2f\n", s }'
}
sleep 3
a=$(tree_cpu)
sleep "$IDLE_SEC"
b=$(tree_cpu)
cpus=$(sysctl -n hw.logicalcpu)
echo "INFO  idle CPU over ${IDLE_SEC} s: $(echo "scale=3; ($b - $a) / $IDLE_SEC * 100 / $cpus" | bc)% of the machine ($(echo "($b - $a) * 1000" | bc) ms CPU, $cpus logical CPUs; ps time has 10 ms steps)"
grep -o 'TABSPLUS .*' "$profile/veyra_debug.log" 2>/dev/null | tail -8 | sed 's/^/LOG   /'

kill "$pid" 2>/dev/null
i=0
while kill -0 "$pid" 2>/dev/null && [ $i -lt 150 ]; do sleep 0.1; i=$((i + 1)); done
kill -0 "$pid" 2>/dev/null && kill -9 "$pid"
[ "$keep" = "--keep" ] || rm -rf "$run"
if [ $code -eq 0 ]; then echo "Tabs pack end-to-end check (macOS): PASS"; exit 0; fi
echo "Tabs pack end-to-end check (macOS): FAIL"; exit 1
