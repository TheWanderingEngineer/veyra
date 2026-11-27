#!/bin/sh
# Fetches (or renews) the Tailscale HTTPS certificate for the mini PC and hands it to veyra-sync, which
# reloads it without a restart (ADR-0003 decision D1). Run on the mini PC as root:
#   sh /opt/veyra/sync/tls-renew.sh
# Needs "HTTPS Certificates" enabled for the tailnet in the Tailscale admin console (DNS page). Note: the
# host name then appears in public Certificate Transparency logs. Certificates last 90 days: run this
# monthly (by hand, or from a cron entry you add yourself).
# The first run switches the server from HTTP to HTTPS: restart it once (docker compose restart) and
# change the server URL in Veyra to https://<name>:8788.
# NOT YET RUN: HTTPS certificates were disabled in the tailnet when this was written (2026-11-26).
set -eu
NAME="${1:-thelostminipc.tail139b43.ts.net}"
DIR=/mnt/data/veyra/sync/tls
mkdir -p "$DIR"
docker exec tailscale tailscale cert --cert-file /tmp/veyra-sync.crt --key-file /tmp/veyra-sync.key "$NAME"
docker cp tailscale:/tmp/veyra-sync.crt "$DIR/cert.pem.new"
docker cp tailscale:/tmp/veyra-sync.key "$DIR/key.pem.new"
docker exec tailscale rm -f /tmp/veyra-sync.crt /tmp/veyra-sync.key
chown 65532:65532 "$DIR" "$DIR/cert.pem.new" "$DIR/key.pem.new"
chmod 600 "$DIR/key.pem.new"
mv "$DIR/key.pem.new" "$DIR/key.pem"
mv "$DIR/cert.pem.new" "$DIR/cert.pem"
echo "certificate for $NAME installed in $DIR"
