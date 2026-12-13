// Veyra Agent Connector (AGT-*): the tool registry. How to add tools: docs/bridge/agent.md "Adding tools".
//
// A tool is what an MCP client (Claude Code, the Claude desktop app, ...) sees in tools/list and calls with
// tools/call. Each tool declares:
//   name          snake_case, unique ("list_tabs", "add_bookmark"); at most 64 characters
//   title         short human title ("List tabs"), shown in the approval card and the activity log
//   description   written for an AI agent: what it does, what it returns, when to use it, limits
//   input_schema  JSON Schema text for the arguments, root {"type":"object"} (core/schema.h: the supported
//                 subset; unknown arguments are refused unless additionalProperties is true)
//   risk          kRead / kAct / kSensitive (core/policy.h); risk_of may raise it for one call
//   describe      for anything that may be kSensitive: one sentence saying exactly what will happen ("Delete the
//                 bookmark "Foo" (https://foo.example/)"), shown on the approval card
//   run           the handler (UI thread): gets a ToolCall, replies exactly once with call->Reply(ToolResult)
//
// Tools register in groups with VEYRA_AGENT_TOOLS(RegisterXxxTools) in their own .cc file under
// app/features/agent/ (picked up by the CMake glob; no shared file to edit). Every connector instance (one per
// profile) builds its registry from all registrars when it starts.
//
// Threading: UI thread only.

#pragma once

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "app/features/agent/core/policy.h"
#include "app/features/agent/core/schema.h"
#include "app/features/feature.h"
#include "include/cef_browser.h"
#include "include/cef_values.h"

namespace veyra::agent {

class ToolCall;
class ToolContext;

// ---------------------------------------------------------------------------
// Results (MCP CallToolResult).

class ToolResult {
 public:
  // Plain text for the agent.
  static ToolResult Text(std::string text);
  // A JSON value: sent as pretty JSON text content, and as structuredContent when it is an object.
  static ToolResult Json(CefRefPtr<CefValue> value);
  static ToolResult Json(CefRefPtr<CefDictionaryValue> value);
  static ToolResult Json(CefRefPtr<CefListValue> value);
  // JSON text that is already serialized (e.g. a bridge reply). Invalid JSON is sent as text.
  static ToolResult JsonText(const std::string& json);
  // An image (MCP image content), base64 without the data: prefix. |caption| (optional) adds a text item.
  static ToolResult Image(std::string base64, std::string mime_type = "image/png", std::string caption = {});
  // A tool error the agent should read and recover from (isError: true): say what was wrong and what to do.
  static ToolResult Error(std::string message);

  ToolResult& AddText(std::string text);
  ToolResult& AddImage(std::string base64, std::string mime_type = "image/png");
  // Marks every text item as untrusted web content from |url| (prompt-injection hygiene, AGT-010): the text is
  // wrapped in a clear "untrusted page content" envelope. Use for anything a web page wrote (page text, titles
  // of a page's elements, find results); not for Veyra's own data.
  ToolResult& MarkUntrusted(const std::string& url);

  bool is_error() const { return is_error_; }
  // The MCP "result" object of a tools/call response. Text is capped at |max_text_bytes| in all (a note says
  // so when it was cut); images count separately (the caller limits screenshot size).
  std::string ToJson(size_t max_text_bytes) const;
  // A short line for the activity log ("ok", "error: unknown tab", "image 1280x800").
  std::string Summary() const;

 private:
  struct Item {
    bool image = false;
    std::string text;       // text, or base64 for images
    std::string mime_type;  // images
  };
  std::vector<Item> items_;
  std::string structured_;  // JSON object text, or empty
  bool is_error_ = false;
};

// ---------------------------------------------------------------------------
// Bridge (in-process calls of Veyra's bridge commands, AGT-004).

struct BridgeResult {
  bool ok = false;
  int code = 0;               // Failure code (400, 403, 404, 409, 503, ...) when !ok.
  std::string error;          // Failure message when !ok.
  std::string json;           // The success reply (JSON text) when ok.
  CefRefPtr<CefValue> value;  // |json| parsed (null if it was not JSON).

