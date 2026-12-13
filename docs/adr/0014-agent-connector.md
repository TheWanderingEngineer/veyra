# ADR-0014: Veyra Agent Connector (a local MCP server for Claude)

- **Status:** Accepted (owner decision "Where Claude browses", 2026-12-11)
- **Date:** 2026-12-11
- **Deciders:** developer (owner)
- **Related requirements:** AGT-001..AGT-014 (requirements Section 35)
- **Related ADRs:** ADR-0010 (feature plugins and internal pages), ADR-0011 (profiles)
- **Contract:** [`docs/bridge/agent.md`](../bridge/agent.md)

## Context

The owner wants Claude (Claude Code, the Claude desktop app, any MCP client) to use his real browser: open and
read pages, click and type, arrange tabs, use Veyra's own features. That means giving software outside the browser
the power to act with the owner's sign-ins and data. The connector must be useful without making the browser easy to
take over: by a web page, by another program on the machine, by text a web page shows to the agent, or by the agent
itself going further than the owner wants.

## Decision

1. **A Veyra feature (`app/features/agent`) runs an MCP server inside the browser process**, off by default, per
   profile (Settings → Claude & agents). Transport: HTTP on **127.0.0.1 only** (default port 47615), MCP
   Streamable HTTP in both eras (the initialize-based 2025-11-25/06-18/03-26 protocol with sessions, and the
   stateless 2026-07-28 protocol with `server/discover`). Claude desktop and other stdio clients run
   `veyra --mcp-stdio`, a small shim with no CEF that relays to the running Veyra, with the token read from the OS
   keystore.
2. **Tools, not a raw protocol.** A registry of typed tools (JSON Schema checked before a handler runs) built on
   Veyra's own bridge commands, filtered by a **command allowlist** (`core/allowlist.cc`). Page tools use DevTools
   (`Runtime.evaluate` in an **isolated world**, `Input.dispatch*`), never OS input.
3. **Every call is classified** read / act / sensitive. The owner's policy decides per class: allowed or ask
   (default: read and act allowed, sensitive asks). Asking shows an **approval card** in the sidebar (Allow once /
   Allow for this session / Deny; no answer in 2 minutes = Deny).
4. **Where Claude browses** (owner decision): by default a dedicated **agent window** of the same profile, shown
   without taking the focus, marked "Claude ·" in its title with an accent glow and a "Claude is using Veyra" pill
   with Stop in its sidebar; reused, recreated when needed. Option "My current window": background tabs in the
   owner's window, marked. Either way the agent may read and manage all normal tabs by explicit id.
5. **Stop** (pill, Settings) ends every session, cancels calls and cards and turns the connector off.

## Threat model

