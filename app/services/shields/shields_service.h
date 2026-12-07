// Process-wide Shields engine service (SHLD-001, SHLD-002, SHLD-003,
// SHLD-008). One instance serves every profile so the default lists are
// loaded once (SHLD-008: <= 40 MB). Per-profile state (levels, per-site
// settings, custom lists, counters) lives in the shields feature instances.
// No CEF dependency (unit tested); the HTTP fetches for list updates are done
// by app/features/shields/list_updater.cc, which feeds results in here.
//
// Two engines:
//   standard    every enabled kStandard list (see filter_lists.h)
//   aggressive  every enabled kAggressive list; compiled/loaded only when a
//               page is first checked at the aggressive level
// Each engine is cached serialized in <data_dir>/engine-<kind>.dat with a
// key file naming the inputs (list files' size + mtime, engine version), so
// a normal startup deserializes instead of compiling (SHLD-008). Compilation
// and loading always run on the service's own worker thread, never on the
// caller's (UI) thread.
//
// Files (<user data root>/Shields/, shared by all profiles):
//   state.tsv              list enable flags, ETag/Last-Modified, last check
//   lists/<id>.txt         downloaded list copies (last good version)
//   engine-<kind>.dat/.key serialized engines
// Bundled snapshot: <resources>/shields/lists/<id>.txt + snapshot.json.
//
// Threading: Check() and Cosmetic() are thread-safe (IO thread). Everything
// else may be called from any one thread at a time (the UI thread). Observers
// run on the worker thread or the calling thread: post to the UI yourself.

#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "app/services/shields/engine.h"
#include "app/services/shields/filter_lists.h"
#include "app/services/shields/list_update.h"
#include "app/services/shields/scriptlet_payload.h"

namespace veyra::shields {

struct ListInfo {
  std::string id;
  std::string name;
  std::string homepage;
  std::string license;
  Level level = Level::kStandard;
  bool enabled = true;
  bool downloaded = false;
  int64_t updated = 0;   // Download time, or the bundled snapshot's date.
  bool updating = false;
  std::string error;
};

// A user-added filter list (SHLD-002), compiled into the standard engine
// once downloaded. Process-wide like the built-in lists.
struct UserListInfo {
  std::string id;        // "user-<hash>"
  std::string url;
  std::string title;     // "! Title:" of the list ("" if none or not downloaded yet)
  bool enabled = true;
  bool downloaded = false;
  int64_t updated = 0;   // ms: when the copy in use was downloaded (0: never)
  int64_t rules = 0;
  bool updating = false;
  std::string error;
};

enum class AddListResult { kAdded, kInvalidUrl, kDuplicate, kTooMany };

// The network decision for one request at one level.
struct Decision {
  bool block = false;        // Cancel (or redirect) the request.
  bool matched = false;      // A blocking rule matched (before level policy).
  bool exception = false;
  bool important = false;
  bool third_party = false;
  std::string redirect;      // data: URL to serve instead (block only).
  std::string rewritten;     // $removeparam: the URL to load instead (not blocked).
};

// The scriptlet rules for renderer processes (scriptlet_payload.h), with a
// generation that changes whenever they do.
struct ScriptletPayloadInfo {
  uint64_t generation = 0;
  std::shared_ptr<const std::string> data;  // zstd; null/empty: none.
};

// SHLD-005 level policy for a raw engine match: kStandard blocks third-party
// requests (first-party only for $important rules); kAggressive blocks both.
bool BlockAtLevel(Level level, const MatchResult& match);

struct EngineLoadStats {
  std::string kind;           // "standard" | "aggressive"
  bool from_cache = false;
  int64_t millis = 0;         // Load (deserialize) or compile+serialize time.
  size_t serialized_bytes = 0;
  size_t list_bytes = 0;      // Total list text (compile only).
  size_t lists = 0;
};

class ShieldsService {
 public:
  static ShieldsService& Get();

  ShieldsService();
  ~ShieldsService();
  ShieldsService(const ShieldsService&) = delete;
  ShieldsService& operator=(const ShieldsService&) = delete;

  // Idempotent: the first call wins. |resource_dir| holds the bundled lists
  // (<resources>/shields), |data_dir| the process-wide state (created). Starts
  // loading the standard engine in the background. |now| in ms since epoch.
  void Init(const std::string& resource_dir, const std::string& data_dir, int64_t now);
  bool initialized() const { return initialized_; }
  // Joins the worker. Idempotent. Engines stay usable until destruction.
  void Shutdown();

  // Test hook (before Init): extra filter rules compiled into the standard
  // engine, e.g. "||ads.example^". Part of the cache key.
  void SetExtraRulesForTesting(std::string rules);
  // Blocks until the worker has finished everything queued so far.
  void FlushForTesting();

