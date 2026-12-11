// Agent tools: Workspace documents (Kanban boards, Canvases, Mind maps, Dashboards, Pomodoro timers;
// docs/bridge/workspace.md). Reads give a structured view of the document; edits change the document's data the
// way the page would (app/features/agent/core/workspace_docs.*) and save it with workspace.save (instance
// "agent": an open tab of the document reloads it). A save that lost a race with the page (409) is applied again
// to the fresh document, up to 3 times. Pomodoro start/pause/skip go to the page, like the Quick Wheel's Focus.

#include <chrono>
#include <ctime>
#include <string>

#include "app/features/agent/agent_tool.h"
#include "app/features/agent/core/tool_json.h"
#include "app/features/agent/core/workspace_docs.h"
#include "app/features/agent/tools_util.h"
#include "app/features/feature.h"
#include "app/features/workspace/core/pomodoro_remote.h"

namespace veyra::agent {
namespace {

using json::Value;
using tools::FailWith;
namespace wd = workspace_docs;

constexpr char kKinds[] = R"(["kanban","canvas","mindmap","dashboard","pomodoro"])";
constexpr char kDocId[] =
    R"({"type":"string","minLength":16,"maxLength":16,"description":"Document id from list_documents."})";

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
      .count();
}

// Local midnight today, ms since the epoch.
int64_t DayStartMs() {
  const std::time_t now = std::time(nullptr);
  std::tm tm{};
#if defined(_WIN32)
  localtime_s(&tm, &now);
#else
  localtime_r(&now, &tm);
#endif
  tm.tm_hour = tm.tm_min = tm.tm_sec = 0;
  return static_cast<int64_t>(std::mktime(&tm)) * 1000;
}

Value MetaView(const Value& m) {
  Value v = tools::Pick(m, {"id", "kind", "title", "rev"});
  auto time = [&](const char* from, const char* to) {
    if (const double t = tools::GetNumber(m, from); t > 0) v.object.emplace_back(to, wd::Str(tools::IsoTime(t)));
  };
  time("createdMs", "created");
  time("modifiedMs", "modified");
  time("deletedMs", "deleted");
  return v;
}

// An edit of one document's data. Returns the result (ok + id of what changed, or the error for the agent).
using Edit = std::function<wd::Result(Value* data, const std::string& title)>;

// get -> edit -> save {id, rev, data, instance: "agent"}; a 409 (the page saved meanwhile) starts over.
void EditDoc(std::shared_ptr<ToolCall> call, std::string id, std::string kind, Edit edit,
             std::function<void(wd::Result)> done, int attempt = 0) {
  CefRefPtr<CefDictionaryValue> a = CefDictionaryValue::Create();
  a->SetString("id", id);
  call->Bridge("workspace.get", a, [call, id, kind, edit, done, attempt](BridgeResult res) {
    if (!res.ok) return FailWith(call, "Reading the document", res);
    std::string err;
    std::optional<Value> doc = tooljson::Parse(res.json, &err);
    if (!doc) return call->Fail("The document could not be read (" + err + ").");
    if (tools::GetString(*doc, "kind") != kind) {
      return call->Fail("Document " + id + " is a " + tools::GetString(*doc, "kind") + ", not a " + kind + ".");
    }
    Value data;
    if (const Value* d = doc->Find("data")) data = *d;
    const wd::Result r = edit(&data, tools::GetString(*doc, "title"));
    if (!r.ok) return call->Fail(r.error);
    const int64_t rev = static_cast<int64_t>(tools::GetNumber(*doc, "rev"));
    const std::string args = "{\"id\":" + json::Quote(id) + ",\"rev\":" + std::to_string(rev) +
                             ",\"instance\":\"agent\",\"data\":" + json::Write(data) + "}";
    call->Bridge("workspace.save", DictFromJson(args), [call, id, kind, edit, done, attempt, r](BridgeResult s) {
      if (s.ok) return done(r);
      if (s.code == 409 && attempt < 3) return EditDoc(call, id, kind, edit, done, attempt + 1);
      FailWith(call, "Saving the document", s);
    });
  });
}

// The reply after an edit: what changed and the document as read_document shows it would be too big; just ids.
void Saved(const std::shared_ptr<ToolCall>& call, const char* what, const wd::Result& r) {
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  d->SetBool("ok", true);
  d->SetString(what, r.id);
  call->Reply(ToolResult::Json(d));
}

wd::CardFields FieldsOf(const ToolCall& c, std::string* error) {
  wd::CardFields f;
  if (c.Has("title")) f.title = c.String("title");
  if (c.Has("description")) f.desc = c.String("description");
  if (c.Has("due")) f.due = c.String("due");
  if (c.Has("color")) f.color = c.String("color");
  if (c.Has("priority")) {
    f.prio = wd::ParsePriority(c.String("priority"));
    if (!f.prio) *error = "priority must be none, low, medium, high or urgent.";
  }
  if (c.Has("labels")) f.labels = c.StringList("labels");
  return f;
}

constexpr char kCardFieldsSchema[] = R"(
          "title":{"type":"string","minLength":1,"maxLength":500},
          "description":{"type":"string","maxLength":20000},
          "due":{"type":"string","maxLength":10,"description":"YYYY-MM-DD, or \"\" to clear."},
          "priority":{"type":"string","enum":["none","low","medium","high","urgent"]},
          "color":{"type":"string","maxLength":7,"description":"yellow, orange, pink, purple, blue, teal, green, grey, #rrggbb or \"\"."},
          "labels":{"type":"array","items":{"type":"string","minLength":1,"maxLength":40},"maxItems":40,"description":"Label names (replaces the card's labels; new names become labels)."})";

