# ADR-0016: Dangerous-site warnings from local lists (no Google Safe Browsing)

- **Status:** Proposed (implemented 2026-12-13, round 0.3.7; owner to accept)
- **Date:** 2026-12-13 (created)
- **Deciders:** developer (owner)
- **Related requirements:** SAFE-001, SAFE-002, SAFE-003, DL-007, PRIV-002, PRIV-004, UI-041, SC-4
- **Related ADRs:** supersedes [ADR-0008](0008-safe-browsing-mode.md) (Google Safe Browsing with an own key, never
  decided); [ADR-0005](0005-content-blocking-engine.md) (Shields: the list download code is shared)

## Context

Veyra has no Google Safe Browsing by design: nothing about the pages a user opens may go to Google, not even
hash prefixes (PRIV-004). ADR-0008 left the question open. The owner asked for the protection anyway, built
only from public lists that Veyra downloads and checks on the computer. Constraints: the visited address
never leaves the computer; false alarms must stay rare (a warning on Google Docs or GitHub would teach the
user to click through); a check must cost nothing noticeable on every navigation; the lists must be free to
use and actively maintained.

## Options (lists)

| List | Data | Format | Size (2026-12-13) | Updated | Licence | Verdict |
|---|---|---|---|---|---|---|
| **malware-filter "phishing-filter"** (`phishing-filter.txt`) | OpenPhish, PhishTank, IPThreat | uBO: one host per line + `\|\|host/path^$all` address entries | 1.8 MB, 16 120 hosts + 23 980 addresses | twice a day | filters CC BY-SA 4.0; sources free to use | **chosen** |
| **malware-filter "urlhaus-filter", online version** (`urlhaus-filter-online.txt`) | abuse.ch URLhaus (addresses online now) | same | 21.8 MB (2.8 MB gzip on the wire), 2 200 hosts + 205 500 addresses | twice a day | CC0 + MIT; URLhaus CC0 | **chosen** |
| urlhaus-filter full version | URLhaus incl. offline addresses | same | 23.8 MB | twice a day | same | no: offline addresses add size, no protection |
| `*-domains.txt` variants of both | same | hosts only | 0.4 MB / 0.3 MB | twice a day | same | no: they leave out every address on popular hosts (Google Docs forms, GitHub raw files, OneDrive links), which is where much phishing and most URLhaus malware lives |
| uBlock Origin "Badware risks" | uBO team, curated | full uBO syntax (`$doc`, regex, cosmetic) | small | irregular | GPLv3 | no: hand-curated scams/badware rather than live phishing feeds; needs the full uBO engine |
| Google Safe Browsing (ADR-0008) | Google | hash prefixes | n/a | continuous | API terms | no: contacts Google, needs a key |

Both chosen lists come from the same project and the same host (`malware-filter.gitlab.io`, GitLab Pages, no
redirects, ETag / Last-Modified), so Veyra contacts one host. The project already does the most important
false-alarm work: "popular" sites (Tranco, Umbrella and Cloudflare Radar top 1M plus a curated exclusion list)
are never listed as whole hosts, only by exact address.

## Decision

