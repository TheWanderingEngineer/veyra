Veyra Vault data (used by the veyra-sync container, 0.3.0 and newer, mounted as /vault).

Everything here is encrypted on the owner's devices before it arrives: vault.db holds the tree and
encrypted names, content/ holds the encrypted files (immutable, named by ID), uploads/ unfinished uploads,
backups/ daily snapshots of vault.db (the content files are NOT copied anywhere: this disk is their only copy).
Do not edit, rename or delete anything here by hand. Owner 65532:65532, mode 700.
Status: docker exec veyra-sync veyra-sync admin vault stats
Overview: /opt/veyra/README.md and /mnt/data/veyra/README.md