// ---- Pomodoro control (docs/bridge/workspace.md "Pomodoro from the browser").

void PomodoroAct(std::shared_ptr<ToolCall> call, const std::string& doc_id, const std::string& state,
                 const std::string& action) {
  FeatureHost& host = call->ctx()->host();
  for (const TabInfo& t : host.AllTabs()) {
    if (t.is_private || t.sleeping || workspace::PomodoroIdFromUrl(t.url) != doc_id) continue;
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetString("action", action);
    host.SendToTab(t.tab_id, "workspace.control", d);
    return call->Reply(ToolResult::Text("Sent \"" + action + "\" to the open timer (tab " + std::to_string(t.tab_id) +
                                        "). Call pomodoro_status in a moment to see the new state."));
  }
  const std::string act = workspace::AddressAction(action, state);
  if (act.empty()) return call->Fail("Unknown action.");
  const int window = call->ctx()->ActiveWindowId();
  const int tab = window ? host.OpenTabInWindow(window, workspace::PomodoroRunUrl(doc_id, act, NowMs()), false) : 0;
  if (!tab) return call->Fail("No normal Veyra window is open to run the timer in.");
  call->Reply(ToolResult::Text("Opened the timer in a background tab (tab " + std::to_string(tab) +
                               "); it applies \"" + act + "\" as it loads."));
}

// The Pomodoro a call means: document_id, else the most recently used one with an open tab, else the most
// recently used one (the Quick Wheel's rule). |done(id, error)|.
void PickTimer(std::shared_ptr<ToolCall> call, std::function<void(std::string id, std::string error)> done) {
  if (call->Has("document_id")) return done(call->String("document_id"), {});
  CefRefPtr<CefDictionaryValue> a = CefDictionaryValue::Create();
  a->SetString("kind", "pomodoro");
  call->Bridge("workspace.list", a, [call, done](BridgeResult res) {
    if (!res.ok) return done({}, tools::FailureText("Listing timers", res));
    std::vector<workspace::PomodoroDoc> docs;
    const Value v = tools::ValueOf(res);
    if (const Value* list = tools::Get(v, "docs"); list && list->type == Value::Type::kArray) {
      for (const Value& m : list->array) {
        workspace::PomodoroDoc p;
        p.id = tools::GetString(m, "id");
        p.modified_ms = static_cast<int64_t>(tools::GetNumber(m, "modifiedMs"));
        docs.push_back(p);
      }
    }
    std::vector<workspace::PomodoroTab> tabs;
    for (const TabInfo& t : call->ctx()->host().AllTabs()) {
      if (t.is_private) continue;
      std::string id = workspace::PomodoroIdFromUrl(t.url);
      if (!id.empty()) tabs.push_back({t.tab_id, std::move(id), t.sleeping});
    }
    const workspace::PomodoroTarget target = workspace::PickPomodoro(docs, tabs);
    if (target.doc_id.empty()) {
      return done({}, "The user has no Pomodoro timer: create one with create_document (kind pomodoro).");
    }
    done(target.doc_id, {});
  });
}