  // The reply as a tool result: Json(value) when ok, else Error("<what> failed: <error> (<code>)").
  ToolResult ToResult(const std::string& what) const;
};
using BridgeDone = std::function<void(BridgeResult)>;

// ---------------------------------------------------------------------------
// Approvals (AGT-006).

struct ApprovalAsk {
  std::string title;   // "Close 3 tabs"
  std::string detail;  // Exactly what will happen, with names/addresses ("Closes: GitHub, YouTube, Mail")
  std::string site;    // Optional: the page's host when it concerns a page ("shop.example.com")
};

// ---------------------------------------------------------------------------
// What a handler can use. Implemented by the connector (agent_feature.cc); one per profile.

class ToolContext {
 public:
  virtual ~ToolContext() = default;

  virtual FeatureHost& host() = 0;

  // Calls bridge command |cmd| like the sidebar would (page_host "agent"), in-process. Refused with 403 unless
  // core/allowlist.h allows it. Window commands (tabs.*, groups.*, ...) run in |window_id|'s handler (0: the
  // active normal window); feature commands ignore |window_id| except as BridgeRequest::window_id. |done| runs
  // later on the UI thread, exactly once, also when the call is cancelled (code 499).
  virtual void Bridge(const std::string& cmd, CefRefPtr<CefDictionaryValue> args, BridgeDone done,
                      int window_id = 0) = 0;

  // Tabs the agent may see: every tab of every normal window (never private windows, never ghost tabs,
  // never tabs that are closing), in window then strip order.
  virtual std::vector<TabInfo> VisibleTabs() = 0;
  // A visible tab by id; false if unknown or not visible (private / ghost).
  virtual bool FindTab(int tab_id, TabInfo* out) = 0;
  // The tab a call acts on: args "tab_id" if given (must be visible), else the agent's working tab: the active
  // tab of the agent window ("own" browsing mode) or the agent's most recent tab in the owner's window
  // ("current" mode). False with a message for the agent (e.g. no working tab yet: open one first).
  virtual bool ResolveTab(const ToolCall& call, TabInfo* out, std::string* error) = 0;
  // Opens |url| in a new tab where the agent browses (agent.browsing): "own" = the agent window (created on
  // first need without taking the focus from the owner's window, reused), "current" = a background tab of the
  // owner's active normal window. |done| gets the new tab (tab_id 0 + a message on failure), later.
  virtual void OpenAgentTab(const std::string& url, std::function<void(int tab_id, std::string error)> done) = 0;
  // The agent window's id ("own" mode, while it is open), else 0. list_tabs marks its tabs.
  virtual int AgentWindowId() = 0;
  // True if the agent opened this tab (its tabs are marked while it uses them).
  virtual bool IsAgentTab(int tab_id) = 0;
  // The tab's browser (null while it sleeps: wake it first, or report that).
  virtual CefRefPtr<CefBrowser> BrowserOf(int tab_id) = 0;
  // The active normal window (0 if none).
  virtual int ActiveWindowId() = 0;

  // Asks the user (approval card in Veyra) before doing something sensitive that the tool only discovers
  // while running (e.g. a click on a form's submit button, a payment page). The framework already asks for
  // calls whose risk is kSensitive before |run|; don't ask twice. |done(true)| = allowed. Respects the
  // policy and "Allow for this session" like the framework does.
  virtual void Approve(const ToolCall& call, const ApprovalAsk& ask, std::function<void(bool allowed)> done) = 0;
  // True when the user lets Claude read Vault and Stash content without asking (Policy::vault_content and the
  // read class both "allow"). List and search tools leave content out of their results otherwise.
  virtual bool VaultContentAllowed() = 0;

