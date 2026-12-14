#!/bin/sh
# macOS: Chrome-style tabs in their own windows (ADR-0002 "macOS", app/core/tab_browser.h; tests/window/
# mac_chrome_tabs_cdp.mjs): Chrome style, typing and clicks (NSEvents posted to Veyra's own queue), hover, Veyra's
# permission policy then Chrome's bubble, print preview, the PDF viewer, an unpacked extension and its popup,
# switching and closing many tabs, quitting while tabs load; then the memory of 10 tabs, Chrome-style tabs against
# Alloy-style ones (the default). Chrome-style runs pass --veyra-chrome-tabs (the opt-in, ADR-0002 "macOS").
# Covers: KNOWN_GAPS #14, #21, PLT-002, EXT-001, EXT-003
#
# Three runs of Veyra, one at a time, each on a fresh profile under /tmp (--use-mock-keychain
# --veyra-test-file-keystore), its own download folder, the test-only CDP port, never OS input. The first run makes
# Veyra the active app for about 40 s (keys go to the key window only); a permission bubble and a print preview
# show briefly. Exit code 0 = pass.
#
#   tests/window/mac_chrome_tabs_e2e_mac.sh [path/to/Veyra.app]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }
ext="$root/tests/fixtures/extensions/popup_size"
# The fixture's id, from the "key" in its manifest (Chromium: SHA-256 of the key, first 32 hex digits as a-p).
ext_id=$(node -e '
  const m = JSON.parse(require("fs").readFileSync(process.argv[1] + "/manifest.json", "utf8"));
  const h = require("crypto").createHash("sha256").update(Buffer.from(m.key, "base64")).digest("hex").slice(0, 32);
  console.log([...h].map((c) => String.fromCharCode(97 + parseInt(c, 16))).join(""));' "$ext")

run=$(mktemp -d /tmp/veyra-chrometabs-XXXXXX)
echo "Work folder: $run"
ok=1

# start <name> [extra args...]: starts Veyra on a fresh profile; sets $pid and $port.
start() {
  name=$1; shift
  profile="$run/$name/profile"
  mkdir -p "$profile" "$run/$name/downloads"
  port=$(node -e 'const s = require("net").createServer(); s.listen(0, "127.0.0.1", () => { console.log(s.address().port); s.close(); })')
  open -n "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
    "--veyra-test-remote-debugging-port=$port" "--veyra-download-dir=$run/$name/downloads" --veyra-shields-no-update \
    --disable-backgrounding-occluded-windows "$@"
  pid=""
  i=0
  while [ $i -lt 600 ]; do
    pid=$(pgrep -f -- "MacOS/Veyra --veyra-user-data-dir=$profile" | head -1)
    [ -n "$pid" ] && break
    sleep 0.1; i=$((i + 1))
  done
}
# stop: ends the run's Veyra (only the pid it started).
stop() {
  [ -n "$pid" ] || return 0
  kill "$pid" 2>/dev/null
  i=0
  while kill -0 "$pid" 2>/dev/null && [ $i -lt 150 ]; do sleep 0.1; i=$((i + 1)); done
  kill -0 "$pid" 2>/dev/null && kill -9 "$pid"
  return 0
}
# rss_mb <pid>: the resident memory of <pid> and all its descendants, in MB.
rss_mb() {
  ps -A -o pid=,ppid=,rss= | awk -v root="$1" '
    { pp[$1] = $2; rss[$1] = $3 }
    END { n = 0; for (p in rss) { q = p; while (q != "" && q != 0 && q != 1) { if (q == root) { n += rss[p]; break } q = pp[q] } }
          printf "%d\n", n / 1024 }'
}

# 1. The checks.
start main --veyra-chrome-tabs "--load-extension=$ext"
if [ -n "$pid" ]; then
  node --no-warnings "$here/mac_chrome_tabs_cdp.mjs" "$port" "$ext_id" || ok=0
  # The test quit Veyra while four tabs were loading: it must end by itself.
  i=0
  while kill -0 "$pid" 2>/dev/null && [ $i -lt 300 ]; do sleep 0.1; i=$((i + 1)); done
  if kill -0 "$pid" 2>/dev/null; then
    echo "FAIL  Veyra quits while tabs load (still running after 30 s)"; ok=0; stop
  else
    echo "PASS  Veyra quits while tabs load"
  fi
  crashes=$(ls "$run/main/profile/Crashpad/pending" 2>/dev/null | grep -c . || true)
  if [ "${crashes:-0}" -gt 0 ]; then echo "FAIL  no crash report ($crashes pending)"; ok=0; else echo "PASS  no crash report"; fi
else
  echo "FAIL  Veyra did not start"; ok=0
fi

# 2. Memory of 10 tabs: Chrome-style (own windows) against Alloy-style tabs.
for style in chrome alloy; do
  if [ "$style" = alloy ]; then start "mem-$style"; else start "mem-$style" --veyra-chrome-tabs; fi
  if [ -z "$pid" ]; then echo "FAIL  Veyra did not start ($style)"; ok=0; continue; fi
  node --no-warnings "$here/mac_chrome_tabs_cdp.mjs" "$port" "$ext_id" memory > "$run/mem-$style.log" 2>&1 &
  node_pid=$!
  i=0
  while ! grep -q MEMORY_READY "$run/mem-$style.log" 2>/dev/null && [ $i -lt 600 ]; do sleep 0.1; i=$((i + 1)); done
  mb=$(rss_mb "$pid")
  procs=$(ps -A -o pid=,ppid= | awk -v root="$pid" '{ pp[$1] = $2 } END { n = 0; for (p in pp) { q = p; while (q != "" && q != 0 && q != 1) { if (q == root) { n++; break } q = pp[q] } } print n }')
  echo "INFO  memory, 10 tabs, $style style: $mb MB in $procs processes ($(grep TABS "$run/mem-$style.log"))"
  eval "mem_$style=$mb"
  wait "$node_pid" 2>/dev/null
  stop
done
if [ "${mem_chrome:-0}" -gt 0 ] && [ "${mem_alloy:-0}" -gt 0 ]; then
  # Own windows cost a little (a Views widget and a compositor per tab); a big jump means something leaks.
  if [ "$mem_chrome" -le $((mem_alloy * 13 / 10 + 100)) ]; then
    echo "PASS  memory of 10 Chrome-style tabs ($mem_chrome MB) close to Alloy-style ($mem_alloy MB)"
  else
    echo "FAIL  memory of 10 Chrome-style tabs ($mem_chrome MB) far above Alloy-style ($mem_alloy MB)"; ok=0
  fi
fi

rm -rf "$run"
if [ $ok -eq 1 ]; then echo "Chrome-style tabs end-to-end check (macOS): PASS"; exit 0; fi
echo "Chrome-style tabs end-to-end check (macOS): FAIL"; exit 1
