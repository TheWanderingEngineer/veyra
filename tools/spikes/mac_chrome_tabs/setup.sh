#!/bin/bash
# Builds the ADR-0002 macOS spike (spike_mac.mm) against Veyra's pinned CEF
# binary distribution, as a modified cefsimple target. Run on the Mac:
#   bash setup.sh [<dir>]   (default ~/veyra-chrometabs-spike)
# Output: <dir>/build/tests/cefsimple/Release/cefsimple.app
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
S="${1:-$HOME/veyra-chrometabs-spike}"
DIST="$(ls -d "$HOME"/veyra/third_party/cef/cef_binary_*_macosarm64 | head -1)"
eval "$(/opt/homebrew/bin/brew shellenv)"
mkdir -p "$S"
if [ ! -d "$S/cef" ]; then
  rsync -a --exclude Debug --exclude tests/cefclient --exclude tests/ceftests \
    --exclude tests/cefsimple_capi "$DIST/" "$S/cef/"
  perl -0pi -e 's/set\(CEFSIMPLE_SRCS\n.*?\)\n/set(CEFSIMPLE_SRCS\n  )\n/s; s/  cefsimple_mac.mm\n  simple_handler_mac.mm\n/  spike_mac.mm\n/' \
    "$S/cef/tests/cefsimple/CMakeLists.txt"
  perl -ni -e 'print unless /add_subdirectory\(tests\/(cefclient|ceftests|cefsimple_capi)\)/' "$S/cef/CMakeLists.txt"
fi
cp "$HERE/spike_mac.mm" "$S/cef/tests/cefsimple/spike_mac.mm"
cd "$S/cef"
[ -f "$S/build/build.ninja" ] || cmake -G Ninja -DPROJECT_ARCH=arm64 -DCMAKE_BUILD_TYPE=Release -B "$S/build" .
ninja -C "$S/build" cefsimple
