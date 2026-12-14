#!/bin/sh
# macOS: clicks and typing through AppKit's real event routing (app/core/mac_input_selftest.cc).
# Covers: KNOWN_GAPS #14 (tabs hosted in the window on macOS), PLT-007
#
# Runs Veyra.app --veyra-mac-input-test on a fresh profile under /tmp (--use-mock-keychain
# --veyra-test-file-keystore: nothing touches the login keychain). The test posts NSEvents to Veyra's own
# event queue only (no global input: the cursor and other apps are untouched), but it makes Veyra the active
# app so that key events reach its window: a Veyra window appears in front for about 40 s.
# Prints the "MACINPUTTEST ..." lines of <profile>/veyra_debug.log. Exit code 0 = pass.
#
# MODE=menu: right-click context menus only (--veyra-mac-input-test=menu: page, link with "Open Link in New
# Tab" picked, video; a blob: (MediaSource) video with Loop, Show Controls and Picture in Picture picked from the
# menu; an image with Copy Image; about 30 s). Veyra opens in the background (open -g) and is never activated, so
# the front app keeps the focus; each menu shows for 0.4 s and is closed by the test. A Picture in Picture window
# shows for about 3 s, and Copy Image replaces the Mac's clipboard with a small test image.
#
# MODE=find: the find bar of Alloy tabs only (--veyra-mac-input-test=find --veyra-alloy-tabs, PG-002: Cmd+F, typing,
# Enter / Shift+Enter / Cmd+G / Cmd+Shift+G, a click on the bar, Esc, tab switches, 0/0; about 30 s, Veyra in front).
# Chrome-style tabs (the default since 2026-12-14) use Chrome's own find bar.
#
#   [MODE=menu|find] tests/window/mac_input_e2e_mac.sh [path/to/Veyra.app] [--keep]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
keep=${2:-}
mode=${MODE:-}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }

run=$(mktemp -d /tmp/veyra-macinput-XXXXXX)
profile="$run/profile"
mkdir -p "$profile"
echo "Work folder: $run"

if [ "$mode" = "find" ]; then
  test_switch="--veyra-mac-input-test=find --veyra-alloy-tabs"; open_flags="-n"
elif [ "$mode" = "menu" ]; then
  test_switch="--veyra-mac-input-test=menu"; open_flags="-n -g"
else
  test_switch="--veyra-mac-input-test"; open_flags="-n"
fi
# shellcheck disable=SC2086  # open_flags and test_switch hold two flags.
open $open_flags "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
  $test_switch --veyra-shields-no-update --disable-backgrounding-occluded-windows
# Wait for the browser (only the process with this run's profile) to quit by itself.
pid=""
i=0
while [ $i -lt 1200 ]; do
  pid=$(pgrep -f -- "--veyra-user-data-dir=$profile" | head -1)
  [ -n "$pid" ] && break
  sleep 0.1; i=$((i + 1))
done
i=0
while [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null && [ $i -lt 120 ]; do sleep 1; i=$((i + 1)); done
if [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null; then
  echo "timed out; stopping the launched browser"
  kill "$pid"
  sleep 3
fi

ok=1
log="$profile/veyra_debug.log"
if [ -f "$log" ]; then
  grep -o 'MACINPUTTEST .*' "$log"
  grep -q 'MACINPUTTEST RESULT PASS' "$log" || ok=0
else
  echo "FAIL  no log at $log"; ok=0
fi
echo "$(grep -cE 'MACINPUTTEST [^R ][^ ]* PASS' "$log" 2>/dev/null) checks passed, $(grep -cE 'MACINPUTTEST [^R ][^ ]* FAIL' "$log" 2>/dev/null) failed"

[ "$keep" = "--keep" ] || rm -rf "$run"
if [ $ok -eq 1 ]; then echo "RESULT PASS"; exit 0; fi
echo "RESULT FAIL"; exit 1
