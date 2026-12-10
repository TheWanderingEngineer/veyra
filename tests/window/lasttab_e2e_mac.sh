#!/bin/sh
# macOS: closing the last tab keeps the window with a new tab page (TAB-001 since 0.3.2), closing the last window
# quits Veyra (unless "Keep Veyra running when its last window closes" is on), session restore and recently closed
# afterwards (app/core/lasttab_selftest.cc).
# Covers: TAB-001, WIN-001, TAB-003, STR-002, INC-001, PIN-001, PIN-002
#
# Runs Veyra.app --veyra-lasttab-test=<phase> on fresh profiles under /tmp (--use-mock-keychain
# --veyra-test-file-keystore: nothing touches the login keychain): close, restore, pinned and pinnedverify on one
# profile, keeprunning on its own. No input is posted at all (the self-test closes tabs through Veyra's own
# commands); Veyra windows appear for about two minutes. Each phase must log "LASTTABTEST RESULT PASS" and the browser process must then exit by
# itself within EXIT_SEC seconds of the last window (keeprunning: of Quit) being closed.
# Prints the "LASTTABTEST ..." lines. Exit code 0 = pass.
#
#   tests/window/lasttab_e2e_mac.sh [path/to/Veyra.app] [--keep]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
keep=${2:-}
EXIT_SEC=${EXIT_SEC:-15}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }

run=$(mktemp -d /tmp/veyra-lasttab-XXXXXX)
echo "Work folder: $run"
all_ok=1

# Seconds since midnight, local time: now, or of a Chromium log line ("[pid:tid:MMDD/HHMMSS.ffffff:").
now_sod() { perl -MTime::HiRes=time -e '@t = localtime(time); printf "%.3f\n", $t[2]*3600 + $t[1]*60 + $t[0] + (time - int(time))'; }
line_sod() { perl -ne 'if (m{\[\d+:\d+:\d{4}/(\d\d)(\d\d)(\d\d)(\.\d+):}) { printf "%.3f\n", $1*3600 + $2*60 + $3 + $4; exit }'; }

phase() {  # phase <name> <profile dir> <line that starts the exit clock>
  name=$1; profile=$2; marker=$3
  mkdir -p "$profile"
  log="$profile/veyra_debug.log"
  rm -f "$log"
  open -n "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
    "--veyra-lasttab-test=$name" --veyra-shields-no-update --disable-backgrounding-occluded-windows
  pid=""
  i=0
  while [ $i -lt 600 ]; do
    pid=$(pgrep -f -- "MacOS/Veyra --veyra-user-data-dir=$profile" | head -1)
    [ -n "$pid" ] && break
    sleep 0.1; i=$((i + 1))
  done
  i=0
  while [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null && [ $i -lt 1200 ]; do sleep 0.1; i=$((i + 1)); done
  exited_at=$(now_sod)
  ok=1
  if [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null; then
    echo "  timed out; stopping the launched browser"
    kill "$pid"; sleep 3; ok=0
  fi
  if [ -f "$log" ]; then
    grep -o 'LASTTABTEST .*' "$log" | sed 's/^/  /'
    grep -q 'LASTTABTEST RESULT PASS' "$log" || ok=0
    closed_at=$(grep "$marker" "$log" | tail -1 | line_sod)
    if [ -n "$closed_at" ]; then
      secs=$(echo "$exited_at - $closed_at" | bc)
      echo "  exited ${secs} s after: $marker"
      [ "$(echo "$secs >= 0 && $secs <= $EXIT_SEC" | bc)" = 1 ] || ok=0
    else
      echo "  FAIL  no '$marker' line"; ok=0
    fi
    if [ "$name" = keeprunning ]; then
      grep -q 'keeps running without a window' "$log" || { echo "  FAIL  no 'keeps running' line"; ok=0; }
    fi
  else
    echo "  FAIL  no log at $log"; ok=0
  fi
  if [ $ok -eq 1 ]; then echo "Phase $name: PASS"; else echo "Phase $name: FAIL"; all_ok=0; fi
  return $((1 - ok))
}

phase close "$run/profile" 'LASTTABTEST closing the last tabs' && \
  phase restore "$run/profile" 'LASTTABTEST closing the last tabs' && \
  phase pinned "$run/profile" 'LASTTABTEST closing the last tabs' && \
  phase pinnedverify "$run/profile" 'LASTTABTEST closing the last tabs'
phase keeprunning "$run/keep" 'LASTTABTEST quit with no window'

[ "$keep" = "--keep" ] || rm -rf "$run"
if [ $all_ok -eq 1 ]; then echo "RESULT PASS"; exit 0; fi
echo "RESULT FAIL"; exit 1
