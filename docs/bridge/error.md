# error page bridge (`veyra://error/`, UI-040)

The themed page for failed main-frame loads and crashed tabs. It is not a feature: the window code
(`app/core/veyra_window_errors.cc`, `app/core/error_pages.h`) shows it and handles its one command.

| Command | Args | Reply | Callers |
|---|---|---|---|
| `nav.reload` | `{}` | `{ok: true}` | `veyra://error` only (acts on its own tab) |
| `settings.getTheme` | `{}` | `{theme}` | every internal page (see settings.md) |

No events.

`nav.reload` from the error page means **Retry**: the browser loads the failed URL again by replacing the
error page's history entry (`location.replace(<failed URL>)`); for a crashed page it goes back to the crashed
entry, which reloads in a new renderer. The sidebar's Reload, F5 and Ctrl+R on an error page take the same
path (the reload of the `veyra://error` entry is cancelled and turned into Retry).

## Page URL

`veyra://error/?kind=<kind>&code=<int>&name=<ERR_NAME>&url=<failed URL>&n=<nonce>`

- `kind`: `offline` | `dns` | `connection` | `timeout` | `ssl` | `generic` | `crashed`
- `code`: the net error (negative) or, for `crashed`, the renderer's exit code
- `name`: `[A-Z0-9_]{1,64}` (e.g. `ERR_CONNECTION_REFUSED`, `PROCESS_CRASHED`), optional
- `url`: percent-encoded failed URL (http, https or file; any non-`veyra:` URL for `crashed`), ≤ 8192 bytes
- `n`: random hex, makes every error page URL unique

Every value is percent-encoded by the browser and validated again by the page (`ui/src/pages/error/model.ts`);
the page renders all of it as text. Only Veyra navigates to this URL: the window allows exactly one such URL
per failure, once, in that tab, plus back/forward to entries it created. Web content, typed URLs and other
pages are blocked (SEC-006). While a tab shows the page, the sidebar, features and session restore see the
failed URL, not `veyra://error`.