  // ---- matching (thread-safe) ----
  Decision Check(std::string_view url, std::string_view source_url,
                 std::string_view type, Level level) const;
  CosmeticResult Cosmetic(std::string_view url, Level level) const;
  bool standard_ready() const;
  // SHLD-006: cosmetic data for the content agent, one JSON object per engine
  // in use at |level| (Engine::CosmeticJson).
  std::vector<std::string> CosmeticJson(std::string_view url, Level level) const;
  // Generic class/id hide selectors (Engine::HiddenClassIdSelectors) of the
  // engines in use at |level|.
  std::vector<std::string> HiddenClassId(const std::vector<std::string>& classes,
                                         const std::vector<std::string>& ids,
                                         const std::vector<std::string>& exceptions,
                                         Level level) const;
  // $csp directives for a document / sub_frame ("" if none).
  std::string Csp(std::string_view url, std::string_view source_url, std::string_view type,
                  Level level) const;
  // Pop-up guard: whether a new tab/window for |url| opened by a page at
  // |source_url| is blocked by a list's $popup rule (filter_lists.h
  // SplitPopupRules) or a $document/$all rule. Party does not matter.
  bool CheckPopup(std::string_view url, std::string_view source_url, Level level) const;
  // Scriptlet rules for renderer processes (SHLD-006).
  ScriptletPayloadInfo scriptlet_payload() const;
  // Whether some scriptlet rule (of the engines loaded) may apply to |host|
  // (filter_lists.h ScriptletHostMatch).
  bool HasScriptletsFor(std::string_view host) const;

  // ---- lists ----
  std::vector<ListInfo> Lists() const;
  // False for an unknown id (built-in or user list). Rebuilds the affected
  // engine in the background.
  bool SetListEnabled(std::string_view id, bool enabled);

  // ---- user-added lists (SHLD-002) ----
  std::vector<UserListInfo> UserLists() const;
  // Adds a list by address (NormalizeListUrl; |allow_http| test builds
  // only). |*id| receives its id (also for kDuplicate). The caller fetches
  // it (ListUpdater::FetchList); it joins the engine once downloaded.
  AddListResult AddUserList(std::string_view url, bool allow_http, std::string* id);
  // Removes it and its downloaded copy. False for an unknown id.
  bool RemoveUserList(std::string_view id);
  // The address to fetch a list from (built-in or user), "" if unknown.
  std::string ListUrl(std::string_view id) const;
  // Ids of every enabled list (built-in first), for an update run.
  std::vector<std::string> EnabledListIds() const;
  // A single list fetch outside a full update (a list just added, "Retry"):
  // marks it updating; EndListFetch rebuilds the engine if it changed.
  void BeginListFetch(const std::string& id);
  void EndListFetch(const std::string& id);
  bool auto_update() const;
  void SetAutoUpdate(bool enabled);
  int64_t last_check() const;
  bool updating() const { return updating_; }
  int64_t snapshot_date() const { return snapshot_date_; }

  // ---- updates (driven by the CEF updater) ----
  UpdateState update_state() const;
  // Marks an update as running; false if one already is.
  bool BeginUpdate();
  // One list's result. Writes the new copy (kUpdated) on the worker thread.
  void OnListFetched(const std::string& id, int status, std::string body,
                     const std::string& network_error, const std::string& etag,
                     const std::string& last_modified, int64_t now);
  // All lists done: saves the state and rebuilds engines whose lists changed.
  void EndUpdate(int64_t now);

  // ---- notifications ----
  // Called after any change of Lists()/settings/engine readiness.
  int AddObserver(std::function<void()> observer);
  void RemoveObserver(int id);
  void SetLogger(std::function<void(const std::string&)> logger);

  // navigator.globalPrivacyControl in new renderer processes (PRIV-013).
  void SetRendererGpc(bool enabled) { renderer_gpc_ = enabled; }
  bool renderer_gpc() const { return renderer_gpc_; }

  std::vector<EngineLoadStats> load_stats() const;

 private:
  enum class Kind { kStandard, kAggressive };
  class Worker;

  void Notify();
  void Log(const std::string& message) const;
  void SaveStateLocked();
  void QueueLoad(Kind kind, bool allow_cache);
  void LoadEngine(Kind kind, bool allow_cache);  // Worker thread.
  std::string ActiveListPath(const std::string& id) const;  // state_mutex_ held.
  void RequestAggressive() const;

  std::atomic<bool> initialized_{false};
  std::string resource_dir_;
  std::string data_dir_;
  std::string extra_rules_;
  int64_t snapshot_date_ = 0;

  void RebuildPayloadLocked();  // engine_mutex_ held.

  mutable std::mutex engine_mutex_;
  std::shared_ptr<const Engine> standard_;
  std::shared_ptr<const Engine> aggressive_;
  // $popup rules of each engine's lists, as document rules (null if none).
  std::shared_ptr<const Engine> popup_standard_;
  std::shared_ptr<const Engine> popup_aggressive_;
  std::set<std::string, std::less<>> single_fetches_;  // state_mutex_
  // Scriptlet rules split off each engine's lists (SHLD-006).
  std::vector<ScriptletSection> scriptlets_standard_;
  std::vector<ScriptletSection> scriptlets_aggressive_;
  ScriptletPayloadInfo payload_;
  std::set<std::string, std::less<>> scriptlet_hosts_;
  mutable std::atomic<bool> aggressive_requested_{false};
  std::atomic<bool> standard_ready_{false};

  mutable std::mutex state_mutex_;
  UpdateState state_;
  std::map<std::string, bool, std::less<>> fetched_changed_;  // id -> replaced
  std::atomic<bool> updating_{false};
  std::vector<EngineLoadStats> stats_;

  mutable std::mutex observer_mutex_;
  std::map<int, std::function<void()>> observers_;
  int next_observer_ = 1;
  std::function<void(const std::string&)> logger_;

  std::atomic<bool> renderer_gpc_{true};
  std::unique_ptr<Worker> worker_;
};

}  // namespace veyra::shields
