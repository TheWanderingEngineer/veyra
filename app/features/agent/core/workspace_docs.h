// Agent edits of workspace documents (WRK-*; tools in app/features/agent/tools_workspace.cc): Kanban boards, mind
// maps, dashboards, and a readable view of every kind, on the document's JSON data. CEF-free; unit tested in
// tests/unit/agent_tools_test.cc.
//
// The pages own their schemas (ui/src/pages/<kind>/); these functions write exactly what the pages write
// (kanban board.ts addCard / updateCard / archiveCard, mindmap map.ts addChild, dashboard model.ts SPECS) and
// leave everything they do not understand untouched, so a page that loads the result sees its own format. An
// empty document (a new one the page never opened) gets the page's own starting content first (newBoard /
// newMap).

#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "app/features/agent/core/json_write.h"

namespace veyra::agent::workspace_docs {

using json::Value;

// New ids: [a-z0-9]{8} (random). Tests pass their own.
using IdFn = std::function<std::string()>;
std::string RandomId();

struct Result {
  bool ok = false;
  std::string error;  // for the agent, when !ok
  std::string id;     // the new / changed item
};

// Value helpers (objects keep member order).
Value Str(std::string s);
Value Num(int64_t n);
Value Bool(bool b);
Value Obj();
Value Arr();
Value* Member(Value* obj, std::string_view key);  // null if absent or |obj| is not an object
void SetMember(Value* obj, std::string_view key, Value v);

// ------------------------------------------------------------------ Kanban (data v2)

inline constexpr const char* kPriorityNames[] = {"none", "low", "medium", "high", "urgent"};
// "none".."urgent" or "0".."4" -> 0..4; nullopt otherwise.
std::optional<int> ParsePriority(std::string_view s);
// "YYYY-MM-DD" (a real date) or "".
bool IsDueDate(std::string_view s);

// A board with columns (the page's newBoard: To do, Doing (blue), Done (green)) if |data| has none.
void EnsureBoard(Value* data, const IdFn& ids);

// The column named by |column|: its id, or its title (case-insensitive); "" = the first column.
std::string FindColumn(const Value& board, std::string_view column);

struct CardFields {
  std::optional<std::string> title, desc, due, color;
  std::optional<int> prio;
  std::optional<std::vector<std::string>> labels;  // label names; unknown names are created
};
Result KanbanAddCard(Value* board, std::string_view column, const CardFields& f, int index, int64_t now_ms,
                     const IdFn& ids);
Result KanbanUpdateCard(Value* board, std::string_view card_id, const CardFields& f, const IdFn& ids);
// Moves a card (also an archived one) to |column| at |index| (-1: end).
Result KanbanMoveCard(Value* board, std::string_view card_id, std::string_view column, int index);
Result KanbanArchiveCard(Value* board, std::string_view card_id);
Result KanbanAddCheck(Value* board, std::string_view card_id, std::string_view text, const IdFn& ids);
// |check| is the item's id or its text (case-insensitive).
Result KanbanSetCheck(Value* board, std::string_view card_id, std::string_view check, bool done);
// The board for an agent: {columns: [{id, title, wip?, cards: [{id, title, desc?, priority, due?, labels,
// checklist: [{id, text, done}], done_checks, total_checks}]}], labels: [...], archived: [{id, title, column}]}.
Value KanbanView(const Value& board);

// ------------------------------------------------------------------ Mind map (data v1)

// A map with one root topic (|title|) if |data| has no nodes.
void EnsureMap(Value* data, std::string_view title, const IdFn& ids);
// Adds a topic under |parent| (a node id or a topic's text, case-insensitive; "" = the central topic).
Result MindmapAddTopic(Value* map, std::string_view parent, std::string_view text, std::string_view note,
                       const IdFn& ids);
// The map as a tree: {id, text, note?, children: [...]} from the root (at most |max_nodes|).
Value MindmapView(const Value& map, size_t max_nodes = 3000);

// ------------------------------------------------------------------ Dashboard (data v1)

// Widget kinds and their default size (model.ts SPECS).
struct WidgetSpec {
  const char* type;
  const char* name;
  int w, h;
};
const std::vector<WidgetSpec>& WidgetSpecs();
const WidgetSpec* FindWidgetSpec(std::string_view type);
// Adds a widget of |type| at the first free place of the 12-column grid (top to bottom, left to right).
Result DashboardAddWidget(Value* data, std::string_view type, std::string_view title, Value cfg, const IdFn& ids);
// {widgets: [{id, type, name, title, x, y, w, h, config}]} (the widgets' caches are left out).
Value DashboardView(const Value& data);
// Notes text -> the notes widget's HTML subset (paragraphs, line breaks; text escaped).
std::string NotesHtml(std::string_view text);

// ------------------------------------------------------------------ Pomodoro (data v1, read only)

// {phase, state, remaining_seconds, phase_minutes, task, cycle, settings: {focus, short, long, every},
//  today: {focus_sessions, focus_minutes}}.
// Canvas (ui/src/pages/canvas/model.ts): read only. {objects, by_type: {text: n, ...}, texts: [{id, type, text}]}
// (the plain text of text boxes, stickies and shapes, at most |max_texts|).
Value CanvasView(const Value& data, size_t max_texts = 500);

Value PomodoroView(const Value& data, int64_t now_ms, int64_t day_start_ms);

}  // namespace veyra::agent::workspace_docs
