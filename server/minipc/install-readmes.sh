#!/bin/sh
# Installs the Veyra READMEs and the reserved Vault/Stash folders on the mini PC.
# Run from the repository root on the Veyra PC (Git Bash), or anywhere with ssh/scp:
#   sh server/minipc/install-readmes.sh [root@192.168.100.98]
# Safe to run again: it only writes README files and creates missing folders; it never deletes anything.
set -eu
HOST="${1:-root@192.168.100.98}"
DIR="$(cd "$(dirname "$0")" && pwd)"
ssh "$HOST" 'mkdir -p /opt/veyra /mnt/data/veyra/vault /mnt/data/veyra/stash'
scp "$DIR/opt-veyra-README.md"  "$HOST:/opt/veyra/README.md"
scp "$DIR/data-veyra-README.md" "$HOST:/mnt/data/veyra/README.md"
scp "$DIR/vault-README.txt"     "$HOST:/mnt/data/veyra/vault/README.txt"
scp "$DIR/stash-README.txt"     "$HOST:/mnt/data/veyra/stash/README.txt"
ssh "$HOST" 'chmod 644 /opt/veyra/README.md /mnt/data/veyra/README.md /mnt/data/veyra/vault/README.txt /mnt/data/veyra/stash/README.txt && ls -l /opt/veyra/README.md /mnt/data/veyra/README.md /mnt/data/veyra/vault/README.txt /mnt/data/veyra/stash/README.txt'
