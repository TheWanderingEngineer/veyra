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
