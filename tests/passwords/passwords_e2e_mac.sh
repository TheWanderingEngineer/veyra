#!/bin/sh
# macOS runner of the password manager end-to-end check (the counterpart of passwords_e2e.ps1).
# Covers: PWD-002, PWD-003
#
# Starts passwords_server.js on 127.0.0.1 (random port; http://localhost:<port> is the second site) and runs
# Veyra.app --veyra-passwords-test=<port> (app/features/passwords/passwords_selftest.cc) on a fresh profile under
# /tmp with --use-mock-keychain --veyra-test-file-keystore: Chromium's OSCrypt and Veyra's keystore stay out of the
# login keychain (test builds keep keystore items as files in <profile>/TestKeystore) and OS re-authentication is
# skipped. Afterwards:
#   - "PWDTEST ..." result lines from <profile>/veyra_debug.log;
#   - passwords.db (and its -wal) must not contain the test passwords in the clear;
#   - the vault key item exists in <profile>/TestKeystore;
#   - Chromium's "Login Data" has no saved login (sqlite3).
# A Veyra window appears for a few minutes. Exit code 0 = pass.
#
#   tests/passwords/passwords_e2e_mac.sh [path/to/Veyra.app] [--keep]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
keep=${2:-}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }
command -v node >/dev/null || { echo "node not found (brew install node)"; exit 2; }

run=$(mktemp -d /tmp/veyra-passwords-XXXXXX)
profile="$run/profile"
mkdir -p "$profile"
echo "Work folder: $run"

node "$here/passwords_server.js" "$run/server.log" "$run/port.txt" &
server=$!
i=0
while [ ! -s "$run/port.txt" ] && [ $i -lt 100 ]; do sleep 0.1; i=$((i + 1)); done
[ -s "$run/port.txt" ] || { echo "fixture server did not start"; kill $server; exit 1; }
port=$(tr -d '[:space:]' < "$run/port.txt")
echo "Fixture server: http://127.0.0.1:$port (second site http://localhost:$port)"

open -n "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
  "--veyra-passwords-test=$port" --veyra-shields-no-update --disable-backgrounding-occluded-windows
# Wait for the browser (only the process with this run's profile) to quit by itself.
pid=""
i=0
while [ $i -lt 1200 ]; do
  pid=$(pgrep -f -- "--veyra-user-data-dir=$profile" | head -1)
  [ -n "$pid" ] && break
  sleep 0.1; i=$((i + 1))
done
i=0
while [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null && [ $i -lt 480 ]; do sleep 1; i=$((i + 1)); done
if [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null; then
  echo "timed out; stopping the launched browser"
  kill "$pid"
  sleep 3
fi

ok=1
log="$profile/veyra_debug.log"
if [ -f "$log" ]; then
  grep -o 'PWDTEST .*' "$log"
  grep -q 'PWDTEST RESULT PASS' "$log" || ok=0
else
  echo "FAIL  no log at $log"; ok=0
fi
echo "$(grep -cE 'PWDTEST [^R][^ ]* PASS' "$log" 2>/dev/null) checks passed, $(grep -cE 'PWDTEST [^ ]+ FAIL' "$log" 2>/dev/null) failed"

for f in passwords.db passwords.db-wal; do
  p="$profile/Default/Veyra/$f"
  [ -f "$p" ] || continue
  if grep -a -q -e 'S3cret-Pass!x' -e 'N3w-Pass!word9' -e 'Dana-Pass!42' -e 'Blank-Pass!44' "$p"; then
    echo "FAIL  $f holds a password in the clear"; ok=0
  else
    echo "PASS  $f: no plaintext password ($(wc -c < "$p" | tr -d ' ') bytes)"
  fi
done
key="$profile/TestKeystore/item-passwords.vault.Default.bin"
if [ -s "$key" ]; then echo "PASS  vault key in the (test) keystore"; else echo "FAIL  no keystore item at $key"; ok=0; fi

ld="$profile/Default/Login Data"
if [ -f "$ld" ]; then
  cp "$ld" "$run/login.copy"
  rows=$(sqlite3 "$run/login.copy" 'select count(*) from logins' 2>&1)
  echo "Chromium 'Login Data' saved logins: $rows"
  case "$rows" in ''|*[!0-9]*) ;; 0) ;; *) echo "FAIL  Chromium saved a login"; ok=0 ;; esac
fi
[ -f "$run/server.log" ] && echo "Fixture hosts requested: $(sed -n 's/.*"host":"\([^"]*\)".*/\1/p' "$run/server.log" | sort -u | tr '\n' ' ')"

touch "$run/port.txt.stop"
sleep 1
kill $server 2>/dev/null
if [ $ok -eq 1 ]; then echo "Password manager end-to-end check: PASS"; else echo "Password manager end-to-end check: FAIL"; fi
[ "$keep" = "--keep" ] || [ $ok -eq 0 ] || rm -rf "$run"
[ $ok -eq 1 ]
