#!/bin/bash
# macOS updates end to end (UPD-001..UPD-005 on macOS, UPD-003; app/services/update/mac_install.h):
# a throwaway signing key, a local feed on 127.0.0.1 (feed_server.js), and one dev build packaged as several
# versions (veyra-version-override, test builds only):
#   A. restart path: 0.90.0 finds 0.90.1, downloads, verifies, stages, "Restart to update" (test switch),
#      the updater helper swaps the bundle, relaunches it, 0.90.1 reports healthy; 0.90.0 kept for rollback.
#   B. rollback: 0.90.2 exits at start (veyra-test-crash-at-start); after 3 launches without a health report
#      the helper puts 0.90.1 back, 0.90.2 is skipped from then on (the feed still offers it).
#   C. apply at the next start: 0.90.3 is staged by a run that quits normally; the next start hands off to the
#      helper before CEF starts and comes back as 0.90.3.
#   D. folder not writable: updates off (not-writable), no request to the feed.
#   E. a tampered package is rejected (hash), nothing staged.
#   F. the MCP connector's stdio relay ("Veyra --mcp-stdio", kept running by the Claude app) does not block an
#      update: 0.90.5 installs while it runs, and it keeps running.
#   G. another process still runs from the bundle: the update waits, and the helper opens Veyra again unchanged
#      (a click on Veyra never ends in nothing).
# Everything lives in ~/VeyraBuilds.noindex/update-e2e-<pid> (never /Applications, never the owner's profile):
# test bundles are started with --veyra-user-data-dir=<work>/profile --use-mock-keychain
# --veyra-test-file-keystore and --veyra-update-test-any-folder; the helper skips lsregister outside the
# Applications folders, and the test bundles are unregistered from LaunchServices at the end.
# Windows appear for a few minutes. Needs Homebrew's node. Exit code 0 = pass.
#
#   tests/update/update_e2e_mac.sh <path/to/mac-arm64-dev/app/Release/Veyra.app> [--keep]
set -u
here=$(cd "$(dirname "$0")" && pwd)
app=${1:-}
keep=${2:-}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "usage: $0 <dev Veyra.app> [--keep]"; exit 2; }
app=$(cd "$app" && pwd)
tool="$(dirname "$app")/veyra_release_tool"
[ -x "$tool" ] || { echo "veyra_release_tool not found next to $app"; exit 2; }
[ -x "$app/Contents/MacOS/veyra-updater" ] || { echo "Veyra.app has no veyra-updater"; exit 2; }
"$tool" build-info | grep -q 'test_hooks=1' || { echo "needs a build with update test hooks (mac-arm64-dev)"; exit 2; }
NODE=${NODE:-/opt/homebrew/bin/node}
LSREG=/System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister

W="$HOME/VeyraBuilds.noindex/update-e2e-$$"
mkdir -p "$W/feed/macos-arm64" "$W/stage" "$W/install" "$W/profile"
B="$W/install/Veyra.app"
U="$W/profile/Updates"
VLOG="$W/profile/veyra_debug.log"
LOG="$W/all-runs.log"  # Every start rewrites veyra_debug.log: follow it by name and keep everything.
FEEDLOG="$W/feed.log"
echo "Work folder: $W"
touch "$VLOG"
tail -n +1 -F "$VLOG" > "$LOG" 2>/dev/null &
disown

pass=0
fail=0
check() {  # check <name> <condition...>
  local name=$1; shift
  if "$@"; then echo "PASS  $name"; pass=$((pass + 1)); else echo "FAIL  $name"; fail=$((fail + 1)); fi
}
has() { grep -qF -- "$2" "$1" 2>/dev/null; }
count() { grep -cF -- "$2" "$1" 2>/dev/null || true; }
version_of() { cat "$1/Contents/MacOS/veyra-version-override" 2>/dev/null; }
state() { grep "^$1"$'\t' "$U/install.state" 2>/dev/null | cut -f2 | tr '\n' ' ' | sed 's/ $//'; }
both() { "$1" "$2" && "$3" "$4"; }  # both <test> <path> <test> <path>
isdir() { [ -d "$1" ]; }
absent() { [ ! -e "$1" ]; }

