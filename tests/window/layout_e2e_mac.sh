#!/bin/sh
# macOS: page bounds next to the tab panel (tests/window/layout_cdp.mjs, as layout_e2e.ps1 on Windows): rail, peek,
# expand on hover, expanding while peeking, tab switches, a window resize, page full screen, SPA navigation, a rail
# menu and focus mode; the page always fills exactly the area next to the panel.
# Covers: VT-002, WIN-005, WIN-007 (owner's 0.2.9 report: a page cut under the hover-opened panel)
#
# One fresh profile under /tmp (--use-mock-keychain --veyra-test-file-keystore: nothing touches the login keychain),
# the test-only CDP port; input is bridge commands and DevTools mouse events into the sidebar page, never OS input.
# Prints PASS / FAIL / INFO lines; exit code 0 = pass.
#
#   tests/window/layout_e2e_mac.sh [path/to/Veyra.app] [--keep]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
keep=${2:-}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }

run=$(mktemp -d /tmp/veyra-layout-XXXXXX)
profile="$run/profile"
mkdir -p "$profile"
port=$(python3 -c 'import socket; s = socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1]); s.close()')
echo "Profile: $profile (CDP port $port)"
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

node --no-warnings "$here/layout_cdp.mjs" "$port" mac "$pid"
code=$?

kill "$pid" 2>/dev/null
i=0
while kill -0 "$pid" 2>/dev/null && [ $i -lt 150 ]; do sleep 0.1; i=$((i + 1)); done
kill -0 "$pid" 2>/dev/null && kill -9 "$pid"
[ "$keep" = "--keep" ] || rm -rf "$run"
if [ $code -eq 0 ]; then echo "Layout end-to-end check (macOS): PASS"; exit 0; fi
echo "Layout end-to-end check (macOS): FAIL"
exit 1