  // The text the user selected in a visible tab's page (never private windows / ghost tabs), at most 64 KB
  // (cut at a UTF-8 boundary). Empty text when nothing is selected; |error| when the tab is unknown, sleeping
  // without a page, or not a web page (Veyra's own pages are off limits). The text is web content: the
  // caller marks results built from it untrusted (ToolResult::MarkUntrusted). Later, on the UI thread.
  virtual void GetSelection(int tab_id, std::function<void(std::string text, std::string error)> done) = 0;
};

// ---------------------------------------------------------------------------
// The tool and one call of it.

using ToolHandler = std::function<void(std::shared_ptr<ToolCall> call)>;

struct ToolSpec {
  std::string name;
  std::string title;
  std::string description;
  std::string input_schema = R"({"type":"object","properties":{}})";
  Risk risk = Risk::kRead;
  // Settings / docs grouping: "page", "tabs", "bookmarks", "history", "downloads", "reading_list", "vault",
  // "stash", "workspace", "settings", "shields", "sync", "other".
  std::string group;
  // Optional: the risk of this call (never lower than |risk| is not required, but be honest).
  std::function<Risk(const ToolCall&)> risk_of;
  // Optional: true when this call would hand Claude the content of the user's Vault notes or Stash items (note
  // text, Stash text, a note-text search; security audit S6). Such a call follows Policy::Decide: it asks first
  // unless both its class and "Reading Vault and Stash content" allow it. Lists of names and metadata are not
  // content (they strip content while the setting asks: ToolContext::VaultContentAllowed, core/vault_content.h).
  std::function<bool(const ToolCall&)> reads_vault_content;
  // For kSensitive calls: the approval card's text. Default: title + a summary of the arguments.
  std::function<ApprovalAsk(const ToolCall&)> describe;
  // Optional, for approval text that needs a lookup (titles of the bookmarks / history entries / Vault items
  // a call would delete, not just their ids): runs before the approval card and gives the card's text through
  // its second argument, once. When set it wins over |describe| (which then only serves as the fallback if
  // prepare does not answer within 10 s or answers an empty ask). Only runs when a card will be shown. It must
  // not change anything.
  std::function<void(std::shared_ptr<ToolCall> call, std::function<void(ApprovalAsk ask)> ready)> prepare;
  ToolHandler run;
  // MCP hints (annotations). Defaults derive from |risk|.
  bool idempotent = false;
  bool open_world = false;  // talks to the outside world (web pages, other devices)
};

class ToolCall : public std::enable_shared_from_this<ToolCall> {
 public:
  ToolCall(std::shared_ptr<const ToolSpec> spec, CefRefPtr<CefDictionaryValue> args, std::string client_name,
           std::weak_ptr<ToolContext> ctx, std::function<void(ToolResult)> reply);
  ~ToolCall();

  const ToolSpec& spec() const { return *spec_; }
  // The arguments, already checked against input_schema. Never null.
  CefRefPtr<CefDictionaryValue> args() const { return args_; }
  const std::string& client_name() const { return client_name_; }

  // False once the call is over: replied, timed out, the user pressed Stop, or the profile closed. Async steps
  // check this before doing more work.
  bool alive() const;
  // The context; only while alive() (null otherwise).
  ToolContext* ctx() const;

  // Replies (exactly once; later calls are ignored).
  void Reply(ToolResult result);
  void Fail(const std::string& message) { Reply(ToolResult::Error(message)); }

  // Argument helpers (the schema already checked the types; these give the fallback when absent).
  bool Has(const char* key) const;
  std::string String(const char* key, const std::string& fallback = {}) const;
  int Int(const char* key, int fallback = 0) const;
  double Number(const char* key, double fallback = 0) const;
  bool Bool(const char* key, bool fallback = false) const;
  std::vector<int> IntList(const char* key) const;
  std::vector<std::string> StringList(const char* key) const;