cleanup() {
  pkill -f -- "$W/" 2>/dev/null
  touch "$W/feed-stop"
  sleep 1
  # Out of LaunchServices again: the test bundles and their helper apps (macOS registers "Veyra Helper (Alerts)").
  find "$W" -name '*.app' -type d -prune 2>/dev/null | while read -r b; do
    "$LSREG" -u "$b" >/dev/null 2>&1
    find "$b/Contents/Frameworks" -maxdepth 1 -name '*.app' -type d 2>/dev/null | while read -r h; do
      "$LSREG" -u "$h" >/dev/null 2>&1
    done
  done
  if [ "$keep" != "--keep" ]; then chmod -R u+w "$W" 2>/dev/null; rm -rf "$W"; fi
}
trap cleanup EXIT

# --- key, feed, packages -------------------------------------------------------
"$tool" keygen --secret="$W/test.key" --public="$W/test.pub" >/dev/null || exit 1
publish() {  # publish <version> [crash]
  local v=$1
  rm -rf "$W/stage/$v"; mkdir -p "$W/stage/$v"
  ditto "$app" "$W/stage/$v/Veyra.app"
  printf '%s' "$v" > "$W/stage/$v/Veyra.app/Contents/MacOS/veyra-version-override"
  [ "${2:-}" = crash ] && printf 'test' > "$W/stage/$v/Veyra.app/Contents/MacOS/veyra-test-crash-at-start"
  local zip="$W/feed/macos-arm64/veyra-$v-macos-arm64.zip"
  "$tool" package --dir="$W/stage/$v" --out="$zip" >/dev/null || return 1
  printf 'Veyra %s (end-to-end test)\n' "$v" > "$W/notes.txt"
  "$tool" manifest --secret="$W/test.key" --package="$zip" --version="$v" --channel=stable \
    --platform=macos-arm64 --cef=test --chromium=test --notes-file="$W/notes.txt" \
    --out="$W/feed/macos-arm64/stable.json" >/dev/null || return 1
  "$tool" verify --manifest="$W/feed/macos-arm64/stable.json" --package="$zip" --public="$W/test.pub" \
    --platform=macos-arm64 >/dev/null || return 1
  rm -rf "$W/stage/$v"
}
"$NODE" "$here/feed_server.js" "$W/feed" "$FEEDLOG" "$W/port" &
for i in $(seq 1 40); do [ -s "$W/port" ] && break; sleep 0.25; done
PORT=$(cat "$W/port")
echo "Feed: http://127.0.0.1:$PORT/"

ditto "$app" "$B"
printf '0.90.0' > "$B/Contents/MacOS/veyra-version-override"

busy() {  # Veyra or the updater of the test copy runs (case F's relay and case G's blocker left out)
  ps -axo command= | grep -F -- "$W/install" | grep -vF -- "--mcp-stdio" | grep -vF veyra-test-blocker |
    grep -vF grep | grep -q . && return 0
  pgrep -f -- "--bundle=$B" >/dev/null
}

run() {  # run <exit after s> [extra switches...]: starts the installed copy and waits until nothing runs from $W
  local after=$1; shift
  open -n "$B" --args "--veyra-user-data-dir=$W/profile" --use-mock-keychain --veyra-test-file-keystore \
    "--veyra-update-feed=http://127.0.0.1:$PORT/" "--veyra-update-test-key=$W/test.pub" \
    --veyra-update-first-check=2 --veyra-update-interval=3 --veyra-update-health-delay=5 \
    --veyra-update-test-any-folder \
    "--veyra-update-test-exit-after=$after" --veyra-shields-no-update "$@"
  sleep 3
  local i=0
  while busy; do
    i=$((i + 1))
    if [ $i -gt 400 ]; then echo "TIMEOUT: still running"; pkill -f -- "$W/"; sleep 2; return 1; fi
    sleep 1
  done
}

