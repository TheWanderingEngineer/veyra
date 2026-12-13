# certdata bridge

Certificate safety data from the update feed (PRIV-004, R9 in `docs/NETWORK_ENDPOINTS.md`, design and evidence:
`docs/adr/0016-certificate-data-via-own-feed.md`). One process-wide fetcher (`app/features/certdata/`) serves every
profile; each profile's `certdata` feature answers the status command. Read-only: the fetcher follows the update
settings (Settings → Updates: "Update server", "Check for updates automatically"), it has no settings of its own.

| Command | Args | Reply | Callers |
|---|---|---|---|
| `certdata.status` | `{}` | `CertDataStatus` | `veyra://settings` only (no UI yet; used by `tests/update/certdata_cdp.mjs`) |

No events.

```ts
type CertDataStatus = {
  enabled: boolean;      // an update server is set and automatic checks are on
  checking: boolean;     // a check is running
  lastCheck: number;     // ms since 1970 of the last finished check, 0 = none yet
  lastError: string;     // first error of the last check ('' = none)
  components: {
    id: string;          // Chromium component ID
    name: string;        // 'CRLSet' | 'PKI Metadata'
    dir: string;         // folder under the user data root: 'CertificateRevocation' | 'PKIMetadata'
    installed: string;   // newest valid version on disk ('' = none); Chromium uses it from the next start
    active: string;      // version Chromium loaded at this start ('0.0.0.0' = none, '' = components off)
    offered: string;     // version the feed's index offers ('' = not checked / not listed)
    state: '' | 'current' | 'installed' | 'failed';  // result of the last check for this component
    error: string;       // why it failed, e.g. "not signed by the component's key (bad signature)"
  }[];
};
```

Feed format (`<feed>/certdata/index.json`, ≤ 64 KB; written by `server/veyra-feed/certdata/fetch-certdata.mjs`):

```json
{ "format": 1, "generated": "2026-12-13T19:26:53.553Z",
  "components": [ { "id": "hfnkpimlhhgieaddgfemjhofmfblmnib", "version": "10990",
                    "file": "hfnkpimlhhgieaddgfemjhofmfblmnib_10990.crx3", "size": 38598,
                    "sha256": "6407c243…" } ] }
```

`file` is a plain file name in the same folder. Unknown keys and unknown component IDs are ignored; a duplicate ID,
a bad version, name, size (1 byte .. 4 MB CRLSet / 8 MB PKI Metadata) or hash fails the check.
