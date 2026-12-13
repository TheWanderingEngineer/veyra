# Veyra Agent Connector (`agent`)

Veyra runs a local **MCP server** so Claude (Claude Code, the Claude desktop app, any MCP client) can use the
owner's real browser through tools. Off by default (Settings → Claude & agents). Requirements: AGT-* in
`requirements.md`. Threat model: `docs/adr/0014-agent-connector.md`.

Code: `app/features/agent/` — `core/` (CEF-free, unit tested in `tests/unit/agent_core_test.cc`: schema, allowlist,
approvals, activity log, rate limit, JSON-RPC/HTTP checks), `agent_tool.h` (the tool registry: **the contract for
tool authors**), `agent_bridge.*` (in-process bridge dispatcher), `agent_connector.*` (runs calls: schema check,
policy, approvals, log, Stop), `agent_feature.cc` (prefs, token, `agent.*` bridge commands), `tools_*.cc` (tool
groups).

## Adding tools

1. Make a file `app/features/agent/tools_<group>.cc` (the CMake glob picks it up; nothing shared to edit except the
   allowlist when you wrap a bridge command).
2. Write a registrar and register it with an order (page 10, tabs 20, Veyra features 100+):

```cpp
#include "app/features/agent/agent_tool.h"

namespace veyra::agent {
namespace {

void RegisterBookmarkTools(ToolRegistry& r) {
  // A tool with its own handler.
  r.Add({
      .name = "search_bookmarks",
      .title = "Search bookmarks",
      .description = "Finds bookmarks whose title or address contains the words. Returns id, title, url, "
                     "folder. Use list_bookmarks for the whole tree.",
      .input_schema = R"({"type":"object","properties":{
          "query":{"type":"string","minLength":1,"maxLength":200},
          "limit":{"type":"integer","minimum":1,"maximum":200}},"required":["query"]})",
      .risk = Risk::kRead,
      .group = "bookmarks",
      .run = [](std::shared_ptr<ToolCall> call) {
        CefRefPtr<CefDictionaryValue> args = CefDictionaryValue::Create();
        args->SetString("query", call->String("query"));
        args->SetInt("limit", call->Int("limit", 50));
        call->Bridge("bookmarks.search", args, [call](BridgeResult r) {
          if (!r.ok) return call->Fail("Search failed: " + r.error);
          call->Reply(ToolResult::Json(r.value));     // or reshape r.value first
        });
      },
      .idempotent = true,
  });

  // A tool that is exactly one bridge command: arguments pass through (renamed via the map), reply as JSON.
  r.AddBridgeTool({.name = "delete_bookmark", .title = "Delete a bookmark",
                   .description = "Deletes one bookmark or an empty folder by id (from search_bookmarks).",
                   .input_schema = R"({"type":"object","properties":{"bookmark_id":{"type":"string"}},
                                       "required":["bookmark_id"]})",
                   .risk = Risk::kSensitive, .group = "bookmarks",
                   .describe = [](const ToolCall& c) {
                     return ApprovalAsk{"Delete a bookmark", "Deletes bookmark " + c.String("bookmark_id")};
                   }},
                  "bookmarks.remove", {{"bookmark_id", "id"}});
}

VEYRA_AGENT_TOOLS(110, RegisterBookmarkTools);

}  // namespace
}  // namespace veyra::agent
```

