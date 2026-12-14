#!/bin/bash
# Lead build on the Mac: mac-arm64-dev of main in ~/veyra, then ctest. First: git bundle create <b> main; scp <b> mac:/tmp/main035.bundle;
# scp this file to the Mac and run it there (bash ~/veyra-main-build.sh). Waits for the shared Mac build lock.
eval "$(/opt/homebrew/bin/brew shellenv)"; export PATH=/opt/homebrew/opt/rustup/bin:$HOME/.cargo/bin:$PATH
cd ~/veyra || exit 1
git fetch -q -f /tmp/main035.bundle main:incoming && git checkout -q -f --detach incoming || exit 1
git log --oneline -1
until mkdir /tmp/veyra-mac-build.lock 2>/dev/null; do
  age=$(( $(date +%s) - $(stat -f %m /tmp/veyra-mac-build.lock 2>/dev/null || date +%s) ))
  [ $age -gt 5400 ] && { echo "stale lock ($age s)"; rmdir /tmp/veyra-mac-build.lock; continue; }
  sleep 60
done
trap "rmdir /tmp/veyra-mac-build.lock" EXIT
(cd ui && npm ci --silent && npm run build >/dev/null) || { echo UI_FAILED; exit 1; }
[ -f out/mac-arm64-dev/build.ninja ] || cmake --preset mac-arm64-dev >/dev/null || exit 1
cmake --build --preset mac-arm64-dev -j8 > /tmp/main37-build.log 2>&1; rc=$?
grep -E "error:|FAILED" /tmp/main37-build.log | head -20
tail -3 /tmp/main37-build.log
echo "BUILD_RC=$rc"
[ $rc = 0 ] && (ctest --test-dir out/mac-arm64-dev 2>&1 | tail -4)
