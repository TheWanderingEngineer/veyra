#!/bin/bash
# macOS runner of the 0.2.9 tools check (the counterpart of tools_e2e.ps1).
# Covers: EXT-011 (macOS: no extensions with Alloy-style tabs, the menu's commands refuse; KNOWN_GAPS 14, 21; with
# CHROME_TABS=1 the extension button menu, ADR-0002 "macOS"), UI-023 (intent search in
# Settings and the palette), DL-008, DL-009 (Smart Downloads), UPD-001 (the check a few seconds after launch and the
# Update pill).
#
# Run 1: Veyra.app on a fresh profile under /tmp (--use-mock-keychain --veyra-test-file-keystore: nothing reaches the
# login keychain), the test-only CDP port, downloads into a temp folder, tools_server.mjs on 127.0.0.1 (www.example.com
# mapped to it); tools_cdp.mjs runs the phases noext, intent, downloads (CHROME_TABS=1: --veyra-chrome-tabs,
# tests/fixtures/extensions/menu_options loaded unpacked, and ext instead of noext). Run 2 (skip with SKIP_UPDATE=1; needs update test hooks): like
# tests/update/update_e2e_mac.sh, a throwaway key, a copy of the app as 0.90.0 under ~/VeyraBuilds.noindex and a local
# feed offering 0.90.1; started WITHOUT a first-check override, so the launch check stages 0.90.1 and the pill shows;
# a click on the pill restarts into 0.90.1 through the updater helper. Only processes started here are stopped; the
# test bundles are unregistered from LaunchServices at the end. Windows appear for a few minutes. Exit 0 = pass.
#
#   tests/tools/tools_e2e_mac.sh [path/to/mac-arm64-dev/app/Release/Veyra.app]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }
app=$(cd "$app" && pwd)
NODE=${NODE:-$(command -v node || echo /opt/homebrew/bin/node)}
LSREG=/System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister
shots=${OUT:--}
results=0

run=$(mktemp -d /tmp/veyra-tools-XXXXXX)
W="$HOME/VeyraBuilds.noindex/tools-e2e-$$"
server=""
feed=""
cleanup() {
  [ -n "$server" ] && kill "$server" 2>/dev/null
  if [ -d "$W" ]; then
    pkill -f -- "$W/" 2>/dev/null
    touch "$W/feed-stop"
    sleep 1
    [ -n "$feed" ] && kill "$feed" 2>/dev/null
    find "$W" -name '*.app' -type d -prune 2>/dev/null | while read -r b; do
      "$LSREG" -u "$b" >/dev/null 2>&1
      find "$b/Contents/Frameworks" -maxdepth 1 -name '*.app' -type d 2>/dev/null | while read -r h; do
        "$LSREG" -u "$h" >/dev/null 2>&1
      done
    done
    chmod -R u+w "$W" 2>/dev/null
    rm -rf "$W"
  fi
  rm -rf "$run"
}
trap cleanup EXIT

free_port() { "$NODE" -e "const s=require('net').createServer().listen(0,'127.0.0.1',()=>{console.log(s.address().port);s.close()})"; }
# Stops the browser whose command line names |marker| (only the one started here) and waits for it.
stop_browser() {
  local pid
  pid=$(pgrep -f -- "$1" | head -1)
  [ -z "$pid" ] && return
  kill "$pid" 2>/dev/null
  local i=0
  while kill -0 "$pid" 2>/dev/null && [ $i -lt 150 ]; do sleep 0.1; i=$((i + 1)); done
  kill -0 "$pid" 2>/dev/null && kill -9 "$pid"
}

# --- Run 1 ------------------------------------------------------------------------------------------------------
profile="$run/profile"
downloads="$run/downloads"
mkdir -p "$profile" "$downloads"
"$NODE" "$here/tools_server.mjs" --port-file "$run/port.txt" &
server=$!
i=0
while [ ! -s "$run/port.txt" ] && [ $i -lt 100 ]; do sleep 0.1; i=$((i + 1)); done
[ -s "$run/port.txt" ] || { echo "fixture server did not start"; exit 1; }
base="http://127.0.0.1:$(tr -d '[:space:]' < "$run/port.txt")"
cdp=$(free_port)
echo "== run 1: $app (fixtures $base)"
if [ "${CHROME_TABS:-0}" = 1 ]; then
  tab_args="--veyra-chrome-tabs --load-extension=$root/tests/fixtures/extensions/menu_options"; phases=ext,intent,downloads
else
  tab_args=""; phases=noext,intent,downloads
