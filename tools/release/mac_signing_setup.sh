#!/bin/bash
# One-time setup ON THE MAC for tools/release/mac_sign.sh (done 2026-11-29; run again only if ~/veyra-signing
# was lost). Makes Veyra's self-signed code signing certificate and builds rcodesign. Touches no keychain, needs
# no sudo and shows no dialog. Re-running keeps an existing certificate (a new one would cost the owner one more
# Keychain question after the next update).
#
#   mac_signing_setup.sh
set -euo pipefail
umask 077
DIR=$HOME/veyra-signing
mkdir -p "$DIR"
cd "$DIR"

if [ ! -f key.pem ] || [ ! -f cert.pem ]; then
  cat > cert.cnf <<'EOF'
[req]
distinguished_name=dn
x509_extensions=ext
prompt=no
[dn]
CN=Veyra Self-Signed Code Signing
O=Veyra (personal)
[ext]
basicConstraints=critical,CA:false
keyUsage=critical,digitalSignature
extendedKeyUsage=critical,codeSigning
subjectKeyIdentifier=hash
EOF
  /usr/bin/openssl req -x509 -newkey rsa:3072 -sha256 -days 3650 -nodes \
    -keyout key.pem -out cert.pem -config cert.cnf 2>/dev/null
  echo "made a new certificate"
fi

if [ ! -x tools/bin/rcodesign ]; then
  export PATH=/opt/homebrew/opt/rustup/bin:$HOME/.cargo/bin:$PATH
  CARGO_TARGET_DIR=/tmp/rcodesign-build nice -n 15 \
    cargo install --locked apple-codesign --version 0.29.0 --root "$DIR/tools" --bin rcodesign -j2
  rm -rf /tmp/rcodesign-build
fi

"$DIR/tools/bin/rcodesign" --version
/usr/bin/openssl x509 -in cert.pem -noout -subject -enddate -fingerprint -sha1
