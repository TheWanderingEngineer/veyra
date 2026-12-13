# safebrowsing bridge (SAFE-001..003)

Warnings about phishing and malware sites from lists kept on the computer (ADR-0016,
`app/features/safebrowsing/`). Pref `safebrowsing.enabled` (bool, default true, per profile). The lists are
process-wide (`<user data root>/DangerousSites/`).

| Command | Args | Reply | Callers |
|---|---|---|---|
| `safebrowsing.get` | `{}` | `Status` | sidebar, `veyra://settings` |
| `safebrowsing.set` | `{enabled: boolean}` | `Status` | sidebar, `veyra://settings` |
| `safebrowsing.update` | `{}` | `{ok:true}` (fetches every list now; `safebrowsing.changed` follows) | sidebar, `veyra://settings` |
| `safebrowsing.proceed` | `{}` | `{ok:true}`: the calling tab's own warning page names the address; its host is remembered for the session (normal and private windows apart, memory only) and the address loads in the tab. 400 when the tab is not showing a warning page | `veyra://dangerous` |
| `safebrowsing.leave` | `{}` | `{ok:true}`: the calling tab shows a new tab page ("Go back" when there is no page to go back to) | `veyra://dangerous` |
| `safebrowsing.check` | `{url: string}` | `{listed: boolean, threat: "phishing"\|"malware"\|"", byUrl: boolean, host: string}` (diagnostics, tests) | sidebar |

`Status`:

```ts
{
  enabled: boolean; loaded: boolean; updating: boolean;
  lastCheck: number; lastAttempt: number;      // ms since the epoch, 0 = never
  lists: {
    id: 'phishing' | 'malware'; name: string; threat: 'phishing' | 'malware';
    homepage: string; license: string; sources: string;
    present: boolean; entries: number; updated: number; error: string;
  }[];
}
```

| Event | Data | When |
|---|---|---|
| `safebrowsing.changed` | `Status` | the setting changed, a list was loaded or updated, an update started or ended |

The warning page `veyra://dangerous/?url=<enc>&threat=<phishing|malware>&match=<host|url>` is opened by the
browser only (internal pages are never reachable from web content, SEC-006). It reads its address as text,
calls nothing but the two commands above and subscribes to no events.

Test builds: `--veyra-safebrowsing-lists-test=<base url>`: lists from `<base url>phishing.txt` and
`<base url>malware.txt` (plain http allowed), lists of any size accepted, no automatic checks
(`tests/safebrowsing/`).