void RegisterWorkspaceTools(ToolRegistry& r) {
  r.Add({
      .name = "list_documents",
      .title = "List Workspace documents",
      .description =
          "The user's Workspace documents (each opens as a tab): Kanban boards, Canvases (whiteboards), Mind maps, "
          "Dashboards and Pomodoro timers. Optional kind filter; deleted: true lists the recently deleted ones "
          "(restorable for 30 days). Each: id, kind, title, created, modified. Newest modified first, at most 500.",
      .input_schema = std::string(R"({"type":"object","properties":{"kind":{"type":"string","enum":)") + kKinds +
                      R"(},"deleted":{"type":"boolean"}}})",
      .risk = Risk::kRead,
      .group = "workspace",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            CefRefPtr<CefDictionaryValue> a = CefDictionaryValue::Create();
            if (call->Has("kind")) a->SetString("kind", call->String("kind"));
            if (call->Bool("deleted")) a->SetBool("deleted", true);
            call->Bridge("workspace.list", a, [call](BridgeResult res) {
              if (!res.ok) return FailWith(call, "Listing documents", res);
              const Value v = tools::ValueOf(res);
              Value docs = wd::Arr();
              if (const Value* list = tools::Get(v, "docs"); list && list->type == Value::Type::kArray) {
                for (const Value& m : list->array) docs.array.push_back(MetaView(m));
              }
              Value out = wd::Obj();
              wd::SetMember(&out, "documents", std::move(docs));
              call->Reply(tools::JsonResult(out));
            });
          },
      .idempotent = true,
  });

  r.Add({
      .name = "read_document",
      .title = "Read a Workspace document",
      .description =
          "One Workspace document as structured JSON. Kanban: columns (id, title, cards: id, title, desc, priority, "
          "due, labels, checklist) and archived cards. Mind map: the topic tree (id, text, note, children). "
          "Dashboard: widgets (id, type, title, position, config). Pomodoro: phase, state, remaining_seconds, "
          "settings, today's focus. Canvas: object counts and the text of its boxes, stickies and shapes.",
      .input_schema = std::string(R"({"type":"object","properties":{"document_id":)") + kDocId +
                      R"(},"required":["document_id"]})",
      .risk = Risk::kRead,
      .group = "workspace",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            CefRefPtr<CefDictionaryValue> a = CefDictionaryValue::Create();
            a->SetString("id", call->String("document_id"));
            call->Bridge("workspace.get", a, [call](BridgeResult res) {
              if (!res.ok) {
                if (res.code == 404 && res.error == "deleted") {
                  return call->Fail("That document was deleted (restore it with restore_document).");
                }
                return FailWith(call, "Reading the document", res);
              }
              std::string err;
              std::optional<Value> doc = tooljson::Parse(res.json, &err);
              if (!doc) return call->Fail("The document could not be read (" + err + ").");
              const std::string kind = tools::GetString(*doc, "kind");
              Value data;
              if (const Value* d = doc->Find("data")) data = *d;
              Value content;
              if (kind == "kanban") {
                content = wd::KanbanView(data);
              } else if (kind == "mindmap") {
                content = wd::MindmapView(data);
              } else if (kind == "dashboard") {
                content = wd::DashboardView(data);
              } else if (kind == "pomodoro") {
                content = wd::PomodoroView(data, NowMs(), DayStartMs());
              } else {
                content = wd::CanvasView(data);
              }
              Value out = MetaView(*doc);
              out.object.emplace_back("content", std::move(content));
              call->Reply(tools::JsonResult(out));
            });
          },
      .idempotent = true,
  });

  r.Add({
      .name = "open_document",
      .title = "Open a Workspace document",
      .description = "Shows a Workspace document to the user: its open tab comes to the front, else it opens in a "
                     "new tab of the user's window. restore: true first restores a recently deleted one.",
      .input_schema = std::string(R"({"type":"object","properties":{"document_id":)") + kDocId +
                      R"(,"restore":{"type":"boolean"}},"required":["document_id"]})",
      .risk = Risk::kAct,
      .group = "workspace",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            CefRefPtr<CefDictionaryValue> a = CefDictionaryValue::Create();
            a->SetString("id", call->String("document_id"));
            if (call->Bool("restore")) a->SetBool("restore", true);
            call->Bridge("workspace.openDoc", a, [call](BridgeResult res) {
              if (!res.ok) return FailWith(call, "Opening the document", res);
              call->Reply(ToolResult::JsonText(res.json));
            });
          },
  });

  r.Add({
      .name = "create_document",
      .title = "Create a Workspace document",
      .description = "Creates a new Kanban board (with To do / Doing / Done), Canvas, Mind map, Dashboard or "
                     "Pomodoro timer with an optional title; open: true also shows it in a new tab. Returns its id.",
      .input_schema = std::string(R"({"type":"object","properties":{"kind":{"type":"string","enum":)") + kKinds +
                      R"(},"title":{"type":"string","minLength":1,"maxLength":120},"open":{"type":"boolean"}},
          "required":["kind"]})",
      .risk = Risk::kAct,
      .group = "workspace",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            const std::string kind = call->String("kind");
            const std::string title = call->String("title");
            // Kanban boards and mind maps get their starting content now, so edits can follow at once (the page
            // would make the same on first load).
            Value data = wd::Obj();
            if (kind == "kanban") wd::EnsureBoard(&data, wd::RandomId);
            if (kind == "mindmap") wd::EnsureMap(&data, title.empty() ? "Central idea" : title, wd::RandomId);
            std::string args = "{\"kind\":" + json::Quote(kind);
            if (!title.empty()) args += ",\"title\":" + json::Quote(title);
            if (kind == "kanban" || kind == "mindmap") args += ",\"data\":" + json::Write(data);
            call->Bridge("workspace.create", DictFromJson(args + "}"), [call](BridgeResult res) {
              if (!res.ok) return FailWith(call, "Creating the document", res);
              const Value meta = MetaView(tools::ValueOf(res));
              if (!call->Bool("open")) return call->Reply(tools::JsonResult(meta));
              CefRefPtr<CefDictionaryValue> o = CefDictionaryValue::Create();
              o->SetString("id", tools::GetString(meta, "id"));
              call->Bridge("workspace.openDoc", o, [call, meta](BridgeResult) { call->Reply(tools::JsonResult(meta)); });
            });
          },
  });

  r.Add({
      .name = "delete_document",
      .title = "Delete a Workspace document",
      .description = "Moves a Workspace document to recently deleted (restorable for 30 days with "
                     "restore_document). The user approves first.",
      .input_schema = std::string(R"({"type":"object","properties":{"document_id":)") + kDocId +
                      R"(},"required":["document_id"]})",
      .risk = Risk::kSensitive,
      .group = "workspace",
      .describe =
          [](const ToolCall& c) {
            return ApprovalAsk{"Delete a Workspace document",
                               "Moves document " + c.String("document_id") + " to recently deleted (30 days)."};
          },
      .prepare =
          [](std::shared_ptr<ToolCall> call, std::function<void(ApprovalAsk)> ready) {
            tools::BridgeAll(call, {{"workspace.get", "{\"id\":" + json::Quote(call->String("document_id")) + "}"}},
                             [ready](std::vector<BridgeResult> r) {
                               if (!r.front().ok) return ready(ApprovalAsk{});
                               std::optional<Value> doc = tooljson::Parse(r.front().json);
                               if (!doc) return ready(ApprovalAsk{});
                               ready(ApprovalAsk{"Delete a Workspace document",
                                                 "Moves the " + tools::GetString(*doc, "kind") + " " +
                                                     tools::CardName(tools::GetString(*doc, "title")) +
                                                     " to recently deleted (restorable for 30 days)."});
                             });
          },
      .run =
          [](std::shared_ptr<ToolCall> call) {
            CefRefPtr<CefDictionaryValue> a = CefDictionaryValue::Create();
            a->SetString("id", call->String("document_id"));
            a->SetString("instance", "agent");
            call->Bridge("workspace.delete", a, [call](BridgeResult res) {
              if (!res.ok) return FailWith(call, "Deleting the document", res);
              call->Reply(ToolResult::Text("Deleted (restorable for 30 days)."));
            });
          },
  });

  r.Add({
      .name = "restore_document",
      .title = "Restore a Workspace document",
      .description = "Brings back a recently deleted Workspace document (ids from list_documents with deleted: true).",
      .input_schema = std::string(R"({"type":"object","properties":{"document_id":)") + kDocId +
                      R"(},"required":["document_id"]})",
      .risk = Risk::kAct,
      .group = "workspace",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            CefRefPtr<CefDictionaryValue> a = CefDictionaryValue::Create();
            a->SetString("id", call->String("document_id"));
            a->SetString("instance", "agent");
            call->Bridge("workspace.restore", a, [call](BridgeResult res) {
              if (!res.ok) return FailWith(call, "Restoring the document", res);
              call->Reply(ToolResult::Text("Restored."));
            });
          },
  });

  // ---- Kanban

  r.Add({
      .name = "kanban_add_card",
      .title = "Add a Kanban card",
      .description =
          "Adds a card to a Kanban board. column: a column id or title from read_document (default: the first "
          "column). position: index in the column (default: the end). Optional description, due date, priority, "
          "color, labels. Returns the card id.",
      .input_schema = std::string(R"({"type":"object","properties":{"document_id":)") + kDocId +
                      R"(,"column":{"type":"string","maxLength":500},
          "position":{"type":"integer","minimum":0,"maximum":5000},)" + kCardFieldsSchema +
                      R"(},"required":["document_id","title"]})",
      .risk = Risk::kAct,
      .group = "workspace",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            std::string error;
            const wd::CardFields f = FieldsOf(*call, &error);
            if (!error.empty()) return call->Fail(error);
            const std::string column = call->String("column");
            const int pos = call->Has("position") ? call->Int("position") : -1;
            EditDoc(
                call, call->String("document_id"), "kanban",
                [f, column, pos](Value* data, const std::string&) {
                  wd::EnsureBoard(data, wd::RandomId);
                  return wd::KanbanAddCard(data, column, f, pos, NowMs(), wd::RandomId);
                },
                [call](wd::Result r) { Saved(call, "card_id", r); });
          },
  });

  r.Add({
      .name = "kanban_update_card",
      .title = "Change a Kanban card",
      .description = "Changes a card's title, description, due date (\"\" clears), priority, color or labels. Only the "
                     "fields given change.",
      .input_schema = std::string(R"({"type":"object","properties":{"document_id":)") + kDocId +
                      R"(,"card_id":{"type":"string","minLength":1,"maxLength":24},)" + kCardFieldsSchema +
                      R"(},"required":["document_id","card_id"]})",
      .risk = Risk::kAct,
      .group = "workspace",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            std::string error;
            const wd::CardFields f = FieldsOf(*call, &error);
            if (!error.empty()) return call->Fail(error);
            const std::string card = call->String("card_id");
            EditDoc(
                call, call->String("document_id"), "kanban",
                [f, card](Value* data, const std::string&) {
                  wd::EnsureBoard(data, wd::RandomId);
                  return wd::KanbanUpdateCard(data, card, f, wd::RandomId);
                },
                [call](wd::Result r) { Saved(call, "card_id", r); });
          },
      .idempotent = true,
  });

  r.Add({
      .name = "kanban_move_card",
      .title = "Move a Kanban card",
      .description = "Moves a card to a column (id or title) at position (default: the end). Also takes an archived "
                     "card back onto the board.",
      .input_schema = std::string(R"({"type":"object","properties":{"document_id":)") + kDocId +
                      R"(,"card_id":{"type":"string","minLength":1,"maxLength":24},
          "column":{"type":"string","minLength":1,"maxLength":500},
          "position":{"type":"integer","minimum":0,"maximum":5000}},"required":["document_id","card_id","column"]})",
      .risk = Risk::kAct,
      .group = "workspace",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            const std::string card = call->String("card_id"), column = call->String("column");
            const int pos = call->Has("position") ? call->Int("position") : -1;
            EditDoc(
                call, call->String("document_id"), "kanban",
                [card, column, pos](Value* data, const std::string&) {
                  wd::EnsureBoard(data, wd::RandomId);
                  return wd::KanbanMoveCard(data, card, column, pos);
                },
                [call](wd::Result r) { Saved(call, "card_id", r); });
          },
  });

  r.Add({
      .name = "kanban_archive_card",
      .title = "Archive a Kanban card",
      .description = "Moves a card off the board into the board's archive (kanban_move_card brings it back).",
      .input_schema = std::string(R"({"type":"object","properties":{"document_id":)") + kDocId +
                      R"(,"card_id":{"type":"string","minLength":1,"maxLength":24}},"required":["document_id","card_id"]})",
      .risk = Risk::kAct,
      .group = "workspace",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            const std::string card = call->String("card_id");
            EditDoc(
                call, call->String("document_id"), "kanban",
                [card](Value* data, const std::string&) {
                  wd::EnsureBoard(data, wd::RandomId);
                  return wd::KanbanArchiveCard(data, card);
                },
                [call](wd::Result r) { Saved(call, "card_id", r); });
          },
  });

  r.Add({
      .name = "kanban_add_checklist_item",
      .title = "Add a checklist item",
      .description = "Adds an item to a Kanban card's checklist. Returns the item id.",
      .input_schema = std::string(R"({"type":"object","properties":{"document_id":)") + kDocId +
                      R"(,"card_id":{"type":"string","minLength":1,"maxLength":24},
          "text":{"type":"string","minLength":1,"maxLength":500}},"required":["document_id","card_id","text"]})",
      .risk = Risk::kAct,
      .group = "workspace",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            const std::string card = call->String("card_id"), text = call->String("text");
            EditDoc(
                call, call->String("document_id"), "kanban",
                [card, text](Value* data, const std::string&) {
                  wd::EnsureBoard(data, wd::RandomId);
                  return wd::KanbanAddCheck(data, card, text, wd::RandomId);
                },
                [call](wd::Result r) { Saved(call, "item_id", r); });
          },
  });

  r.Add({
      .name = "kanban_check_item",
      .title = "Tick a checklist item",
      .description = "Marks a card's checklist item done (done: true) or not. item: its id or exact text.",
      .input_schema = std::string(R"({"type":"object","properties":{"document_id":)") + kDocId +
                      R"(,"card_id":{"type":"string","minLength":1,"maxLength":24},
          "item":{"type":"string","minLength":1,"maxLength":500},"done":{"type":"boolean"}},
          "required":["document_id","card_id","item","done"]})",
      .risk = Risk::kAct,
      .group = "workspace",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            const std::string card = call->String("card_id"), item = call->String("item");
            const bool done = call->Bool("done");
            EditDoc(
                call, call->String("document_id"), "kanban",
                [card, item, done](Value* data, const std::string&) {
                  wd::EnsureBoard(data, wd::RandomId);
                  return wd::KanbanSetCheck(data, card, item, done);
                },
                [call](wd::Result r) { Saved(call, "item_id", r); });
          },
      .idempotent = true,
  });

  // ---- Mind map

  r.Add({
      .name = "mindmap_add_topic",
      .title = "Add a mind map topic",
      .description = "Adds a topic under parent (a topic id or its exact text from read_document; default: the "
                     "central topic), with an optional note. Returns the topic id.",
      .input_schema = std::string(R"({"type":"object","properties":{"document_id":)") + kDocId +
                      R"(,"parent":{"type":"string","maxLength":1000},
          "text":{"type":"string","minLength":1,"maxLength":1000},
          "note":{"type":"string","maxLength":10000}},"required":["document_id","text"]})",
      .risk = Risk::kAct,
      .group = "workspace",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            const std::string parent = call->String("parent"), text = call->String("text"),
                              note = call->String("note");
            EditDoc(
                call, call->String("document_id"), "mindmap",
                [parent, text, note](Value* data, const std::string& title) {
                  wd::EnsureMap(data, title, wd::RandomId);
                  return wd::MindmapAddTopic(data, parent, text, note, wd::RandomId);
                },
                [call](wd::Result r) { Saved(call, "topic_id", r); });
          },
  });

  // ---- Dashboard

  std::string types = "[";
  for (const wd::WidgetSpec& s : wd::WidgetSpecs()) types += std::string(types.size() > 1 ? "," : "") + "\"" + s.type + "\"";
  types += "]";
  r.Add({
      .name = "dashboard_add_widget",
      .title = "Add a dashboard widget",
      .description =
          "Adds a widget to a Dashboard in the first free spot. type: clock, calendar, countdown, notes, todo, "
          "links (quick links), watch (a page), feed (news feed), json (a live number), weather, currency, crypto, "
          "meters (Veyra right now), readinglist. Content for some: notes -> text; todo -> items (to-do texts); "
          "links -> links [{url, title}]; countdown -> label + target (YYYY-MM-DD or YYYY-MM-DDTHH:MM). Other "
          "widgets start unconfigured: the user sets them up on the page. Returns the widget id.",
      .input_schema = std::string(R"({"type":"object","properties":{"document_id":)") + kDocId +
                      R"(,"type":{"type":"string","enum":)" + types + R"(},
          "title":{"type":"string","maxLength":60},
          "text":{"type":"string","maxLength":30000},
          "items":{"type":"array","items":{"type":"string","minLength":1,"maxLength":500},"maxItems":300},
          "links":{"type":"array","maxItems":48,"items":{"type":"object","properties":{
              "url":{"type":"string","minLength":1,"maxLength":2048},"title":{"type":"string","maxLength":80}},
              "required":["url"]}},
          "label":{"type":"string","maxLength":80},
          "target":{"type":"string","maxLength":16}},"required":["document_id","type"]})",
      .risk = Risk::kAct,
      .group = "workspace",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            const std::string type = call->String("type"), title = call->String("title");
            Value cfg = wd::Obj();
            if (type == "notes") {
              wd::SetMember(&cfg, "html", wd::Str(wd::NotesHtml(call->String("text"))));
            } else if (type == "todo") {
              Value items = wd::Arr();
              for (const std::string& t : call->StringList("items")) {
                Value i = wd::Obj();
                wd::SetMember(&i, "id", wd::Str(wd::RandomId()));
                wd::SetMember(&i, "text", wd::Str(t));
                wd::SetMember(&i, "done", wd::Bool(false));
                items.array.push_back(std::move(i));
              }
              wd::SetMember(&cfg, "hideDone", wd::Bool(false));
              wd::SetMember(&cfg, "items", std::move(items));
            } else if (type == "links") {
              Value items = wd::Arr();
              CefRefPtr<CefListValue> links = call->args()->GetType("links") == VTYPE_LIST
                                                  ? call->args()->GetList("links")
                                                  : CefListValue::Create();
              for (size_t k = 0; k < links->GetSize(); ++k) {
                CefRefPtr<CefDictionaryValue> l = links->GetDictionary(k);
                if (!l) continue;
                const std::string url = l->GetString("url");
                if (url.rfind("http://", 0) != 0 && url.rfind("https://", 0) != 0) {
                  return call->Fail("Quick links must be http(s) addresses: " + url);
                }
                Value i = wd::Obj();
                wd::SetMember(&i, "id", wd::Str(wd::RandomId()));
                wd::SetMember(&i, "url", wd::Str(url));
                wd::SetMember(&i, "title", wd::Str(l->GetString("title")));
                wd::SetMember(&i, "icon", wd::Str(""));
                items.array.push_back(std::move(i));
              }
              wd::SetMember(&cfg, "icons", wd::Bool(true));
              wd::SetMember(&cfg, "items", std::move(items));
            } else if (type == "countdown") {
              const std::string target = call->String("target");
              if (!target.empty() && !wd::IsDueDate(target.substr(0, 10))) {
                return call->Fail("target must be YYYY-MM-DD or YYYY-MM-DDTHH:MM.");
              }
              wd::SetMember(&cfg, "label", wd::Str(call->String("label")));
              wd::SetMember(&cfg, "target", wd::Str(target));
            }
            EditDoc(
                call, call->String("document_id"), "dashboard",
                [type, title, cfg](Value* data, const std::string&) {
                  return wd::DashboardAddWidget(data, type, title, cfg, wd::RandomId);
                },
                [call](wd::Result r) { Saved(call, "widget_id", r); });
          },
  });

  // ---- Pomodoro

  r.Add({
      .name = "pomodoro_status",
      .title = "Pomodoro timer status",
      .description = "A Pomodoro timer's state: phase (focus | short | long break), state (idle | running | "
                     "paused), remaining_seconds, task, its settings (minutes) and today's focus sessions. "
                     "document_id: which timer (default: the one in use, like the Quick Wheel's Focus).",
      .input_schema = std::string(R"({"type":"object","properties":{"document_id":)") + kDocId + "}}",
      .risk = Risk::kRead,
      .group = "workspace",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            PickTimer(call, [call](std::string id, std::string error) {
              if (!error.empty()) return call->Fail(error);
              CefRefPtr<CefDictionaryValue> a = CefDictionaryValue::Create();
              a->SetString("id", id);
              call->Bridge("workspace.get", a, [call, id](BridgeResult res) {
                if (!res.ok) return FailWith(call, "Reading the timer", res);
                std::optional<Value> doc = tooljson::Parse(res.json);
                if (!doc || tools::GetString(*doc, "kind") != "pomodoro") return call->Fail("That is not a Pomodoro timer.");
                Value data;
                if (const Value* d = doc->Find("data")) data = *d;
                Value out = MetaView(*doc);
                out.object.emplace_back("timer", wd::PomodoroView(data, NowMs(), DayStartMs()));
                call->Reply(tools::JsonResult(out));
              });
            });
          },
      .idempotent = true,
  });

  r.Add({
      .name = "pomodoro_control",
      .title = "Start, pause or skip the Pomodoro",
      .description =
          "Controls a Pomodoro timer: start, pause, toggle (start or pause), skip (end the phase now) or reset. "
          "The timer's page applies it (with its sound); with no open tab the timer opens in a background tab. "
          "document_id: which timer (default: the one in use).",
      .input_schema = std::string(R"({"type":"object","properties":{"document_id":)") + kDocId +
                      R"(,"action":{"type":"string","enum":["start","pause","toggle","skip","reset"]}},"required":["action"]})",
      .risk = Risk::kAct,
      .group = "workspace",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            PickTimer(call, [call](std::string id, std::string error) {
              if (!error.empty()) return call->Fail(error);
              CefRefPtr<CefDictionaryValue> a = CefDictionaryValue::Create();
              a->SetString("id", id);
              call->Bridge("workspace.get", a, [call, id](BridgeResult res) {
                if (!res.ok) return FailWith(call, "Reading the timer", res);
                std::optional<Value> doc = tooljson::Parse(res.json);
                if (!doc || tools::GetString(*doc, "kind") != "pomodoro") return call->Fail("That is not a Pomodoro timer.");
                Value data;
                if (const Value* d = doc->Find("data")) data = *d;
                const Value view = wd::PomodoroView(data, NowMs(), DayStartMs());
                PomodoroAct(call, id, tools::GetString(view, "state"), call->String("action"));
              });
            });
          },
  });
}

VEYRA_AGENT_TOOLS(170, RegisterWorkspaceTools);

}  // namespace
}  // namespace veyra::agent