1. **Lists:** the two lists above, fetched with Shields' download code (`app/features/shields/list_download.h`,
   extracted from the Shields updater): direct https from the fixed address, **no redirects**, no cookies or
   stored credentials, HTTP cache off, `If-None-Match` / `If-Modified-Since`, size caps (16 MB / 64 MB), a
   plausibility check (Shields' `LooksLikeFilterList`: not HTML, not binary, at least 100 entries); a failed or
   implausible download keeps the last good copy. Stored in `<user data root>/DangerousSites/` (shared by every
   profile), state in Shields' state-file format. Checks every **12 h** plus up to 30 min of random jitter per
   process, the first no sooner than 5 min after startup (like Shields, so idle captures stay quiet), retry
   after 1 h; only while some loaded profile has the protection on.
2. **Matching** (`app/features/safebrowsing/core/safe_lists.h`, CEF-free): host entries cover the host and its
   subdomains; address entries match exactly that address on exactly that host (the query is optional when
   the entry has none; never a path prefix; case-insensitive; the fragment is ignored). A host entry is
   dropped when it would cover a whole shared host: a public suffix (Public Suffix List with its private
   section: `github.io`, `web.app`, `pages.dev`, ...), Veyra's list of hosting roots, or a big service where
   every subdomain is the service (`google.com` incl. `docs.`/`drive.`/`sites.`, `blogspot.com`, `github.com`,
   `githubusercontent.com`, Microsoft, Apple, Amazon, Dropbox, social networks, ...). On those only address
   entries apply. User subdomains of hosting roots (`someone.github.io`) stay host entries.
3. **What is checked:** every http(s) navigation of a tab (normal and private windows), main frame and
   subframes, each server redirect included, from `VeyraWindow::OnBeforeBrowse` before the request starts: main
   frames through `Feature::InterceptMainFrameNavigation` (the hook HTTPS-only uses; safebrowsing is asked first,
   `InterceptOrder` -100, so a listed http:// site gets this warning, not the https upgrade or
   `veyra://insecure-site/`), subframes through `Feature::OnNavigationStarting` (which can now cancel). A listed main frame is
   cancelled and the tab shows `veyra://dangerous/` (red, UI-041): "Go back (recommended)" as the main action,
   a small "Continue anyway" that remembers the host for the session (in memory; normal and private windows
   apart). A listed **subframe is cancelled quietly**: a full-page warning would blame the site the user opened
   for an embedded frame (often an ad) and "Go back" would leave a site that is on no list.
4. **On by default** (Settings → Privacy and security → Dangerous sites), per profile. SAFE-002's first-run
   choice is not needed: nothing about browsing leaves the computer, only two list downloads a day.

## Validation

| # | Check | Method | Target | Result | Date / platform |
|---|---|---|---|---|---|
| 1 | Check time | `SafeBrowsingLists.LargeListPerformance` (synthetic 230 000 entries) and `RealListsIfAvailable` (both real lists of 2026-12-13) | < 50 µs | 0.54 µs per check (real lists), 0.55 µs (synthetic); parse of both real lists (22.5 MB of text) 191-198 ms on a file thread | 2026-12-13, Mac mini M-series, dev build; Windows 11 (Release with test hooks, PC busy with other builds): 1.40 µs per check, parse 668 ms, 1.89 MB |
| 2 | Memory of the loaded lists | same | < 4 MB | 1.89 MB for both real lists (8 bytes per entry, sorted hashes) | same |
| 3 | What the real lists hold, and big shared sites never flagged | `RealListsIfAvailable` (google.com, docs/drive.google.com, github.com, raw.githubusercontent.com, youtube.com, microsoft.com, outlook.live.com, web.app, pages.dev, wikipedia.org, amazon.com, paypal.com, dropbox.com) | none flagged | none flagged. phishing: 16 110 sites + 23 780 addresses kept, 7 host entries dropped as shared, 32 lines skipped (IPv6, malformed); malware: 2 198 sites + 205 538 addresses, 2 dropped | same |
| 4 | End to end | `tests/safebrowsing/safebrowsing_e2e.ps1` / `_mac.sh` (lists and sites from a loopback server) | all pass | 55 of 55 pass on Mac and Windows (also with HTTPS-only on: the listed http:// site gets this warning) | 2026-12-13 |

## Consequences

- One new runtime endpoint, `malware-filter.gitlab.io` (docs/NETWORK_ENDPOINTS.md R21, allowed in the idle
  privacy test like Shields' list hosts).
- Protection starts with the first successful download (up to ~5 min after the first start of this version);
  until a profile's lists are loaded, nothing is flagged. Startup loads the copies on a file thread (parse
  time above), so the first navigations of a session may run before the lists are in.
- Coverage is what the lists cover: fresh phishing sites appear within hours, not minutes; nothing like
  Google's real-time checks. Downloads that start without a navigation (`<a download>`) are not checked.
- The `phishing-filter` data is CC BY-SA 4.0: Veyra downloads it at run time and does not ship or modify it
  (the settings row names the lists, their sources and licences).
- ADR-0008 is superseded.
