#!/bin/sh
# macOS: tabs always come back, and a crash says so once (tests/session/session_cdp.mjs, as session_e2e.ps1 on
# Windows). Covers: SES-001 (restore is the default; two windows, pinned / grouped / renamed / muted / ghost tabs,
# the active tab, the window size, a hidden tab panel come back after app.quit, the Cmd+Q path), SES-003 (after a
# browser-process crash), TAB-005, TAB-014, WIN-004, REL-011 (the crash notice once, Save report writes a valid zip).
# The end of the OS session (power off) is not simulated here.
#
# One fresh profile under /tmp (--use-mock-keychain --veyra-test-file-keystore: nothing touches the login keychain),
# the test-only CDP port, never OS input. Crash reports need crash_reporter.cfg in the bundle's Resources: copied
# there for the run if missing (and removed again); Crashpad writes into the test profile (CEF's root_cache_path),
# never ~/Library/Application Support/Veyra. Three runs: setup, afterquit (ends in reliability.crashTest), aftercrash.
#
#   tests/session/session_e2e_mac.sh [path/to/Veyra.app] [--keep]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
keep=${2:-}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }

run=$(mktemp -d /tmp/veyra-session-XXXXXX)
profile="$run/profile"
zip="$run/saved/Veyra-crash-report.zip"  # No spaces: passed through open --args
mkdir -p "$profile" "$run/saved"
free_port() { node -e 'const s = require("net").createServer(); s.listen(0, "127.0.0.1", () => { console.log(s.address().port); s.close(); })'; }
pages=$(free_port)
echo "Profile: $profile (pages port $pages)"
cfg="$app/Contents/Resources/crash_reporter.cfg"
cfg_added=""
if [ ! -f "$cfg" ]; then cp "$root/resources/crash_reporter.cfg" "$cfg" && cfg_added=1; fi

code=0
for phase in setup afterquit aftercrash; do
  port=$(free_port)
  extra=""
  [ "$phase" = aftercrash ] && extra="--veyra-crashreport-test=$zip"
  echo "--- phase $phase (CDP port $port)"
  open -n "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
    "--veyra-test-remote-debugging-port=$port" --veyra-shields-no-update --disable-backgrounding-occluded-windows $extra
  pid=""
  i=0
  while [ $i -lt 600 ]; do
    pid=$(pgrep -f -- "MacOS/Veyra --veyra-user-data-dir=$profile" | head -1)
    [ -n "$pid" ] && break
    sleep 0.1; i=$((i + 1))
  done
  [ -n "$pid" ] || { echo "FAIL  Veyra did not start"; code=1; break; }
  node --no-warnings "$here/session_cdp.mjs" "$port" mac "$phase" "$pages" "$zip"
  code=$?
  # setup and aftercrash quit (app.quit); afterquit crashes.
  i=0
  while kill -0 "$pid" 2>/dev/null && [ $i -lt 300 ]; do sleep 0.1; i=$((i + 1)); done
  if kill -0 "$pid" 2>/dev/null; then
    echo "FAIL  the browser did not $([ "$phase" = afterquit ] && echo crash || echo quit)"
    code=1
    kill "$pid" 2>/dev/null
    sleep 1
    kill -0 "$pid" 2>/dev/null && kill -9 "$pid"
  fi
  if [ "$phase" = afterquit ]; then
    sleep 2
    dumps=$(find "$profile/new" "$profile/pending" "$profile/completed" -name '*.dmp' 2>/dev/null | wc -l | tr -d ' ')
    if [ "$dumps" -ge 1 ]; then echo "PASS  Crashpad wrote $dumps minidump(s) in the test profile"; else echo "FAIL  no minidump in the test profile"; code=1; fi
  fi
  [ $code -eq 0 ] || break
done
[ -n "$cfg_added" ] && rm -f "$cfg"
if [ $code -eq 0 ]; then
  # The log is rotated at every start: this run's, the one before (.1) and the one before that (.2).
  n=$(cat "$profile/veyra_debug.log" "$profile/veyra_debug.1.log" "$profile/veyra_debug.2.log" 2>/dev/null | grep -c 'the previous run did not exit cleanly')
  if [ "$n" = 1 ]; then echo "PASS  only the crash counted as an unclean exit"; else echo "FAIL  unclean exits in the log: $n (want 1)"; code=1; fi
fi
[ "$keep" = "--keep" ] || rm -rf "$run"
if [ $code -eq 0 ]; then echo "Session end-to-end check (macOS): PASS"; exit 0; fi
echo "Session end-to-end check (macOS): FAIL"; exit 1
