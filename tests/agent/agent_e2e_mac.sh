#!/bin/sh
# macOS version of agent_e2e.ps1: the Veyra Agent Connector end to end with the official MCP TypeScript clients
# (AGT-001..AGT-014). Starts agent_server.mjs (fixture pages on 127.0.0.1) and Veyra.app (test build:
# mac-arm64-dev) on a fresh profile under /tmp (--use-mock-keychain --veyra-test-file-keystore: nothing touches the
# login keychain, the stdio shim gets the same switches) with a test-only CDP port and veyra://settings/ as its
# start page; agent_e2e.mjs drives everything (no OS input). Two Veyra windows for about a minute.
# Needs `npm ci` in tests/agent once (dev-only). Exit code 0 = pass.
#
#   tests/agent/agent_e2e_mac.sh [path/to/Veyra.app] [shots dir]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
shots=${2:-}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }
app="$(cd "$(dirname "$app")" && pwd)/$(basename "$app")"  # Absolute: the driver runs in tests/agent.
[ -d "$here/node_modules/@modelcontextprotocol/sdk" ] || { echo 'Run "npm ci" in tests/agent first'; exit 2; }
node=$(command -v node || echo /opt/homebrew/bin/node)

run=$(mktemp -d /tmp/veyra-agent-XXXXXX)
profile="$run/profile"
mkdir -p "$profile"
cdp=$((20000 + $$ % 15000))
mcp=$((cdp + 7))
"$node" "$here/agent_server.mjs" --port-file "$run/port.txt" > "$run/server.log" 2>&1 &
server=$!
i=0
while [ ! -s "$run/port.txt" ] && [ $i -lt 100 ]; do sleep 0.1; i=$((i + 1)); done
[ -s "$run/port.txt" ] || { echo "fixture server did not start"; kill $server; rm -rf "$run"; exit 1; }
base="http://127.0.0.1:$(cat "$run/port.txt")"

open -n "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
  --veyra-shields-no-update --disable-backgrounding-occluded-windows "--veyra-test-remote-debugging-port=$cdp" \
  --veyra-start-url=veyra://settings/
pid=""
i=0
while [ $i -lt 600 ]; do
  pid=$(pgrep -f -- "MacOS/Veyra --veyra-user-data-dir=$profile" | head -1)
  [ -n "$pid" ] && break
  sleep 0.1; i=$((i + 1))
done
ok=1
if [ -z "$pid" ]; then
  echo "Veyra did not start"; ok=0
else
  (cd "$here" && "$node" --no-warnings "$here/agent_e2e.mjs" "$cdp" "$mcp" "$base" "$profile" "$app/Contents/MacOS/Veyra" "$shots") || ok=0
  kill "$pid" 2>/dev/null
  i=0
  while kill -0 "$pid" 2>/dev/null && [ $i -lt 150 ]; do sleep 0.1; i=$((i + 1)); done
  kill -0 "$pid" 2>/dev/null && kill -9 "$pid"
fi
kill $server 2>/dev/null
rm -rf "$run"
if [ $ok -eq 1 ]; then echo "RESULT PASS"; exit 0; fi
echo "RESULT FAIL"
exit 1
