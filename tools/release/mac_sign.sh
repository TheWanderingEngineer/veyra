#!/bin/bash
# Signs a Veyra.app with Veyra's own stable self-signed code signing identity (UPD-003, KNOWN_GAPS #16).
# Runs ON THE MAC; mac_release.sh calls it on the staged bundle, after the last file in the bundle changed.
#
# Why: the linker gives every build an ad-hoc signature whose designated requirement is the code hash
# (cdhash), so every version looks like a different app to the Keychain: after the hand install of 0.2.3 macOS
# refused Veyra its own Keychain items (sync keys), and Veyra signed the owner out of sync. One self-signed
# certificate kept for every release gives each piece the designated requirement
#   identifier "<bundle id>" and certificate root = H"<certificate SHA-1>"
# which every future version satisfies, so items stay readable across updates. This is not a Developer ID:
# Gatekeeper still warns when someone else downloads the .dmg (notarization needs the paid Apple account).
#
# Signing uses rcodesign (apple-codesign 0.29.0, built from crates.io with `cargo install --locked`), which signs
# from the PEM files directly. Apple's codesign only accepts a certificate the login keychain trusts, and
# trusting one asks for the owner's password: rcodesign never touches any keychain, so signing never shows a
# dialog. Everything lives in ~/veyra-signing (mode 700): key.pem + cert.pem (made once by
# tools/release/mac_signing_setup.sh) and tools/bin/rcodesign. Keep that folder: a new certificate means one
# more Keychain question on the owner's Mac after the next update, nothing worse.
#
#   mac_sign.sh <path/to/Veyra.app>
set -euo pipefail

APP=${1:?usage: mac_sign.sh <Veyra.app>}
DIR=$HOME/veyra-signing
RCODESIGN=$DIR/tools/bin/rcodesign
[ -d "$APP/Contents" ] || { echo "not an app bundle: $APP"; exit 2; }
[ -x "$RCODESIGN" ] && [ -f "$DIR/key.pem" ] && [ -f "$DIR/cert.pem" ] || {
  echo "no signing setup in $DIR: run tools/release/mac_signing_setup.sh once"; exit 1; }

# Signs the app and every nested framework, helper app and executable (inside out).
"$RCODESIGN" sign --pem-file "$DIR/key.pem" --pem-file "$DIR/cert.pem" "$APP" > "$APP.sign.log" 2>&1 || {
  tail -20 "$APP.sign.log"; echo "signing failed"; exit 1; }
rm -f "$APP.sign.log"

# Apple's own check. (Not --strict: CEF's framework carries self-referencing links that --strict rejects in
# every build, signed or not.)
codesign --verify --deep "$APP"
fingerprint=$(openssl x509 -in "$DIR/cert.pem" -noout -fingerprint -sha1 | sed 's/.*=//; s/://g' | tr 'A-F' 'a-f')
for piece in "$APP" "$APP/Contents/MacOS/veyra-updater" "$APP/Contents/MacOS/veyra-vpn" "$APP"/Contents/Frameworks/*.app; do
  codesign -d -r- "$piece" 2>&1 | grep -q "certificate root = H\"$fingerprint\"" || {
    echo "unexpected designated requirement: $piece"; exit 1; }
done
echo "SIGNED=$fingerprint"