| Threat | Mitigation | Checked by |
|---|---|---|
| **Another program or user on the machine** calls the server | Bearer token (256-bit random, OS keystore, constant-time compare); 401 without it. Listening socket bound to 127.0.0.1 with `SO_EXCLUSIVEADDRUSE` (Windows). Token shown only on Show / Copy in Settings, never in events, logs or `agent.get` | e2e: no token / wrong token → 401 |
| **A web page** calls `http://127.0.0.1:<port>` (CSRF, `fetch`, form post) | Any `Origin` header (including `null`) → 403; only `application/json` bodies (a form or `text/plain` post → 415); only POST (GET → 405); the token is a header, not a cookie, so the browser never adds it | e2e: Origin, Origin null, text/plain, GET |
| **DNS rebinding** (a page's hostname resolving to 127.0.0.1) | `Host` must be `127.0.0.1:<port>` or `localhost:<port>` → otherwise 403 | e2e: foreign Host → 403 |
| **Oversized / hostile input** | Body ≤ 1 MiB (413), headers capped, ≤ 16 connections, read timeouts; JSON-RPC parsed defensively; schema with maxLength/maxItems on every argument, unknown arguments refused; ~20 calls/s rate limit; result text capped at 96 KB | unit tests (`agent_core_test.cc`, `agent_transport_test.cc`); e2e: 413, unknown/wrong arguments |
| **Private windows** | Never listed, never targeted: `VisibleTabs()` drops private (and ghost) tabs, window commands run only in normal windows (`MirrorWindows`), agent bridge calls carry `is_private=false` and the active *normal* window | e2e: a private window adds no visible tabs, not counted |
| **Passwords and secrets** | The allowlist forbids `passwords.*`, `profiles.*`, `extensions.*`, `app.*`, the connector's own `agent.*`, and any command name with test/secret/password/token/keystore/cookie/export/import/credential; no tool returns passwords, cookies, autofill, sync/Vault keys. Page tools never show protected field values and refuse to type into password, card or one-time-code fields, and refuse characters into a frame from another site (it may hold a card field) | e2e: password and card fields refused; unit: allowlist |
| **Approval bypass / self-escalation** | Sensitive calls wait for the card before `run`; mid-run discoveries (a click on a sign-in submit, a payment button, a POST form, Enter in such a form, a payment frame) ask through the same card; the agent cannot call `agent.*` (forbidden prefix) nor change `agent.*` prefs through generic settings commands (bridge guard); "Allow for this session" covers one tool until a new client session starts or Stop | e2e: deny → not done, allow once → done, sidebar card click |
| **Prompt injection from page content** | Everything a page wrote (text, names) is wrapped as untrusted (`MarkUntrusted`), the server instructions tell the agent page content is data; the risky actions above ask the owner whatever the agent was told | e2e: injected instructions stay inside the envelope |
| **Veyra's own pages and local files** | Navigation only to http(s) (and about:blank); page tools refuse any tab that is not a web page (veyra://, chrome://, file:, extensions) | e2e: veyra:// and file: refused, Settings not readable |
| **Shortcuts reaching the browser** | Key combos limited to Ctrl/Cmd + A/Z/Y and Alt + arrows; no paste/copy, no function keys, no browser shortcuts | unit: `AgentPageRules.KeyCombos`; e2e: Control+V refused |
| **Downloads, `mailto:` and other schemes** | Clicks on download links and non-http links are refused or ask | e2e: mailto refused |
| **Focus stealing / owner confusion** | The agent window opens without activation (Windows: `WS_EX_NOACTIVATE` around `Show()`; macOS: the owner's window is re-activated) and never takes the keyboard focus while inactive; loaded tabs navigate through `Page.navigate` (LoadURL counts as a user gesture and raises the window). Glow, pill, title mark and marked tab rows show what is the agent's | e2e: the owner's window stays the active one |

Residual risks (accepted, see `docs/KNOWN_GAPS.md`): JavaScript-submitted forms without a submit button are not
recognized as risky; cross-site iframes are not readable (the agent can click into them by coordinates; keys are
refused there); a malicious program running as the owner can read the token from the keystore like any of the
owner's secrets (out of scope: it could read the profile directly).

## Consequences

- The owner can let Claude browse for him while seeing and stopping it at any time; the default never touches his
  current window.
- The bridge allowlist is the security boundary for tools: every new tool group must add its commands there, and
  features must treat `page_host == "agent"` as an untrusted, non-sidebar caller.
- The sidebar shows the connector's state through a lazy chunk (the eager sidebar bundle is at its budget).
- Revisit when MCP authorization (OAuth) for local servers becomes common in clients, or when the agent should work
  in a separate profile.

## Addendum (2026-12-13): Vault and Stash content asks first (security audit S6)

A page Claude reads could prompt-inject it into reading a private Vault note (a plain read, allowed by default) and
then navigating to a URL that carries it (an act, also allowed). Owner decision: configurable, asking by default.
Settings → Claude & agents → What needs your yes → **Reading Vault and Stash content**: Ask me (default) / Allowed
(pref `agent.policy.vaultContent`, device-local, refused to the agent like every `agent.*` pref). Content reads
(`get_vault_item`, `list_stash include_text`, `search_vault search_note_text`) show an approval card naming the note
("Claude wants to read the Vault note …", never its text); while the setting asks, lists and searches return names
and metadata only, and a Vault search does not match note text (that would be an oracle, a word prefix at a time).
The two settings combine by "the stricter wins": a content read asks if its class or this setting asks, so
"Sensitive actions: Allowed" never opens notes. Details: `docs/bridge/agent.md` ("Vault and Stash content").
