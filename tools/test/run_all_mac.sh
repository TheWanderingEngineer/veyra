#!/bin/bash
# Lead e2e runner for main on the Mac (mac-arm64-dev in ~/veyra). Copy to the Mac (scp tools/test/run_all_mac.sh mac:veyra-e2e.sh);
# ONLY="a b" runs selected suites. Logs: /tmp/e2e37/. layouts/livebg need the live background fixture in /tmp/newtab37-fixture
# (make it on Windows: node tests/newtab/livebg_fixture.mjs <dir>, then scp; the Mac has no ffmpeg). Opens windows.
eval "$(/opt/homebrew/bin/brew shellenv)"
cd ~/veyra || exit 1
out=/tmp/e2e37; mkdir -p $out
fix=$(dirname "$(find /tmp/newtab37-fixture -maxdepth 2 -name catalog.json | head -1)")
suites="agent agent_tools palette dlrisk layouts livebg widgets passwords clear_data fingerprint privacy readinglist safebrowsing clipguard https_only keeptabs session shields_v2 shields_v3 fedcm sweep linkopen rename tabs3 tabsplus2 tabsplus tools translate certdata update vpn wheel fullscreen lasttab layout mac_input mac_chrome_tabs passkey canvas dashboard kanban mindmap workspace splitview spaces commands menubar gestures taskmanager reauth screenshot import welcome"
for s in $suites; do
  [ -n "$ONLY" ] && ! echo " $ONLY " | grep -q " $s " && continue
  f=$(ls tests/*/${s}_e2e_mac.sh 2>/dev/null | head -1)
  [ -z "$f" ] && { echo "$s: no script"; continue; }
  case $s in layouts|livebg) args="$fix";; update) args="$HOME/veyra/out/mac-arm64-dev/app/Release/Veyra.app";; *) args="";; esac
  bash "$f" $args > $out/$s.log 2>&1; rc=$?
  p=$(grep -cE "^\s*\[?PASS|^ok |PASS " $out/$s.log); fl=$(grep -cE "^\s*\[?FAIL|^not ok |FAIL " $out/$s.log)
  echo "$s: exit $rc pass=$p fail=$fl"
done