  // Shortcut for ctx()->Bridge(...); |done| is not called if the call is no longer alive.
  void Bridge(const std::string& cmd, CefRefPtr<CefDictionaryValue> args, BridgeDone done, int window_id = 0);

  // Set by the connector (cancel on Stop / timeout).
  void Cancel();

 private:
  std::shared_ptr<const ToolSpec> spec_;
  CefRefPtr<CefDictionaryValue> args_;
  std::string client_name_;
  std::weak_ptr<ToolContext> ctx_;
  std::function<void(ToolResult)> reply_;
  bool done_ = false;
};

// ---------------------------------------------------------------------------
// The registry.

class ToolRegistry {
 public:
  ToolRegistry();
  ~ToolRegistry();
  ToolRegistry(const ToolRegistry&) = delete;
  ToolRegistry& operator=(const ToolRegistry&) = delete;

  // Adds a tool. A bad name, a duplicate, a schema that does not compile or a missing handler is a programming
  // error: logged (ERROR) and the tool is left out; debug and test builds stop (DCHECK).
  void Add(ToolSpec spec);

  // A tool that is one bridge command: the tool's arguments become the command's arguments (renamed through
  // |rename|: tool argument -> bridge argument; others pass unchanged), the reply is returned as JSON.
  // |cmd| must be on the allowlist (core/allowlist.cc).
  void AddBridgeTool(ToolSpec spec, std::string cmd, std::map<std::string, std::string> rename = {});

  std::shared_ptr<const ToolSpec> Find(std::string_view name) const;
  const Schema* SchemaOf(std::string_view name) const;
  // In registration order (groups in registrar order: page, tabs, then the features).
  const std::vector<std::shared_ptr<const ToolSpec>>& tools() const { return tools_; }

  // The tools/list "tools" array (JSON text).
  std::string ListJson() const;

 private:
  std::vector<std::shared_ptr<const ToolSpec>> tools_;
  std::map<std::string, std::unique_ptr<Schema>, std::less<>> schemas_;
};

// Registration (process-wide list of functions, like VEYRA_REGISTER_FEATURE). |order| sorts the groups in
// tools/list: page 10, tabs 20, features 100+.
using ToolRegistrar = void (*)(ToolRegistry& registry);
bool AddToolRegistrar(int order, ToolRegistrar registrar);
// Fills |registry| from every registrar, in order.
void RegisterAllTools(ToolRegistry& registry);

#define VEYRA_AGENT_TOOLS_CONCAT_INNER(a, b) a##b
#define VEYRA_AGENT_TOOLS_CONCAT(a, b) VEYRA_AGENT_TOOLS_CONCAT_INNER(a, b)
// In a tool group's .cc file: VEYRA_AGENT_TOOLS(100, RegisterBookmarkTools);
#define VEYRA_AGENT_TOOLS(order, Fn)                                     \
  static const bool VEYRA_AGENT_TOOLS_CONCAT(kVeyraAgentTools_, Fn) = \
      ::veyra::agent::AddToolRegistrar(order, &Fn)

// ---------------------------------------------------------------------------
// Small helpers for handlers.

// Runs |task| on the UI thread after |delay_ms| (0: next task).
void PostDelayed(std::function<void()> task, int64_t delay_ms);
// A CefDictionaryValue from JSON text (empty dictionary if invalid).
CefRefPtr<CefDictionaryValue> DictFromJson(const std::string& json);
// JSON text of a value / dictionary / list.
std::string ToJsonText(CefRefPtr<CefValue> value);
std::string ToJsonText(CefRefPtr<CefDictionaryValue> value);
// A tab as the tools show it (id, window_id, index, title, name, url, active, pinned, asleep, never_sleep,
// muted, audible, group_id).
CefRefPtr<CefDictionaryValue> TabToDict(const TabInfo& tab);

}  // namespace veyra::agent
