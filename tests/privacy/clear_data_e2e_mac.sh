#!/bin/bash
# macOS version of tests/privacy/clear_data_e2e.ps1 (PRIV-022, privacy audit P4; HIS-003): "Clear browsing data" and
# the history time-range delete also clear Chromium's hidden lists of visited sites at the next start. On macOS the
# network service keeps its files in the profile folder itself (Windows: <profile>/Network).
# Veyra.app (test build: mac-arm64-dev) on a fresh profile under /tmp with --use-mock-keychain
# --veyra-test-file-keystore (no Keychain prompt), driven by clear_data_cdp.mjs over its test-only CDP port (no
# desktop input). Runs: browse, store, clear (Settings dialog), verify, browse + history (veyra://history dialog), start.
# PRIV-022 follow-up: "Cookies" also clears site storage (localStorage, IndexedDB, Cache Storage, service workers) at
# once and what is left at the next start (marker Veyra/clear-site-data.pending); Veyra's own page storage, bookmarks,
# passwords and history stay; a page left open during the clear keeps running (see clear_data_cdp.mjs).
#   tests/privacy/clear_data_e2e_mac.sh [path/to/Veyra.app] [real sites, comma separated, or -]
set -u
command -v node >/dev/null || { [ -x /opt/homebrew/bin/brew ] && eval "$(/opt/homebrew/bin/brew shellenv)"; }
here=$(cd "$(dirname "$0")" && pwd)
app=${1:-$here/../../out/mac-arm64-dev/app/Release/Veyra.app}
sites=${2:-https://en.wikipedia.org/wiki/Main_Page,https://www.cloudflare.com/}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }
command -v node >/dev/null || { echo "node not found (brew install node)"; exit 2; }
node_args=(--no-warnings)
[ "$(node -p 'process.versions.node.split(".")[0]')" -lt 22 ] && node_args+=(--experimental-websocket)

root=$(mktemp -d /tmp/veyra-cleardata.XXXXXX)
prof="$root/Default"
marker="$prof/Veyra/clear-host-lists.pending"
site_marker="$prof/Veyra/clear-site-data.pending"
extra=()
# Website IndexedDB folders (http_/https_) left in the profile.
web_idb() { ls "$prof/IndexedDB" 2>/dev/null | grep -E '^https?_'; }
# Entries of Chromium's per-site visit records in Preferences (site and media engagement); -1: unreadable.
engaged() {
  node -e 'const fs=require("fs");const p=process.argv[1];if(!fs.existsSync(p)){console.log(0);process.exit()}
try{const e=JSON.parse(fs.readFileSync(p,"utf8")).profile?.content_settings?.exceptions||{};
console.log(["site_engagement","media_engagement"].reduce((n,k)=>n+Object.keys(e[k]||{}).length,0))}catch{console.log(-1)}' "$prof/Preferences"
}
fails=0
check() { if [ "$1" = 0 ]; then echo "PASS  $2"; else echo "FAIL  $2"; fails=$((fails + 1)); fi; }
free_port() { node -e 'const s=require("net").createServer().listen(0,"127.0.0.1",()=>{console.log(s.address().port);s.close()})'; }
# One fixture port for every run: site storage belongs to an origin (port included), so the sites stay the same.
fixture=$(free_port)
needles=()
if [ "$sites" != - ]; then
  IFS=',' read -ra list <<<"$sites"
  for u in "${list[@]}"; do h=${u#*://}; h=${h%%/*}; needles+=("$(echo "$h" | awk -F. '{print $(NF-1)"."$NF}')"); done
fi
lists=("Network Persistent State" "Reporting and NEL" "SCT Auditing Pending Reports" "Trust Tokens" "Shared Dictionary" DIPS
  PersistentOriginTrials "Site Characteristics Database" heavy_ad_intervention_opt_out.db BudgetDatabase
  "Network/Network Persistent State" "Network/Reporting and NEL" "Network/Trust Tokens")
# Prints "<list> -> <host>" for every list that names a visited real site.
listed() {
  for f in "${lists[@]}"; do
    [ -e "$prof/$f" ] || continue
    for n in ${needles[@]+"${needles[@]}"}; do grep -rqa -- "$n" "$prof/$f" && echo "$f -> $n"; done
  done
}
pid=
stop() {
  [ -n "$pid" ] || return
  # Graceful first (CDP Browser.close: Chromium writes its files and cookies as on a normal quit), then SIGTERM.
  node "${node_args[@]}" -e '(async () => {
    try {
      const v = await (await fetch(`http://127.0.0.1:${process.argv[1]}/json/version`)).json();
      const ws = new WebSocket(v.webSocketDebuggerUrl);
      ws.onopen = () => ws.send(JSON.stringify({ id: 1, method: "Browser.close" }));
      setTimeout(() => process.exit(0), 3000);
    } catch { process.exit(0); }
  })()' "$port" 2>/dev/null
  for _ in $(seq 1 30); do kill -0 "$pid" 2>/dev/null || break; sleep 0.5; done
  kill -TERM "$pid" 2>/dev/null
  for _ in $(seq 1 40); do kill -0 "$pid" 2>/dev/null || break; sleep 0.5; done
  kill -0 "$pid" 2>/dev/null && kill -KILL "$pid" 2>/dev/null
  sleep 1
  pkill -f -- "--veyra-user-data-dir=$root" 2>/dev/null
  pid=
}
trap 'stop; rm -rf "$root"' EXIT
start() {
  port=$(free_port)
  open -n "$app" --args "--veyra-user-data-dir=$root" --use-mock-keychain --veyra-test-file-keystore \
    "--veyra-test-remote-debugging-port=$port" --disable-backgrounding-occluded-windows --veyra-shields-no-update \
    --veyra-start-url=about:blank ${extra[@]+"${extra[@]}"}
  for _ in $(seq 1 60); do pid=$(pgrep -f -- "--veyra-user-data-dir=$root" | head -1); [ -n "$pid" ] && [ -d "$prof" ] && break; sleep 0.5; done
  [ -n "$pid" ] || { echo "FAIL  Veyra did not start"; exit 1; }
  # Up (the start-up clean-up has run) once the CDP port answers.
  for _ in $(seq 1 60); do curl -fs "http://127.0.0.1:$port/json/version" >/dev/null && break; sleep 0.5; done
}
phase() { # phase <name>: one run driven by clear_data_cdp.mjs; extra checks while it runs come from $1-specific code
  start
  if [ "$1" = verify ]; then
    [ ! -e "$marker" ]; check $? 'the start carried out the marker (gone)'
    l=$(listed); [ -z "$l" ]; check $? "no visited https site in Chromium's lists after the restart ${l//$'\n'/; }"
    [ ! -e "$site_marker" ]; check $? 'the start carried out the site data marker (gone)'
    w=$(web_idb); [ -z "$w" ]; check $? "no website IndexedDB folder after the restart $w"
    echo "INFO  after the restart: $(cd "$prof" && ls -d 'Local Storage' 'Session Storage' IndexedDB 'Service Worker' 'File System' WebStorage 2>/dev/null | tr '\n' ',')"
  fi
  if [ "$1" = start ]; then sleep 4; else
    node "${node_args[@]}" "$here/clear_data_cdp.mjs" "$port" "$fixture" "$1" "$sites" || fails=$((fails + 1))
  fi
  stop
}

