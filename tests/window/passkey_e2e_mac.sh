#!/bin/sh
# macOS check that a website's passkey request (WebAuthn get, as Google sign-in does after the email step) does
# not end Veyra. 0.2.9 had no privacy usage texts in Info.plist: Chromium's "use your phone" passkey option
# touches Bluetooth and macOS terminates an app without NSBluetoothAlwaysUsageDescription.
#
# Starts a static server on 127.0.0.1 (localhost is a secure context) and Veyra.app on a fresh /tmp profile with
# --use-mock-keychain --veyra-test-file-keystore, asks for a passkey over the test-only CDP port, waits, and checks
# the browser process is still alive. macOS may show its Bluetooth question for the test app; the run ends (and
# closes it) after about 15 s. Also checks the built Info.plist has every usage text. Exit code 0 = pass.
#
#   tests/window/passkey_e2e_mac.sh [path/to/Veyra.app]
set -u
PATH="/opt/homebrew/bin:/usr/local/bin:$PATH"
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }
fail=0

for key in NSBluetoothAlwaysUsageDescription NSBluetoothPeripheralUsageDescription NSCameraUsageDescription \
  NSMicrophoneUsageDescription NSLocationUsageDescription NSLocationWhenInUseUsageDescription NSAudioCaptureUsageDescription; do
  if /usr/libexec/PlistBuddy -c "Print :$key" "$app/Contents/Info.plist" >/dev/null 2>&1; then
    echo "PASS  Info.plist has $key"
  else
    echo "FAIL  Info.plist has $key"; fail=1
  fi
done

run=$(mktemp -d /tmp/veyra-passkey-XXXXXX)
profile="$run/profile"
mkdir -p "$profile"
port=$(node -e "const s=require('net').createServer().listen(0,'127.0.0.1',()=>{console.log(s.address().port);s.close()})")
cdp=$(node -e "const s=require('net').createServer().listen(0,'127.0.0.1',()=>{console.log(s.address().port);s.close()})")
node -e "
const http=require('http'),fs=require('fs');
http.createServer((q,r)=>{r.setHeader('content-type','text/html');r.end(fs.readFileSync('$here/fixtures/passkey.html'))}).listen($port,'127.0.0.1');
" &
server=$!

open -n "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
  "--veyra-test-remote-debugging-port=$cdp" --veyra-shields-no-update --mute-audio "http://localhost:$port/"
pid=""
i=0
while [ $i -lt 300 ]; do
  pid=$(pgrep -f -- "--veyra-user-data-dir=$profile" | grep -v Helper | head -1)
  [ -n "$pid" ] && break
  sleep 0.1; i=$((i + 1))
done
browser=$(pgrep -f -- "MacOS/Veyra .*--veyra-user-data-dir=$profile" | head -1)

node --no-warnings - "$cdp" "$port" <<'JS'
const [cdp, port] = process.argv.slice(2);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let t;
for (let i = 0; i < 100 && !t; i++) {
  try {
    const list = await (await fetch(`http://127.0.0.1:${cdp}/json/list`)).json();
    t = list.find((x) => x.type === 'page' && x.url.startsWith(`http://localhost:${port}`));
  } catch {}
  if (!t) await sleep(300);
}
if (!t) { console.log('FAIL  test page did not open'); process.exit(1); }
const ws = new WebSocket(t.webSocketDebuggerUrl);
await new Promise((res, rej) => ((ws.onopen = res), (ws.onerror = rej)));
ws.send(JSON.stringify({ id: 1, method: 'Runtime.evaluate', params: { expression: 'ask(); 1', userGesture: true } }));
await sleep(1000);
console.log('INFO  passkey request sent');
process.exit(0);
JS
[ $? -eq 0 ] || fail=1

sleep 12
if [ -z "$browser" ]; then
  echo "FAIL  Veyra started"; fail=1
elif kill -0 "$browser" 2>/dev/null; then
  echo "PASS  Veyra is still running 12 s after the passkey request"
else
  echo "FAIL  Veyra is still running 12 s after the passkey request (it was ended)"; fail=1
fi

[ -n "$browser" ] && kill "$browser" 2>/dev/null
pkill -f -- "--veyra-user-data-dir=$profile" 2>/dev/null
kill $server 2>/dev/null
[ $fail -eq 0 ] && echo "RESULT: PASS" || echo "RESULT: FAIL"
exit $fail
