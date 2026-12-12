#!/bin/bash
# The Mac half of a release (UPD-003, UPD-009; docs/RELEASE.md "macOS"). Runs ON THE MAC, started over ssh by
# tools/release/ship.ps1 (the signing key never comes here: this script only builds and packages):
#   1. updates the release clone ~/veyra-release (build outputs ~/VeyraBuilds.noindex/veyra-release-out, kept out
#      of Spotlight and Launchpad) from a git bundle of the release commit;
#   2. builds the UI and the mac-arm64-release preset, runs the unit tests, checks the build has no update test
#      hooks and embeds the update public key;
#   3. signs Veyra.app with Veyra's stable self-signed identity (tools/release/mac_sign.sh) and packages it
#      (+ THIRD_PARTY_NOTICES.md in Contents/Resources) as
#      <out>/veyra-<version>-macos-arm64.zip with veyra_release_tool (links and execute bits kept);
#   4. makes the disk image for first installs: <dmg dir>/Veyra-<version>-macOS.dmg (on the Desktop: older
#      Veyra-*-macOS.dmg there are removed).
# It never touches /Applications/Veyra.app or the owner's profile; installed copies update themselves.
# Last lines: PACKAGE=<zip> SHA256=<hex> BINARY=<main executable> DMG=<dmg>. Exit code 0 = ready.
#
#   mac_release.sh --bundle=/tmp/veyra-release.bundle --commit=<sha> --version=X.Y.Z --out=<dir>
#                  [--dmg-dir=$HOME/Desktop] [--clone=$HOME/veyra-release] [--jobs=8]
set -euo pipefail

arg() { local n=$1; shift; for a in "$@"; do case "$a" in --$n=*) echo "${a#--$n=}"; return;; esac; done; }
BUNDLE=$(arg bundle "$@")
COMMIT=$(arg commit "$@")
VERSION=$(arg version "$@")
OUT=$(arg out "$@")
DMG_DIR=$(arg dmg-dir "$@"); DMG_DIR=${DMG_DIR:-$HOME/Desktop}
CLONE=$(arg clone "$@"); CLONE=${CLONE:-$HOME/veyra-release}
JOBS=$(arg jobs "$@"); JOBS=${JOBS:-8}
[ -n "$BUNDLE" ] && [ -n "$COMMIT" ] && [ -n "$OUT" ] || { echo "usage: see the header of $0"; exit 2; }
[[ "$VERSION" =~ ^(0|[1-9][0-9]{0,4})\.(0|[1-9][0-9]{0,4})\.(0|[1-9][0-9]{0,4})$ ]] || { echo "bad version '$VERSION'"; exit 2; }
case "$CLONE" in "$HOME"/veyra*) ;; *) echo "the clone must be ~/veyra*"; exit 2;; esac

eval "$(/opt/homebrew/bin/brew shellenv)"
export PATH=/opt/homebrew/opt/rustup/bin:$HOME/.cargo/bin:$PATH
step() { echo "== mac: $*"; }

# 1. Sources.
step "sources ($COMMIT)"
name=$(basename "$CLONE")
if [ ! -d "$CLONE/.git" ]; then
  git clone -q "$BUNDLE" "$CLONE"
  mkdir -p "$HOME/VeyraBuilds.noindex/$name-out"
  ln -s "$HOME/VeyraBuilds.noindex/$name-out" "$CLONE/out"
fi
if [ ! -d "$CLONE/third_party/cef" ] && [ -d "$HOME/veyra/third_party/cef" ]; then
  mkdir -p "$CLONE/third_party"
  cp -cR "$HOME/veyra/third_party/cef" "$CLONE/third_party/cef"  # APFS clone of the pinned CEF (checked again by CMake).
fi
cd "$CLONE"
git fetch -q -f "$BUNDLE" "+HEAD:refs/heads/release-incoming"
git checkout -q -f --detach "$COMMIT"
grep -q "project(veyra VERSION $VERSION " CMakeLists.txt || { echo "CMakeLists.txt is not version $VERSION"; exit 1; }

# 2. Build and test.
step "UI"
(cd ui && npm ci --no-audit --no-fund >/dev/null && npm run build >/dev/null)
step "build mac-arm64-release"
cmake --preset mac-arm64-release >/dev/null
cmake --build --preset mac-arm64-release -j"$JOBS" > "$OUT.build.log" 2>&1 || { tail -40 "$OUT.build.log"; echo "build failed"; exit 1; }
step "unit tests"
ctest --test-dir out/mac-arm64-release --output-on-failure | tail -5
BUILD=out/mac-arm64-release/app/Release
TOOL="$BUILD/veyra_release_tool"
info=$("$TOOL" build-info)
echo "$info"
grep -q "version=$VERSION" <<<"$info" || { echo "build is not $VERSION"; exit 1; }
grep -q 'test_hooks=0' <<<"$info" || { echo "release build has update test hooks"; exit 1; }
if grep -q 'embedded_keys=0' <<<"$info"; then echo "release build has no update public key"; exit 1; fi
[ -x "$BUILD/Veyra.app/Contents/MacOS/veyra-updater" ] || { echo "Veyra.app lacks the updater helper"; exit 1; }
[ -x "$BUILD/Veyra.app/Contents/MacOS/veyra-vpn" ] || { echo "Veyra.app lacks the VPN engine"; exit 1; }

# 3. Package.
step "package"
rm -rf "$OUT"; mkdir -p "$OUT/stage/$VERSION"
ditto "$BUILD/Veyra.app" "$OUT/stage/$VERSION/Veyra.app"
rm -f "$OUT/stage/$VERSION/Veyra.app/Contents/MacOS/veyra-version-override" \
      "$OUT/stage/$VERSION/Veyra.app/Contents/MacOS/veyra-test-crash-at-start"
cp THIRD_PARTY_NOTICES.md "$OUT/stage/$VERSION/Veyra.app/Contents/Resources/THIRD_PARTY_NOTICES.md"
# The stable self-signed signature (after the last change to the bundle): the Keychain keeps trusting Veyra
# across updates (KNOWN_GAPS #16).
step "sign"
bash tools/release/mac_sign.sh "$OUT/stage/$VERSION/Veyra.app"
ZIP="$OUT/veyra-$VERSION-macos-arm64.zip"
"$TOOL" package --dir="$OUT/stage/$VERSION" --out="$ZIP"
SHA=$("$TOOL" hash --file="$ZIP")

# 4. Disk image (first installs, giving Veyra to someone).
step "disk image"
mkdir -p "$DMG_DIR"
dmgsrc="$OUT/dmg"
mkdir -p "$dmgsrc"
mv "$OUT/stage/$VERSION/Veyra.app" "$dmgsrc/Veyra.app"
ln -s /Applications "$dmgsrc/Applications"
DMG="$DMG_DIR/Veyra-$VERSION-macOS.dmg"
rm -f "$DMG"
hdiutil create -quiet -volname "Veyra $VERSION" -srcfolder "$dmgsrc" -format UDZO "$DMG"
if [ "$DMG_DIR" = "$HOME/Desktop" ]; then
  for old in "$HOME"/Desktop/Veyra-*-macOS.dmg; do
    if [ "$old" != "$DMG" ]; then rm -f "$old"; fi
  done
fi
rm -rf "$OUT/stage" "$dmgsrc"

echo "PACKAGE=$ZIP"
echo "SHA256=$SHA"
echo "BINARY=$CLONE/$BUILD/Veyra.app/Contents/MacOS/Veyra"
echo "DMG=$DMG"