phase browse
if [ ${#needles[@]} -gt 0 ]; then
  l=$(listed); [ -n "$l" ]; check $? "control: Chromium's lists name the visited https sites before a clear"
  echo "${l}" | sed 's/^/INFO  listed: /'
fi
[ ! -e "$marker" ]; check $? 'no clear requested yet: no marker'
phase store
w=$(web_idb); [ -n "$w" ]; check $? 'control: website IndexedDB folders exist before the clear'
[ ! -e "$site_marker" ]; check $? 'no site data clear requested yet'
extra=("--veyra-start-urls=http://127.0.0.1:$fixture/keep.html")
phase clear
extra=()
[ -e "$marker" ]; check $? 'the clear left the marker for the next start'
[ -e "$site_marker" ]; check $? 'the cookies clear left the site data marker for the next start'
phase verify
l=$(listed); [ -z "$l" ]; check $? "still none after a session with loopback pages only ${l//$'\n'/; }"
[ ${#needles[@]} -gt 0 ] && phase browse
before=$(engaged)
phase history
after=$(engaged)
if [ "$before" -gt 0 ]; then
  [ "$after" = 0 ]; check $? "the history delete emptied the site engagement lists ($before entries before, $after after)"
else
  echo "INFO  no engagement entries before the history delete ($before); $after after"
fi
[ -e "$marker" ]; check $? 'the history time-range delete left the marker'
[ ! -e "$site_marker" ]; check $? 'a history delete does not ask for a site data clear'
phase start
[ ! -e "$marker" ]; check $? 'the next start carried it out'
l=$(listed); [ -z "$l" ]; check $? "no visited https site in the lists after the history delete and a restart ${l//$'\n'/; }"

if [ "$fails" = 0 ]; then echo "Clear browsing data (host lists) end-to-end (macOS): PASS"; exit 0; fi
echo "Clear browsing data (host lists) end-to-end (macOS): FAIL ($fails)"
exit 1
