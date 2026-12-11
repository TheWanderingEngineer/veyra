#!/bin/sh
# macOS: the Agent Connector's Veyra-feature tools end to end (tests/agent/agent_tools_cdp.mjs, as
# agent_tools_e2e.ps1 on Windows): the connector is turned on from the sidebar, then an MCP client over HTTP calls
# every tool group and checks results, side effects, approval cards and that secrets never show.
# Covers: AGT-030, AGT-031, AGT-032, AGT-033, AGT-034
#
# One fresh profile under /tmp (--use-mock-keychain --veyra-test-file-keystore: nothing touches the login keychain),
# the test-only CDP port; input is bridge commands and MCP calls, never OS input.
#
#   tests/agent/agent_tools_e2e_mac.sh [path/to/Veyra.app] [throwaway-sync-server-url]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
server=${2:-}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }

run=$(mktemp -d /tmp/veyra-agenttools-XXXXXX)
profile="$run/profile"
mkdir -p "$profile"
free_port() { node -e 'const s = require("net").createServer(); s.listen(0, "127.0.0.1", () => { console.log(s.address().port); s.close(); })'; }
port=$(free_port)
echo "Profile: $profile (CDP port $port)"
start=""
[ -n "$server" ] && start="--veyra-start-url=veyra://settings/"
open -n "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
  "--veyra-test-remote-debugging-port=$port" --veyra-shields-no-update --disable-backgrounding-occluded-windows $start
pid=""
i=0
while [ $i -lt 600 ]; do
  pid=$(pgrep -f -- "MacOS/Veyra --veyra-user-data-dir=$profile" | head -1)
  [ -n "$pid" ] && break
  sleep 0.1; i=$((i + 1))
done
[ -n "$pid" ] || { echo "FAIL  Veyra did not start"; exit 1; }
if [ -n "$server" ]; then
  node --no-warnings "$here/agent_tools_cdp.mjs" "$port" mac "$server"
else
  node --no-warnings "$here/agent_tools_cdp.mjs" "$port" mac
fi
code=$?
if kill -0 "$pid" 2>/dev/null; then
  kill "$pid" 2>/dev/null
  i=0
  while kill -0 "$pid" 2>/dev/null && [ $i -lt 150 ]; do sleep 0.1; i=$((i + 1)); done
  kill -0 "$pid" 2>/dev/null && kill -9 "$pid"
fi
rm -rf "$run"
if [ $code -eq 0 ]; then echo "Agent tools end-to-end check: PASS"; else echo "Agent tools end-to-end check: FAIL"; fi
exit $code