3. Add every bridge command your tools call to `kAllowedCommands` in `core/allowlist.cc` (in your group's block).
   `IsForbiddenCommand` refuses passwords, profiles, the connector's own `agent.*`, extensions, `app.*`, and any
   command name containing test/secret/password/recovery/keystore/token/pairing/export/import/credential/cookie,
   whatever the list says. The unit test fails if the list has duplicates or forbidden entries.
4. Features see agent calls as `BridgeRequest::page_host == "agent"`, `tab_id == 0`, `is_private == false`, the
   active normal window as `window_id`. A feature that branches on `page_host == "ui"` (sidebar-only behaviour)
   treats the agent like an internal page: check what your command does for a non-"ui" caller.
5. Tests: unit-test CEF-free logic in `core/`; drive the tool end to end in `tests/agent/agent_e2e.mjs`.

**Rules for tool authors**

- `name`: snake_case, unique, ≤ 64 chars. `title`: short. `description`: written for an AI agent: what it does,
  what it returns (field names), when to use another tool instead, limits. Mention ids it takes and where they come
  from ("tab_id from list_tabs").
- `input_schema`: the supported subset is in `core/schema.h` (type, properties, required, enum, min/max,
  minLength/maxLength, items, minItems/maxItems, description, default, format). Unknown arguments are refused
  unless `"additionalProperties": true`. Anything else (`pattern`, `oneOf`, `$ref`) is a startup error. The
  connector checks the arguments before your handler runs; the handler still checks meaning (ids exist, ...).
- `risk`: `kRead` (reads only), `kAct` (small, undoable change), `kSensitive` (deletes anything, changes a setting,
  closes several tabs, turns protection off, reaches other devices, submits forms, downloads, payment pages). Use
  `risk_of` when it depends on the arguments (closing one tab = act, several = sensitive). Sensitive calls show
  an approval card before `run` (default policy) with `describe`'s text: say exactly what will happen, with names.
  Mid-run discoveries (a click lands on a submit button) use `call->ctx()->Approve(*call, ask, done)`.
- `run` runs on the UI thread. Reply exactly once with `call->Reply(...)` / `call->Fail(message)`. In async steps
  check `call->alive()` (Stop, timeout or profile close end a call; `call->Bridge` already drops replies for dead
  calls). Errors are tool results (`ToolResult::Error`), written so the agent can fix its call.
- Results: `ToolResult::Json(dict)` (text + structuredContent), `Text`, `Image(base64 png)`, `Error`. Text is
  capped at 96 KB per call (a note tells the agent it was cut): page long lists (`limit`, `offset`). Anything a web
  page wrote (page text, element names) gets `.MarkUntrusted(url)`.
- Never return passwords, autofill data, cookies, sync/Vault keys or tokens. Never act on private windows or ghost
  tabs (`ctx()->VisibleTabs()`, `FindTab`, `ResolveTab` already hide them).
- Tabs: `tab_id` is optional in page tools and means the agent's working tab (see "Where Claude browses"); use
  `ctx()->ResolveTab(*call, &tab, &error)`. A window command (`tabs.*`, `groups.*`) wrapped with `AddBridgeTool`
  runs in the window of the call's `tab_id`.

## Where Claude browses

Setting `agent.browsing` (Settings → Claude & agents; tool `set_browsing_mode`):

- `"own"` (default): pages the agent opens or navigates without naming an existing tab go to a dedicated **agent
  window** of the same profile (same sign-ins), created on first need without taking the focus from the owner's
  window, reused, and recreated after the owner closes it. It carries the accent glow and the "Claude is using
  Veyra" pill with Stop. Page tools without `tab_id` act on that window's active tab.
- `"current"`: agent tabs open in the owner's active window, in the background, next to the owner's tabs, marked
  while the agent uses them.

Either way the agent can read and manage every normal tab and window when it passes explicit ids; `list_tabs`
marks the agent window.

## More for tool authors

- `prepare` (optional, async): builds the approval card's text when it needs data first (titles of the tabs to
  close, a bookmark's name). It gets the call and a `ready(ApprovalAsk)` callback; it wins over `describe`. If it
  does not answer within 10 s (or answers an empty title), the card falls back to `describe` / the default text.
  Exactly one card is shown either way.
- `ctx()->GetSelection(tab_id, done(text, error))`: the selected text of a visible web tab (a selection inside a
  text field counts; never protected fields), at most 64 KB. Mark it untrusted when you return it.
- `ctx()->OpenAgentTab(url, done(tab_id, error))`: opens where Claude browses (see below).
- Page tools (`tools_page.cc`) go through `page_access.h`: `EvalInPage` runs the page library (`page_script.h`,
  `globalThis.__va`) in an isolated world named `veyra-agent`; every expression first checks a per-process random
  token, so a stale context id can never run agent code in the page's own world. Refs (`ref_N`) live in that world
  and die with the document. Input is CDP `Input.dispatchMouseEvent` / `dispatchKeyEvent` / `insertText`.
  Loaded tabs navigate with `Page.navigate` (LoadURL would raise the window).

## Settings and sidebar commands (`agent.*`)

Only `veyra://settings` (and the sidebar) may call these; agents never can (forbidden prefix).

| Command | Args | Reply |
|---|---|---|
| `agent.get` | — | the state (below) |
| `agent.set` | any of `enabled` (bool), `port` (1024..65535), `browsing` ("own"\|"current"), `policy` {`read`?, `act`?, `sensitive`?, `vaultContent`?: "allow"\|"ask"} | the state; all checked before anything changes |
| `agent.answer` | `{id, answer: "once"\|"session"\|"deny"}` | ok; 404 for an unknown or ended card |
| `agent.stop` | — | ok: sessions end, calls and cards cancel, the connector turns off |
| `agent.log` | `{limit?: 1..500}` | `{entries: [{id, time, client, tool, args, outcome, durationMs}]}` (newest first; typed text never logged) |
| `agent.clearLog` | — | ok |
| `agent.token` | — | `{token}` (settings / sidebar only: for Copy and Show; never in events) |
| `agent.regenerateToken` | — | ok; every client must use the new key |

Event **`agent.state`** (every window and internal page; one per burst of changes) and the `agent.get` reply:
`{enabled, listening, error?, port, defaultPort, profileDir, exePath, userDataDir?, browsing, agentWindowId,
agentTabs: [tab ids], agentWindowTabs: [tab ids], policy {read, act, sensitive, vaultContent}, tools, inFlight, active,
sessions: [{client, version, since, lastSeen}], approvals: [{id, tool, title, detail, site?, client, remainingMs,
timeoutMs}]}`. `active` turns false a minute after the last request.

## UI

- Settings → Claude & agents: `ui/src/pages/settings/AgentSection.svelte` (lazy). The Claude Code command is
  `claude mcp add --scope user --transport http veyra http://127.0.0.1:<port>/mcp --header "Authorization: Bearer
  <key>"` (the key is fetched only for Copy / Show); check with `/mcp` in Claude Code. Claude desktop:
  `{"mcpServers": {"veyra": {"command": "<Veyra executable>", "args": ["--mcp-stdio", "--veyra-profile=<dir>"]}}}`.
- Sidebar: `ui/src/components/agent/host.svelte.ts` (started by the lazy PanelChrome chunk) follows `agent.state`
  and mounts `AgentOverlay.svelte` (lazy): approval cards in every normal window; the glow and the pill with Stop in
  Claude's window (it knows itself by `agentWindowTabs`), or in "current" mode the window holding `agentTabs`; rows
  of the agent's tabs get `data-agent`. Private windows show nothing.
- Native: Claude's window gets the title mark "Claude ·" (`FeatureHost::SetWindowBadge`); it is shown without
  activation (Windows `WS_EX_NOACTIVATE` around `Show()`; macOS re-activates the owner's window) and its page and
  sidebar never take the keyboard focus while the window is inactive.

## Tests

- Unit: `tests/unit/agent_core_test.cc`, `agent_transport_test.cc`, `agent_page_rules_test.cc`
  (`--gtest_filter=Agent*`).
- End to end (official MCP SDKs, dev-only `npm ci` in `tests/agent`): Windows
  `tests/agent/agent_e2e.ps1 -ExePath <veyra.exe> [-ShotsDir <dir>]`, Mac
  `sh tests/agent/agent_e2e_mac.sh <Veyra.app> [shots dir]`. Fixture pages: `tests/agent/agent_server.mjs`. No
  Claude account or credits are used.

## Veyra-feature tools (AGT-030..AGT-034)

One file per group (`app/features/agent/tools_<group>.cc`), shared helpers in `tools_util.*`, CEF-free logic in
`core/settings_catalog.*` (the settings an agent may see and change), `core/workspace_docs.*` (document edits done
the way the pages do them) and `core/tool_json.*` (a JSON reader for Veyra's own data: depth 64, no size caps,
unlike the update manifest reader). Unit tests: `tests/unit/agent_tools_test.cc`; end to end:
`tests/agent/agent_tools_e2e.ps1` / `agent_tools_e2e_mac.sh` (`agent_tools_cdp.mjs`: an MCP client over HTTP).
Risk: R read, A act, S sensitive (an approval card first; `prepare` puts names in the card). C: reads Vault/Stash
content (`reads_vault_content`, below).

**Vault and Stash content (security audit S6).** Setting "Reading Vault and Stash content" (pref
`agent.policy.vaultContent`, "ask" by default, device-local, `agent.set` `policy.vaultContent`; like every `agent.*`
pref the agent cannot change it). A call whose `ToolSpec::reads_vault_content` says so (`get_vault_item`,
`list_stash` with `include_text`, `search_vault` with `search_note_text`) follows `Policy::Decide`: it asks unless
both its class and this setting allow (the stricter wins; "Sensitive actions: Allow" does not open notes). While the
setting asks, plain reads carry no content (`core/vault_content.h`): `list_vault`/`search_vault` drop
`note_preview`, `list_stash`/Stash search hits drop the text (and a text item's title, its first line), a Vault
search keeps only notes whose name or tags match (a word-prefix search over note text would leak it a prefix at a
time) and reports `note_text_searched: false`, `move_stash_item_to_vault` drops the new note's preview.
`open_vault_item` / `open_stash_item` stay act: they show the item to the user in a `veyra://` tab, which page tools
cannot read.

| Group (order) | Tools |
|---|---|
| bookmarks (110) | R `list_bookmarks`, `search_bookmarks`, `find_bookmark_for_url`, `list_deleted_bookmarks`; A `add_bookmark`, `create_bookmark_folder`, `edit_bookmark`, `move_bookmarks`, `restore_bookmarks`, `open_bookmarks`; S `delete_bookmarks` (card: titles, folder item counts) |
| history (120) | R `search_history`, `recent_history`, `top_sites`; S `delete_history` (exactly one of visit_ids, url, host, time range; other calls fail without a card) |
| downloads (130) | R `list_downloads` (private-window downloads left out); A `pause_download`, `resume_download`, `cancel_download`, `remove_download`; S `retry_download` (card: file name, address) |
| reading_list (140) | R `list_reading_list`; A `add_to_reading_list`, `mark_reading_list_item`, `open_reading_list_item`; S `remove_from_reading_list` (card: title, address) |
| vault (150) | R `vault_status`, `list_vault`, `search_vault` (`search_note_text`: C), `list_vault_folders`, C `get_vault_item` (note text; card: the note's name); A `save_to_vault` (page, link, note, or `selection: true`: the user's selected text as a note, result marked untrusted), `create_vault_folder`, `rename_vault_item`, `move_vault_items`, `tag_vault_items`, `restore_vault_items`, `open_vault_item`; S `delete_vault_items` (card: names). Never keys. Signed out: every call says to sign in to Sync in Veyra |
| stash (160) | R `list_stash` (`include_text`: C); A `add_to_stash` (page, link, text, or `selection: true`), `open_stash_item`, `move_stash_item_to_vault`; S `remove_stash_item` (card: what it is) |
| workspace (170) | R `list_documents`, `read_document` (Kanban columns/cards, mind map tree, dashboard widgets, Pomodoro state, Canvas texts), `pomodoro_status`; A `open_document`, `create_document`, `restore_document`, `kanban_add_card`, `kanban_update_card`, `kanban_move_card`, `kanban_archive_card`, `kanban_add_checklist_item`, `kanban_check_item`, `mindmap_add_topic`, `dashboard_add_widget`, `pomodoro_control`; S `delete_document` (card: kind and title) |
| settings (180) | R `get_settings`, `search_settings`; S `set_setting` (card: section > label: current -> new, a warning when it lowers a protection, "synced" when it follows the account; refused calls fail without a card) |
| shields (190) | R `shields_status`, `shields_settings`; S `shields_set_site`; A/S `shields_set_list` (turning a list off is S) |
| sync (200) | R `sync_status` (plain fields only), `list_devices`, `list_other_devices_tabs`; S `send_tab_to_device` (card: address and device name) |
| other (210) | R `translation_state`, `ambient_status`, `quick_wheel_config`, `list_palette_commands`; A `translate_page`, `reader_view`, `play_ambient`, `pause_ambient`, `run_palette_command` (an enum of 30 safe palette commands; never quit, close window, private window, devtools, extensions or setting changes) |

Rules these follow:

- **Workspace edits**: `workspace.get` -> edit the data like the page (`core/workspace_docs.*`, the pages' limits
  and id formats) -> `workspace.save {id, rev, data, instance: "agent"}`; a 409 (the page saved meanwhile) is
  retried on the fresh document up to 3 times. An open tab of the document reloads on `workspace.changed`.
  Pomodoro start / pause / skip follow "Pomodoro from the browser" in [workspace.md](workspace.md): the event
  `workspace.control` to an awake tab of that timer, else the timer opens in a background tab of the active window
  with `?run=`.
- **Settings**: every write goes through the bridge command the Settings page uses (`settings.set`,
  `memory.setSettings`, `privacy.setDns`, ...), so the feature validates it as for the page; the catalog checks
  type, choices and ranges first. Getter replies (`sync.status`, `translate.getConfig`, ...) are read only at the
  catalog's path: a raw reply never reaches the agent. Not in the catalog: the connector's own settings, secrets
  (sync recovery data, translation API keys), the update feed, profiles; password settings are read-only.
- **Approval text**: sensitive tools have `describe` (ids and arguments) and `prepare` (looks up names: favorite
  titles, Vault item names, the reading list title, the device name, the setting's current value).
