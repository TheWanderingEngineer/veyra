#!/bin/bash
# macOS version of tests/update/certdata_e2e.ps1 (PRIV-004, security audit S8; docs/adr/0017-certificate-data-via-own-feed.md):
# the CRLSet and PKI Metadata (CT log list) come from Veyra's own feed (here tests/update/certdata_feed.mjs on
# 127.0.0.1, serving Google's genuine files from tests/fixtures/certdata), never from Google; Chromium's component
# updater is registered but every one of its checks is refused (ERR_UNSAFE_PORT); a feed that is off, unreachable or
# serves altered files changes nothing. Five runs (off, unreachable, install + 75 s hold, current, tampered) of
# Veyra.app (test build: mac-arm64-dev) on fresh profiles under /tmp with --use-mock-keychain
# --veyra-test-file-keystore (no Keychain prompt), each with a NetLog, driven by certdata_cdp.mjs over the test-only
# CDP port (no desktop input).
#   tests/update/certdata_e2e_mac.sh [path/to/Veyra.app]
set -u
command -v node >/dev/null || { [ -x /opt/homebrew/bin/brew ] && eval "$(/opt/homebrew/bin/brew shellenv)"; }
here=$(cd "$(dirname "$0")" && pwd)
app=${1:-$here/../../out/mac-arm64-dev/app/Release/Veyra.app}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }
command -v node >/dev/null || { echo "node not found (brew install node)"; exit 2; }
node_args=(--no-warnings)
[ "$(node -p 'process.versions.node.split(".")[0]')" -lt 22 ] && node_args+=(--experimental-websocket)

work=$(mktemp -d /tmp/veyra-certdata.XXXXXX)
fails=0
check() { if [ "$1" = 0 ]; then echo "PASS  $2"; else echo "FAIL  $2"; fails=$((fails + 1)); fi; }
free_port() { node -e 'const s=require("net").createServer().listen(0,"127.0.0.1",()=>{console.log(s.address().port);s.close()})'; }
pid=
feed=
root=
stop() {
  if [ -n "$pid" ]; then
    # Graceful first (CDP Browser.close: the NetLog is finished as on a normal quit), then SIGTERM.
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
  fi
  if [ -n "$feed" ]; then kill "$feed" 2>/dev/null; feed=; fi
}
trap 'stop; rm -rf "$work"' EXIT

# run <phase> <profile root> <feed mode or -> <hold seconds> <min component-updater checks>
run() {
  local phase=$1 mode=$3 hold=$4 min=$5
  root=$2
  port=$(free_port); page=$(free_port); feedport=$(free_port)
  netlog="$work/$phase.netlog.json"; requests="$work/$phase.requests.txt"; : >"$requests"
  if [ "$mode" != - ]; then
    node "$here/certdata_feed.mjs" "$feedport" "$mode" "$requests" >/dev/null &
    feed=$!
    sleep 0.7
  fi
  local extra=()
  [ "$phase" != off ] && extra+=("--veyra-update-feed=http://127.0.0.1:$feedport/")
  open -n "$app" --args "--veyra-user-data-dir=$root" --use-mock-keychain --veyra-test-file-keystore \
    "--veyra-test-remote-debugging-port=$port" --disable-backgrounding-occluded-windows --veyra-shields-no-update \
    --veyra-start-url=about:blank --veyra-certdata-test-first-check=2 "--log-net-log=$netlog" \
    --net-log-capture-mode=Default ${extra[@]+"${extra[@]}"}
  for _ in $(seq 1 60); do pid=$(pgrep -f -- "--veyra-user-data-dir=$root" | head -1); [ -n "$pid" ] && break; sleep 0.5; done
  [ -n "$pid" ]; check $? "$phase: Veyra starts"
  for _ in $(seq 1 60); do curl -fs "http://127.0.0.1:$port/json/version" >/dev/null && break; sleep 0.5; done
  node "${node_args[@]}" "$here/certdata_cdp.mjs" "$port" "$page" "$phase" "$work/$phase.status.json" "$hold" || fails=$((fails + 1))
  stop
  node "$here/certdata_netlog.mjs" "$netlog" "$phase" "$min" || fails=$((fails + 1))
}
versions() { [ -d "$1" ] && find "$1" -mindepth 1 -maxdepth 1 -type d -exec basename {} \; | grep -E '^[0-9.]+$'; }

A="$work/profileA"
B="$work/profileB"
run off "$B" - 0 0
rm -rf "$B"
run unreachable "$B" - 0 0
[ -z "$(versions "$B/CertificateRevocation")" ]; check $? 'unreachable: no CRLSet folder created'
rm -rf "$B"

run install "$A" good 75 1
req=$(cat "$work/install.requests.txt")
echo "INFO  install: feed requests: ${req//$'\n'/; }"
grep -qx 'GET /certdata/index.json 200' <<<"$req" &&
  grep -qx 'GET /certdata/hfnkpimlhhgieaddgfemjhofmfblmnib_10990.crx3 200' <<<"$req" &&
  grep -qx 'GET /certdata/efniojlnjndmcbiieegkicadnoecjjef_1863.crx3 200' <<<"$req"
check $? 'install: index and both files fetched from the feed'
[ -f "$A/CertificateRevocation/10990/crl-set" ]; check $? 'install: <root>/CertificateRevocation/10990/crl-set on disk'
[ -f "$A/CertificateRevocation/10990/manifest.json" ]; check $? 'install: CRLSet manifest.json on disk'
[ -f "$A/PKIMetadata/1863/ct_config.pb" ]; check $? 'install: <root>/PKIMetadata/1863/ct_config.pb on disk'
[ ! -e "$A/CertificateRevocation/.veyra-staging" ]; check $? 'install: no staging folder left'
[ "$(wc -c <"$A/CertificateRevocation/10990/crl-set" | tr -d ' ')" = 33572 ]; check $? 'install: crl-set is the signed file (33572 bytes)'

run current "$A" good 0 0
req=$(grep -v '^$' "$work/current.requests.txt")
echo "INFO  current: feed requests: ${req//$'\n'/; }"
[ -n "$req" ] && [ -z "$(grep -vx 'GET /certdata/index.json 200' <<<"$req")" ]; check $? 'current: only index.json requested'
versions "$A/CertificateRevocation" | grep -qx 10990; check $? 'current: CRLSet 10990 kept by Chromium'

run tampered "$B" tampered 0 0
[ -z "$(versions "$B/CertificateRevocation")" ]; check $? 'tampered: nothing in CertificateRevocation'
[ -z "$(versions "$B/PKIMetadata")" ]; check $? 'tampered: nothing in PKIMetadata'

if [ "$fails" = 0 ]; then echo "Certificate data end-to-end (macOS): PASS"; exit 0; fi
echo "Certificate data end-to-end (macOS): FAIL ($fails)"
exit 1