fi
# shellcheck disable=SC2086  # tab_args holds two flags (paths without spaces under the checkout).
open -n "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
  "--veyra-test-remote-debugging-port=$cdp" "--veyra-download-dir=$downloads" --veyra-start-url=veyra://newtab/ \
  $tab_args "--host-resolver-rules=MAP www.example.com 127.0.0.1" \
  --veyra-shields-no-update --disable-backgrounding-occluded-windows --mute-audio
"$NODE" --no-warnings "$here/tools_cdp.mjs" "$cdp" "$base" 0 "$shots" "${PHASES:-$phases}" || results=1
# DL-008: files are never moved or renamed.
missing=0
for n in report.pdf 'تقرير سنوي.docx' notes.txt photo.png mystery.bin song.mp3 clip.mp4 archive.zip data.json; do
  if [ ! -f "$downloads/$n" ]; then
    echo "FAIL  $n missing or renamed in the download folder"
    missing=1; results=1
  fi
done
[ $missing = 0 ] && echo "PASS  the downloaded files stay where and as they were saved"
stop_browser "--veyra-user-data-dir=$profile"

# --- Run 2: the launch check and the Update pill --------------------------------------------------------------------
if [ "${SKIP_UPDATE:-}" != 1 ]; then
  echo "== run 2: a 0.90.0 copy, local feed with 0.90.1, Update pill"
  tool="$(dirname "$app")/veyra_release_tool"
  [ -x "$tool" ] && "$tool" build-info | grep -q 'test_hooks=1' || { echo "FAIL  needs veyra_release_tool with update test hooks"; exit 1; }
  mkdir -p "$W/feed/macos-arm64" "$W/stage/0.90.1" "$W/install" "$W/profile"
  B="$W/install/Veyra.app"
  "$tool" keygen --secret="$W/test.key" --public="$W/test.pub" >/dev/null || exit 1
  ditto "$app" "$W/stage/0.90.1/Veyra.app"
  printf '0.90.1' > "$W/stage/0.90.1/Veyra.app/Contents/MacOS/veyra-version-override"
  zip="$W/feed/macos-arm64/veyra-0.90.1-macos-arm64.zip"
  "$tool" package --dir="$W/stage/0.90.1" --out="$zip" >/dev/null || exit 1
  printf 'Veyra 0.90.1 (end-to-end test)\n' > "$W/notes.txt"
  "$tool" manifest --secret="$W/test.key" --package="$zip" --version=0.90.1 --channel=stable \
    --platform=macos-arm64 --cef=test --chromium=test --notes-file="$W/notes.txt" \
    --out="$W/feed/macos-arm64/stable.json" >/dev/null || exit 1
  rm -rf "$W/stage"
  "$NODE" "$root/tests/update/feed_server.js" "$W/feed" "$W/feed.log" "$W/port" &
  feed=$!
  for i in $(seq 1 40); do [ -s "$W/port" ] && break; sleep 0.25; done
  ditto "$app" "$B"
  printf '0.90.0' > "$B/Contents/MacOS/veyra-version-override"
  cdp2=$(free_port)
  # No --veyra-update-first-check: the default check a few seconds after launch is under test.
  open -n "$B" --args "--veyra-user-data-dir=$W/profile" --use-mock-keychain --veyra-test-file-keystore \
    "--veyra-update-feed=http://127.0.0.1:$(cat "$W/port")/" "--veyra-update-test-key=$W/test.pub" \
    --veyra-update-test-any-folder --veyra-update-test-exit-after=120 "--veyra-test-remote-debugging-port=$cdp2" \
    --veyra-shields-no-update --disable-backgrounding-occluded-windows --mute-audio
  "$NODE" --no-warnings "$here/tools_cdp.mjs" "$cdp2" "$base" 0 "$shots" pill || results=1
  if grep -qF '"path":"/macos-arm64/stable.json"' "$W/feed.log" 2>/dev/null; then
    echo "PASS  the launch check asked the feed (no first-check override)"
  else
    echo "FAIL  no manifest request"; results=1
  fi
  # The relaunched copy exits on its own (test exit-after); wait for everything started from $W.
  i=0
  while pgrep -f -- "$W/install" >/dev/null && [ $i -lt 240 ]; do sleep 1; i=$((i + 1)); done
  if grep -qF 'installed 0.90.1 in place of 0.90.0' "$W/profile/Updates/updater.log" 2>/dev/null &&
     [ "$(cat "$B/Contents/MacOS/veyra-version-override" 2>/dev/null)" = 0.90.1 ]; then
    echo "PASS  the pill restarted Veyra; the updater installed 0.90.1"
  else
    echo "FAIL  no restart into 0.90.1 (updater.log: $(tail -3 "$W/profile/Updates/updater.log" 2>/dev/null | tr '\n' ' '))"
    results=1
  fi
fi

[ $results = 0 ] && echo "RESULT PASS" || echo "RESULT FAIL"
exit $results