# --- A. restart path ---------------------------------------------------------------
publish 0.90.1 || { echo "packaging failed"; exit 1; }
run 60 --veyra-update-test-restart
check "A: 0.90.0 staged 0.90.1" has "$LOG" "update: staged 0.90.1; applies on restart"
check "A: restart handed to the updater" has "$LOG" "update: restarting into 0.90.1"
check "A: helper swapped the bundle" has "$U/updater.log" "installed 0.90.1 in place of 0.90.0"
check "A: installed bundle is 0.90.1" [ "$(version_of "$B")" = 0.90.1 ]
check "A: relaunched copy runs 0.90.1" has "$LOG" "update: running 0.90.1"
check "A: 0.90.1 reported healthy" has "$U/updater.log" "0.90.1 reported healthy"
check "A: install.state current 0.90.1" [ "$(state current)" = 0.90.1 ]
check "A: previous 0.90.0 kept" [ "$(state previous)" = 0.90.0 ]
check "A: kept bundle is 0.90.0" [ "$(version_of "$U/app/0.90.0/Veyra.app")" = 0.90.0 ]
check "A: probation over" [ -z "$(state trial)" ]
check "A: pending consumed" [ ! -e "$U/pending" ]
check "A: no leftover next to the bundle" [ -z "$(ls -A "$W/install" | grep -v '^Veyra.app$')" ]
check "A: framework links kept" [ -L "$B/Contents/Frameworks/Chromium Embedded Framework.framework/Versions/Current" ]
check "A: helper executable kept its mode" [ -x "$B/Contents/MacOS/veyra-updater" ]
check "A: test keystore used (no keychain)" [ -d "$W/profile/TestKeystore" ]
check "A: no cookies or credentials sent" [ "$(grep -c '"cookie":true\|"authorization":true' "$FEEDLOG")" = 0 ]
check "A: only the feed's macos-arm64 files" [ "$(grep -vc '"path":"/macos-arm64/' "$FEEDLOG")" = 0 ]

# --- B. rollback of a version that does not start -------------------------------------
publish 0.90.2 crash || exit 1
run 60 --veyra-update-test-restart
check "B: helper installed 0.90.2" has "$U/updater.log" "installed 0.90.2 in place of 0.90.1"
check "B: three failed launches" [ "$(count "$U/updater.log" "of 0.90.2 ended without a healthy start")" = 3 ]
check "B: rolled back to 0.90.1" has "$U/updater.log" "rolled back 0.90.2 to 0.90.1"
check "B: installed bundle is 0.90.1 again" [ "$(version_of "$B")" = 0.90.1 ]
check "B: 0.90.2 skipped" [ "$(state skipped)" = 0.90.2 ]
check "B: relaunched 0.90.1 ignores 0.90.2" has "$LOG" "update: 0.90.2 was rolled back before; skipped"
check "B: no crash marker left in the bundle" [ ! -e "$B/Contents/MacOS/veyra-test-crash-at-start" ]

# --- C. apply at the next start ------------------------------------------------------
publish 0.90.3 || exit 1
run 40
check "C: 0.90.3 staged by a normal run" has "$LOG" "update: staged 0.90.3; applies on restart"
check "C: still 0.90.1 after a normal quit" [ "$(version_of "$B")" = 0.90.1 ]
run 30
check "C: the next start handed off and installed 0.90.3" has "$U/updater.log" "installed 0.90.3 in place of 0.90.1"
check "C: installed bundle is 0.90.3" [ "$(version_of "$B")" = 0.90.3 ]
check "C: 0.90.3 reported healthy" has "$U/updater.log" "0.90.3 reported healthy"
check "C: previous 0.90.1 kept, older removed" both isdir "$U/app/0.90.1/Veyra.app" absent "$U/app/0.90.0"
check "C: 0.90.2 still skipped" [ "$(state skipped)" = 0.90.2 ]

# --- D. folder not writable --------------------------------------------------------------
requests=$(wc -l < "$FEEDLOG")
chmod a-w "$W/install"
run 12
chmod u+w "$W/install"
check "D: updates off, folder not writable" has "$LOG" "updates off: Updates are off: Veyra cannot replace itself"
check "D: no request to the feed" [ "$(wc -l < "$FEEDLOG")" = "$requests" ]

# --- E. tampered package -------------------------------------------------------------
publish 0.90.4 || exit 1
printf 'x' >> "$W/feed/macos-arm64/veyra-0.90.4-macos-arm64.zip"
run 25
check "E: tampered package rejected" has "$LOG" "update: package rejected"
check "E: nothing staged" both absent "$U/pending" absent "$U/app/0.90.4"
check "E: still 0.90.3" [ "$(version_of "$B")" = 0.90.3 ]

# --- F. the connector's stdio relay keeps running ------------------------------------------
# An MCP client (the Claude app) keeps "Veyra --mcp-stdio" running from the bundle for days; it must not block
# updates (seen 2026-12-15: the owner's Mac stayed on 0.3.6 and every click on Veyra opened nothing).
publish 0.90.5 || exit 1
mkfifo "$W/relay.in"
"$B/Contents/MacOS/Veyra" --mcp-stdio "--veyra-user-data-dir=$W/profile" < "$W/relay.in" > /dev/null 2>&1 &
relay=$!
exec 7> "$W/relay.in"  # Its stdin stays open (nothing written: it never contacts Veyra) until case F ends.
sleep 1
check "F: relay runs from the bundle" kill -0 "$relay"
run 40
check "F: 0.90.5 staged by a normal run" has "$LOG" "update: staged 0.90.5; applies on restart"
run 30
check "F: installed 0.90.5 while the relay runs" has "$U/updater.log" "installed 0.90.5 in place of 0.90.3"
check "F: installed bundle is 0.90.5" [ "$(version_of "$B")" = 0.90.5 ]
check "F: 0.90.5 reported healthy" has "$U/updater.log" "0.90.5 reported healthy"
check "F: relay still runs" kill -0 "$relay"
exec 7>&-  # End of input: the relay exits.
gone() { local s; s=$(ps -o stat= -p "$1" 2>/dev/null); [ -z "$s" ] || [[ "$s" == Z* ]]; }  # Exited (a zombie counts).
for i in $(seq 1 20); do gone "$relay" && break; sleep 0.25; done
check "F: relay ended with its input" gone "$relay"
wait "$relay" 2>/dev/null

# --- G. something else still runs from the bundle: the update waits, Veyra opens again ----------------
publish 0.90.6 || exit 1
run 40
check "G: 0.90.6 staged by a normal run" has "$LOG" "update: staged 0.90.6; applies on restart"
# A program of our own (macOS kills a copy of /bin/sleep at once: Apple's binaries run only from their place).
printf '#include <stdlib.h>\n#include <unistd.h>\nint main(int c, char** v) { sleep(c > 1 ? atoi(v[1]) : 50); return 0; }\n' |
  cc -x c -o "$B/Contents/Resources/veyra-test-blocker" - || { echo "cc failed"; exit 1; }
"$B/Contents/Resources/veyra-test-blocker" 50 &
blocker=$!
before=$(count "$LOG" "update: running 0.90.5")
run 60
check "G: update left for later" has "$U/updater.log" "Veyra still runs from $B; update left for its next start"
check "G: Veyra opened again" has "$U/updater.log" "opened Veyra again without the update"
check "G: the reopened copy ran 0.90.5" [ "$(count "$LOG" "update: running 0.90.5")" -gt "$before" ]
check "G: still 0.90.5" [ "$(version_of "$B")" = 0.90.5 ]
wait "$blocker" 2>/dev/null
rm -f "$B/Contents/Resources/veyra-test-blocker"

echo "--- updater.log"
cat "$U/updater.log"
echo "RESULT: $pass passed, $fail failed"
[ $fail -eq 0 ]
