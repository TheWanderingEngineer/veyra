#!/bin/sh
# macOS: color palettes end to end (tests/design/palette_cdp.mjs, as palette_e2e.ps1 on Windows): presets, a custom
# accent and gradient, a pale accent moved for contrast, both themes and every finish; the sidebar follows live and a
# page's first frame is already in the palette.
# Covers: THM-014
#
# One fresh profile under /tmp (--use-mock-keychain --veyra-test-file-keystore: nothing touches the login keychain),
# the test-only CDP port, bridge commands only (never OS input). Needs ui/node_modules (typescript) for palette.ts.
# Prints PASS / FAIL / INFO lines; exit code 0 = pass.
#
#   tests/design/palette_e2e_mac.sh [path/to/Veyra.app] [shots dir] [--keep]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
shots=${2:-}
keep=${3:-}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }

run=$(mktemp -d /tmp/veyra-palette-XXXXXX)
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

node --no-warnings "$here/palette_cdp.mjs" "$port" mac "$pid" $shots
code=$?

kill "$pid" 2>/dev/null
i=0
while kill -0 "$pid" 2>/dev/null && [ $i -lt 150 ]; do sleep 0.1; i=$((i + 1)); done
kill -0 "$pid" 2>/dev/null && kill -9 "$pid"
[ "$keep" = "--keep" ] || rm -rf "$run"
if [ $code -eq 0 ]; then echo "Palette end-to-end check (macOS): PASS"; exit 0; fi
echo "Palette end-to-end check (macOS): FAIL"
exit 1
