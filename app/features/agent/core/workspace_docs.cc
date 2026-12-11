#include "app/features/agent/core/workspace_docs.h"

#include <algorithm>
#include <cctype>
#include <random>
#include <set>

namespace veyra::agent::workspace_docs {
namespace {

using T = Value::Type;

// Limits of the pages (kanban board.ts LIMITS, mindmap map.ts LIMITS, dashboard model.ts).
constexpr size_t kKanbanTitle = 500, kKanbanDesc = 20000, kKanbanChecks = 200, kKanbanCards = 5000,
                 kKanbanLabels = 40, kKanbanLabel = 40;
constexpr size_t kMapNodes = 3000, kMapText = 1000, kMapNote = 10000;
constexpr int kGridColumns = 12;
constexpr size_t kMaxWidgets = 60;

std::string Lower(std::string_view s) {
  std::string out(s);
  for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

// Cuts to |max| UTF-16-ish characters; we cut bytes without splitting a sequence (close enough to the page's
// String.slice, which the page applies again when it loads).
std::string Cut(std::string_view s, size_t max) {
  std::string out(s);
  json::TruncateUtf8(&out, max);
  return out;
}

std::string Trim(std::string_view s) {
  size_t a = 0, b = s.size();
  while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
  while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
  return std::string(s.substr(a, b - a));
}

const Value* CMember(const Value& obj, std::string_view key) { return obj.is_object() ? obj.Find(key) : nullptr; }

std::string StrOf(const Value* v) { return v && v->is_string() ? v->string : std::string(); }
int64_t IntOf(const Value* v, int64_t fallback = 0) {
  if (!v || v->type != T::kNumber) return fallback;
  return v->integer ? *v->integer : static_cast<int64_t>(v->number);
}
bool BoolOf(const Value* v) { return v && v->is_bool() && v->boolean; }

bool IsTone(std::string_view s) {
  static const char* kTones[] = {"yellow", "orange", "pink", "purple", "blue", "teal", "green", "grey"};
  for (const char* t : kTones) {
    if (s == t) return true;
  }
  if (s.size() != 7 || s[0] != '#') return false;
  for (size_t i = 1; i < 7; ++i) {
    if (!std::isxdigit(static_cast<unsigned char>(s[i]))) return false;
  }
  return true;
}

std::string UniqueId(const IdFn& ids, const std::function<bool(const std::string&)>& taken) {
  for (int i = 0; i < 1000; ++i) {
    std::string id = ids();
    if (!taken(id)) return id;
  }
  return ids();
}

// ---- Kanban helpers

Value* Cards(Value* board) { return Member(board, "cards"); }
Value* Columns(Value* board) { return Member(board, "columns"); }

bool KanbanTaken(Value* board, const std::string& id) {
  if (Value* cards = Cards(board); cards && cards->Find(id)) return true;
  if (Value* cols = Columns(board)) {
    for (const Value& c : cols->array) {
      if (StrOf(CMember(c, "id")) == id) return true;
    }
  }
  if (Value* labels = Member(board, "labels"); labels && labels->type == T::kArray) {
    for (const Value& l : labels->array) {
      if (StrOf(CMember(l, "id")) == id) return true;
    }
  }
  return false;
}

Value* ColumnById(Value* board, std::string_view id) {
  Value* cols = Columns(board);
  if (!cols || cols->type != T::kArray) return nullptr;
  for (Value& c : cols->array) {
    if (StrOf(CMember(c, "id")) == id) return &c;
  }
  return nullptr;
}

// Removes |card_id| from every column's list and from the archive; returns the column it was in ("" if archived
// or nowhere).
std::string Detach(Value* board, std::string_view card_id) {
  std::string from;
  if (Value* cols = Columns(board); cols && cols->type == T::kArray) {
    for (Value& c : cols->array) {
      Value* list = Member(&c, "cards");
      if (!list || list->type != T::kArray) continue;
      auto& a = list->array;
      const auto it = std::find_if(a.begin(), a.end(), [&](const Value& v) { return v.is_string() && v.string == card_id; });
      if (it != a.end()) {
        a.erase(it);
        from = StrOf(CMember(c, "id"));
      }
    }
  }
  if (Value* archive = Member(board, "archive"); archive && archive->type == T::kArray) {
    auto& a = archive->array;
    a.erase(std::remove_if(a.begin(), a.end(), [&](const Value& v) { return v.is_string() && v.string == card_id; }),
            a.end());
  }
  return from;
}

void InsertAt(Value* list, Value v, int index) {
  auto& a = list->array;
  const size_t at = index < 0 || static_cast<size_t>(index) > a.size() ? a.size() : static_cast<size_t>(index);
  a.insert(a.begin() + static_cast<std::ptrdiff_t>(at), std::move(v));
}

// Label names -> ids (creating labels for unknown names, grey, like the page's label editor would).
std::vector<std::string> LabelIds(Value* board, const std::vector<std::string>& names, const IdFn& ids) {
  Value* labels = Member(board, "labels");
  if (!labels || labels->type != T::kArray) {
    SetMember(board, "labels", Arr());
    labels = Member(board, "labels");
  }
  std::vector<std::string> out;
  for (const std::string& raw : names) {
    const std::string name = Cut(Trim(raw), kKanbanLabel);
    if (name.empty()) continue;
    std::string id;
    for (const Value& l : labels->array) {
      if (Lower(StrOf(CMember(l, "name"))) == Lower(name)) id = StrOf(CMember(l, "id"));
    }
    if (id.empty() && labels->array.size() < kKanbanLabels) {
      id = UniqueId(ids, [&](const std::string& x) { return KanbanTaken(board, x); });
      Value l = Obj();
      SetMember(&l, "id", Str(id));
      SetMember(&l, "name", Str(name));
      SetMember(&l, "color", Str("grey"));
      labels->array.push_back(std::move(l));
    }
    if (!id.empty() && std::find(out.begin(), out.end(), id) == out.end()) out.push_back(id);
  }
  return out;
}

std::string ApplyCard(Value* board, Value* card, const CardFields& f, const IdFn& ids) {
  if (f.title) {
    const std::string t = Cut(Trim(*f.title), kKanbanTitle);
    if (t.empty()) return "The card title is empty.";
    SetMember(card, "title", Str(t));
  }
  if (f.desc) SetMember(card, "desc", Str(Cut(*f.desc, kKanbanDesc)));
  if (f.due) {
    if (!f.due->empty() && !IsDueDate(*f.due)) return "due must be a date YYYY-MM-DD, or \"\" to clear it.";
    SetMember(card, "due", Str(*f.due));
  }
  if (f.color) {
    if (!f.color->empty() && !IsTone(*f.color)) {
      return "color must be yellow, orange, pink, purple, blue, teal, green, grey, #rrggbb, or \"\".";
    }
    SetMember(card, "color", Str(*f.color));
  }
  if (f.prio) {
    if (*f.prio < 0 || *f.prio > 4) return "priority must be none, low, medium, high or urgent.";
    SetMember(card, "prio", Num(*f.prio));
  }
  if (f.labels) {
    Value list = Arr();
    for (const std::string& id : LabelIds(board, *f.labels, ids)) list.array.push_back(Str(id));
    SetMember(card, "labels", std::move(list));
  }
  return {};
}

// ---- Mind map helpers

Value* Nodes(Value* map) { return Member(map, "nodes"); }

std::string ParentOf(const Value& map, std::string_view id) {
  const Value* nodes = CMember(map, "nodes");
  if (!nodes || !nodes->is_object()) return {};
  for (const auto& [key, n] : nodes->object) {
    const Value* kids = CMember(n, "kids");
    if (!kids || kids->type != T::kArray) continue;
    for (const Value& k : kids->array) {
      if (k.is_string() && k.string == id) return key;
    }
  }
  return {};
}

void MapViewInto(const Value& nodes, const std::string& id, Value* out, size_t* budget, int depth,
                 std::set<std::string>* seen) {
  const Value* n = nodes.Find(id);
  if (!n || !n->is_object() || *budget == 0 || depth > 64 || seen->count(id)) return;
  seen->insert(id);
  --*budget;
  Value v = Obj();
  SetMember(&v, "id", Str(id));
  SetMember(&v, "text", Str(StrOf(CMember(*n, "text"))));
  if (const std::string note = StrOf(CMember(*n, "note")); !note.empty()) SetMember(&v, "note", Str(note));
  Value children = Arr();
  if (const Value* kids = CMember(*n, "kids"); kids && kids->type == T::kArray) {
    for (const Value& k : kids->array) {
      if (k.is_string()) MapViewInto(nodes, k.string, &children, budget, depth + 1, seen);
    }
  }
  if (!children.array.empty()) SetMember(&v, "children", std::move(children));
  out->array.push_back(std::move(v));
}

std::string Escape(std::string_view s) {
  std::string out;
  for (char c : s) {
    switch (c) {
      case '&': out += "&amp;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      default: out.push_back(c);
    }
  }
  return out;
}

}  // namespace

std::string RandomId() {
  static std::mt19937_64 rng{std::random_device{}()};
  static const char kChars[] = "abcdefghijklmnopqrstuvwxyz0123456789";
  std::string id;
  for (int i = 0; i < 8; ++i) id.push_back(kChars[rng() % 36]);
  return id;
}

Value Str(std::string s) {
  Value v;
  v.type = T::kString;
  v.string = std::move(s);
  return v;
}
Value Num(int64_t n) {
  Value v;
  v.type = T::kNumber;
  v.number = static_cast<double>(n);
  v.integer = n;
  return v;
}
Value Bool(bool b) {
  Value v;
  v.type = T::kBool;
  v.boolean = b;
  return v;
}
Value Obj() {
  Value v;
  v.type = T::kObject;
  return v;
}
Value Arr() {
  Value v;
  v.type = T::kArray;
  return v;
}

Value* Member(Value* obj, std::string_view key) {
  if (!obj || !obj->is_object()) return nullptr;
  for (auto& [k, v] : obj->object) {
    if (k == key) return &v;
  }
  return nullptr;
}

void SetMember(Value* obj, std::string_view key, Value v) {
  if (!obj) return;
  if (!obj->is_object()) *obj = Obj();
  if (Value* m = Member(obj, key)) {
    *m = std::move(v);
    return;
  }
  obj->object.emplace_back(std::string(key), std::move(v));
}

// ------------------------------------------------------------------ Kanban

std::optional<int> ParsePriority(std::string_view s) {
  const std::string l = Lower(Trim(s));
  for (int i = 0; i < 5; ++i) {
    if (l == kPriorityNames[i] || l == std::to_string(i)) return i;
  }
  return std::nullopt;
}

bool IsDueDate(std::string_view s) {
  if (s.size() != 10 || s[4] != '-' || s[7] != '-') return false;
  for (size_t i : {0u, 1u, 2u, 3u, 5u, 6u, 8u, 9u}) {
    if (!std::isdigit(static_cast<unsigned char>(s[i]))) return false;
  }
  const int y = std::stoi(std::string(s.substr(0, 4)));
  const int m = std::stoi(std::string(s.substr(5, 2)));
  const int d = std::stoi(std::string(s.substr(8, 2)));
  if (m < 1 || m > 12 || d < 1) return false;
  static const int kDays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  const bool leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
  return d <= kDays[m - 1] + (m == 2 && leap ? 1 : 0);
}

void EnsureBoard(Value* data, const IdFn& ids) {
  if (!data->is_object()) *data = Obj();
  if (Value* cols = Columns(data); cols && cols->type == T::kArray) {
    // Make sure the other members the edits need exist.
    if (!Cards(data) || !Cards(data)->is_object()) SetMember(data, "cards", Obj());
    if (!Member(data, "archive") || Member(data, "archive")->type != T::kArray) SetMember(data, "archive", Arr());
    if (!Member(data, "labels") || Member(data, "labels")->type != T::kArray) SetMember(data, "labels", Arr());
    return;
  }
  // The page's newBoard().
  Value board = Obj();
  SetMember(&board, "v", Num(2));
  Value cols = Arr();
  std::set<std::string> used;
  const std::pair<const char*, const char*> kCols[] = {{"To do", ""}, {"Doing", "blue"}, {"Done", "green"}};
  for (const auto& [title, color] : kCols) {
    const std::string id = UniqueId(ids, [&](const std::string& x) { return used.count(x) > 0; });
    used.insert(id);
    Value c = Obj();
    SetMember(&c, "id", Str(id));
    SetMember(&c, "title", Str(title));
    SetMember(&c, "color", Str(color));
    SetMember(&c, "wip", Num(0));
    SetMember(&c, "collapsed", Bool(false));
    SetMember(&c, "cards", Arr());
    cols.array.push_back(std::move(c));
  }
  SetMember(&board, "columns", std::move(cols));
  SetMember(&board, "cards", Obj());
  SetMember(&board, "labels", Arr());
  SetMember(&board, "archive", Arr());
  *data = std::move(board);
}

std::string FindColumn(const Value& board, std::string_view column) {
  const Value* cols = CMember(board, "columns");
  if (!cols || cols->type != T::kArray || cols->array.empty()) return {};
  if (Trim(column).empty()) return StrOf(CMember(cols->array.front(), "id"));
  for (const Value& c : cols->array) {
    if (StrOf(CMember(c, "id")) == column) return std::string(column);
  }
  const std::string want = Lower(Trim(column));
  for (const Value& c : cols->array) {
    if (Lower(Trim(StrOf(CMember(c, "title")))) == want) return StrOf(CMember(c, "id"));
  }
  return {};
}

Result KanbanAddCard(Value* board, std::string_view column, const CardFields& f, int index, int64_t now_ms,
                     const IdFn& ids) {
  Result r;
  const std::string col_id = FindColumn(*board, column);
  Value* col = ColumnById(board, col_id);
  if (!col) {
    r.error = "No column \"" + std::string(column) + "\" on this board (use a column id or title from read_document).";
    return r;
  }
  if (!f.title || Trim(*f.title).empty()) {
    r.error = "A card needs a title.";
    return r;
  }
  Value* cards = Cards(board);
  if (!cards || !cards->is_object()) {
    SetMember(board, "cards", Obj());
    cards = Cards(board);
  }
  if (cards->object.size() >= kKanbanCards) {
    r.error = "The board is full (5000 cards).";
    return r;
  }
  const std::string id = UniqueId(ids, [&](const std::string& x) { return KanbanTaken(board, x); });
  Value card = Obj();
  SetMember(&card, "id", Str(id));
  SetMember(&card, "title", Str(""));
  SetMember(&card, "desc", Str(""));
  SetMember(&card, "color", Str(""));
  SetMember(&card, "labels", Arr());
  SetMember(&card, "due", Str(""));
  SetMember(&card, "prio", Num(0));
  SetMember(&card, "checks", Arr());
  SetMember(&card, "open", Bool(false));
  SetMember(&card, "created", Num(now_ms));
  if (std::string e = ApplyCard(board, &card, f, ids); !e.empty()) {
    r.error = e;
    return r;
  }
  // ApplyCard may have added labels (the board's members can move): look the containers up again.
  SetMember(Cards(board), id, std::move(card));
  col = ColumnById(board, col_id);
  Value* list = Member(col, "cards");
  if (!list || list->type != T::kArray) {
    SetMember(col, "cards", Arr());
    list = Member(col, "cards");
  }
  InsertAt(list, Str(id), index);
  r.ok = true;
  r.id = id;
  return r;
}

Result KanbanUpdateCard(Value* board, std::string_view card_id, const CardFields& f, const IdFn& ids) {
  Result r;
  Value* card = Member(Cards(board), card_id);
  if (!card || !card->is_object()) {
    r.error = "No card " + std::string(card_id) + " on this board.";
    return r;
  }
  Value copy = *card;
  if (std::string e = ApplyCard(board, &copy, f, ids); !e.empty()) {
    r.error = e;
    return r;
  }
  *Member(Cards(board), card_id) = std::move(copy);
  r.ok = true;
  r.id = std::string(card_id);
  return r;
}

Result KanbanMoveCard(Value* board, std::string_view card_id, std::string_view column, int index) {
  Result r;
  Value* card = Member(Cards(board), card_id);
  const std::string col_id = FindColumn(*board, column);
  Value* col = ColumnById(board, col_id);
  if (!card) {
    r.error = "No card " + std::string(card_id) + " on this board.";
    return r;
  }
  if (!col || Trim(column).empty()) {
    r.error = "No column \"" + std::string(column) + "\" on this board.";
    return r;
  }
  Detach(board, card_id);
  // An archived card keeps "col" (where it came from); a card in a column has none.
  if (card->is_object()) {
    auto& o = card->object;
    o.erase(std::remove_if(o.begin(), o.end(), [](const auto& kv) { return kv.first == "col"; }), o.end());
  }
  Value* list = Member(col, "cards");
  if (!list || list->type != T::kArray) {
    SetMember(col, "cards", Arr());
    list = Member(col, "cards");
  }
  InsertAt(list, Str(std::string(card_id)), index);
  r.ok = true;
  r.id = std::string(card_id);
  return r;
}

Result KanbanArchiveCard(Value* board, std::string_view card_id) {
  Result r;
  Value* card = Member(Cards(board), card_id);
  if (!card) {
    r.error = "No card " + std::string(card_id) + " on this board.";
    return r;
  }
  const std::string from = Detach(board, card_id);
  if (from.empty()) {
    r.error = "That card is already archived.";
    // Put it back in the archive (Detach took it out).
    InsertAt(Member(board, "archive"), Str(std::string(card_id)), 0);
    return r;
  }
  SetMember(card, "col", Str(from));
  InsertAt(Member(board, "archive"), Str(std::string(card_id)), 0);
  r.ok = true;
  r.id = std::string(card_id);
  return r;
}

Result KanbanAddCheck(Value* board, std::string_view card_id, std::string_view text, const IdFn& ids) {
  Result r;
  Value* card = Member(Cards(board), card_id);
  if (!card) {
    r.error = "No card " + std::string(card_id) + " on this board.";
    return r;
  }
  const std::string t = Cut(Trim(text), kKanbanTitle);
  if (t.empty()) {
    r.error = "The checklist item is empty.";
    return r;
  }
  Value* checks = Member(card, "checks");
  if (!checks || checks->type != T::kArray) {
    SetMember(card, "checks", Arr());
    checks = Member(card, "checks");
  }
  if (checks->array.size() >= kKanbanChecks) {
    r.error = "The card's checklist is full (200 items).";
    return r;
  }
  const std::string id = UniqueId(ids, [&](const std::string& x) {
    for (const Value& c : checks->array) {
      if (StrOf(CMember(c, "id")) == x) return true;
    }
    return false;
  });
  Value c = Obj();
  SetMember(&c, "id", Str(id));
  SetMember(&c, "text", Str(t));
  SetMember(&c, "done", Bool(false));
  checks->array.push_back(std::move(c));
  r.ok = true;
  r.id = id;
  return r;
}

Result KanbanSetCheck(Value* board, std::string_view card_id, std::string_view check, bool done) {
  Result r;
  Value* card = Member(Cards(board), card_id);
  Value* checks = card ? Member(card, "checks") : nullptr;
  if (!checks || checks->type != T::kArray) {
    r.error = card ? "That card has no checklist." : "No card " + std::string(card_id) + " on this board.";
    return r;
  }
  Value* hit = nullptr;
  for (Value& c : checks->array) {
    if (StrOf(CMember(c, "id")) == check) hit = &c;
  }
  if (!hit) {
    for (Value& c : checks->array) {
      if (!hit && Lower(Trim(StrOf(CMember(c, "text")))) == Lower(Trim(check))) hit = &c;
    }
  }
  if (!hit) {
    r.error = "No checklist item \"" + std::string(check) + "\" on that card.";
    return r;
  }
  SetMember(hit, "done", Bool(done));
  r.ok = true;
  r.id = StrOf(CMember(*hit, "id"));
  return r;
}

Value KanbanView(const Value& board) {
  Value out = Obj();
  const Value* cards = CMember(board, "cards");
  std::vector<std::pair<std::string, std::string>> label_names;
  Value labels = Arr();
  if (const Value* ls = CMember(board, "labels"); ls && ls->type == T::kArray) {
    for (const Value& l : ls->array) {
      label_names.emplace_back(StrOf(CMember(l, "id")), StrOf(CMember(l, "name")));
      Value lv = Obj();
      SetMember(&lv, "name", Str(StrOf(CMember(l, "name"))));
      SetMember(&lv, "color", Str(StrOf(CMember(l, "color"))));
      labels.array.push_back(std::move(lv));
    }
  }
  auto card_view = [&](const std::string& id) {
    Value v = Obj();
    const Value* c = cards ? cards->Find(id) : nullptr;
    SetMember(&v, "id", Str(id));
    if (!c) return v;
    SetMember(&v, "title", Str(StrOf(CMember(*c, "title"))));
    if (const std::string d = StrOf(CMember(*c, "desc")); !d.empty()) SetMember(&v, "desc", Str(d));
    const int64_t p = std::clamp<int64_t>(IntOf(CMember(*c, "prio")), 0, 4);
    SetMember(&v, "priority", Str(kPriorityNames[p]));
    if (const std::string due = StrOf(CMember(*c, "due")); !due.empty()) SetMember(&v, "due", Str(due));
    if (const std::string color = StrOf(CMember(*c, "color")); !color.empty()) SetMember(&v, "color", Str(color));
    Value lv = Arr();
    if (const Value* ls = CMember(*c, "labels"); ls && ls->type == T::kArray) {
      for (const Value& l : ls->array) {
        for (const auto& [lid, name] : label_names) {
          if (l.is_string() && l.string == lid) lv.array.push_back(Str(name));
        }
      }
    }
    if (!lv.array.empty()) SetMember(&v, "labels", std::move(lv));
    int done = 0, total = 0;
    Value checks = Arr();
    if (const Value* cs = CMember(*c, "checks"); cs && cs->type == T::kArray) {
      for (const Value& x : cs->array) {
        Value cv = Obj();
        SetMember(&cv, "id", Str(StrOf(CMember(x, "id"))));
        SetMember(&cv, "text", Str(StrOf(CMember(x, "text"))));
        SetMember(&cv, "done", Bool(BoolOf(CMember(x, "done"))));
        checks.array.push_back(std::move(cv));
        ++total;
        if (BoolOf(CMember(x, "done"))) ++done;
      }
    }
    if (total) {
      SetMember(&v, "checklist", std::move(checks));
      SetMember(&v, "done_checks", Num(done));
      SetMember(&v, "total_checks", Num(total));
    }
    return v;
  };
  Value cols = Arr();
  if (const Value* cs = CMember(board, "columns"); cs && cs->type == T::kArray) {
    for (const Value& c : cs->array) {
      Value cv = Obj();
      SetMember(&cv, "id", Str(StrOf(CMember(c, "id"))));
      SetMember(&cv, "title", Str(StrOf(CMember(c, "title"))));
      if (const int64_t wip = IntOf(CMember(c, "wip")); wip > 0) SetMember(&cv, "wip_limit", Num(wip));
      Value list = Arr();
      if (const Value* ids = CMember(c, "cards"); ids && ids->type == T::kArray) {
        for (const Value& id : ids->array) {
          if (id.is_string()) list.array.push_back(card_view(id.string));
        }
      }
      SetMember(&cv, "cards", std::move(list));
      cols.array.push_back(std::move(cv));
    }
  }
  SetMember(&out, "columns", std::move(cols));
  SetMember(&out, "labels", std::move(labels));
  Value archived = Arr();
  if (const Value* a = CMember(board, "archive"); a && a->type == T::kArray) {
    for (const Value& id : a->array) {
      if (!id.is_string()) continue;
      const Value* c = cards ? cards->Find(id.string) : nullptr;
      Value v = Obj();
      SetMember(&v, "id", Str(id.string));
      SetMember(&v, "title", Str(c ? StrOf(CMember(*c, "title")) : ""));
      archived.array.push_back(std::move(v));
    }
  }
  SetMember(&out, "archived", std::move(archived));
  return out;
}

// ------------------------------------------------------------------ Mind map

void EnsureMap(Value* data, std::string_view title, const IdFn& ids) {
  if (data->is_object()) {
    const Value* nodes = CMember(*data, "nodes");
    const std::string root = StrOf(CMember(*data, "root"));
    if (nodes && nodes->is_object() && !root.empty() && nodes->Find(root)) return;
  }
  const std::string id = ids();
  Value node = Obj();
  SetMember(&node, "id", Str(id));
  SetMember(&node, "text", Str(Cut(Trim(title).empty() ? std::string("Central idea") : Trim(title), kMapText)));
  SetMember(&node, "kids", Arr());
  SetMember(&node, "fold", Bool(false));
  SetMember(&node, "color", Str(""));
  SetMember(&node, "note", Str(""));
  SetMember(&node, "side", Str(""));
  Value nodes = Obj();
  SetMember(&nodes, id, std::move(node));
  Value map = Obj();
  SetMember(&map, "v", Num(1));
  SetMember(&map, "root", Str(id));
  SetMember(&map, "nodes", std::move(nodes));
  *data = std::move(map);
}

Result MindmapAddTopic(Value* map, std::string_view parent, std::string_view text, std::string_view note,
                       const IdFn& ids) {
  Result r;
  Value* nodes = Nodes(map);
  const std::string root = StrOf(CMember(*map, "root"));
  if (!nodes || !nodes->is_object()) {
    r.error = "This mind map has no topics.";
    return r;
  }
  std::string pid = Trim(parent).empty() ? root : std::string(parent);
  if (!nodes->Find(pid)) {
    const std::string want = Lower(Trim(parent));
    pid.clear();
    for (const auto& [key, n] : nodes->object) {
      if (Lower(Trim(StrOf(CMember(n, "text")))) == want) {
        pid = key;
        break;
      }
    }
  }
  Value* p = pid.empty() ? nullptr : Member(nodes, pid);
  if (!p) {
    r.error = "No topic \"" + std::string(parent) + "\" in this map (use a topic id or its exact text).";
    return r;
  }
  if (nodes->object.size() >= kMapNodes) {
    r.error = "The mind map is full (3000 topics).";
    return r;
  }
  const std::string t = Cut(Trim(text), kMapText);
  if (t.empty()) {
    r.error = "The topic text is empty.";
    return r;
  }
  const std::string id = UniqueId(ids, [&](const std::string& x) { return nodes->Find(x) != nullptr; });
  Value node = Obj();
  SetMember(&node, "id", Str(id));
  SetMember(&node, "text", Str(t));
  SetMember(&node, "kids", Arr());
  SetMember(&node, "fold", Bool(false));
  SetMember(&node, "color", Str(""));
  SetMember(&node, "note", Str(Cut(note, kMapNote)));
  SetMember(&node, "side", Str(""));
  p = Member(nodes, pid);
  Value* kids = Member(p, "kids");
  if (!kids || kids->type != T::kArray) {
    SetMember(p, "kids", Arr());
    kids = Member(p, "kids");
  }
  kids->array.push_back(Str(id));
  SetMember(p, "fold", Bool(false));  // The page unfolds a parent that gets a child.
  SetMember(nodes, id, std::move(node));
  r.ok = true;
  r.id = id;
  return r;
}

Value MindmapView(const Value& map, size_t max_nodes) {
  Value out = Obj();
  const Value* nodes = CMember(map, "nodes");
  const std::string root = StrOf(CMember(map, "root"));
  Value tree = Arr();
  if (nodes && nodes->is_object() && !root.empty()) {
    size_t budget = max_nodes;
    std::set<std::string> seen;
    MapViewInto(*nodes, root, &tree, &budget, 0, &seen);
  }
  if (!tree.array.empty()) {
    SetMember(&out, "root", std::move(tree.array.front()));
  } else {
    SetMember(&out, "root", Value());
  }
  SetMember(&out, "topics", Num(nodes && nodes->is_object() ? static_cast<int64_t>(nodes->object.size()) : 0));
  return out;
}

// ------------------------------------------------------------------ Dashboard

const std::vector<WidgetSpec>& WidgetSpecs() {
  static const std::vector<WidgetSpec> specs = {
      {"clock", "Clock", 3, 2},          {"calendar", "Calendar", 3, 4},     {"countdown", "Countdown", 3, 2},
      {"notes", "Notes", 4, 4},          {"todo", "To-do list", 3, 4},       {"links", "Quick links", 4, 2},
      {"watch", "Watch a page", 3, 2},   {"feed", "News feed", 4, 4},        {"json", "Live number", 3, 2},
      {"weather", "Weather", 4, 3},      {"currency", "Currencies", 3, 3},   {"crypto", "Crypto prices", 3, 3},
      {"meters", "Veyra right now", 4, 2}, {"readinglist", "Reading list", 4, 4},
  };
  return specs;
}

const WidgetSpec* FindWidgetSpec(std::string_view type) {
  for (const WidgetSpec& s : WidgetSpecs()) {
    if (type == s.type) return &s;
  }
  return nullptr;
}

Result DashboardAddWidget(Value* data, std::string_view type, std::string_view title, Value cfg, const IdFn& ids) {
  Result r;
  const WidgetSpec* spec = FindWidgetSpec(type);
  if (!spec) {
    r.error = "Unknown widget type \"" + std::string(type) + "\".";
    return r;
  }
  if (!data->is_object()) *data = Obj();
  if (!Member(data, "v")) SetMember(data, "v", Num(1));
  Value* widgets = Member(data, "widgets");
  if (!widgets || widgets->type != T::kArray) {
    SetMember(data, "widgets", Arr());
    widgets = Member(data, "widgets");
  }
  if (widgets->array.size() >= kMaxWidgets) {
    r.error = "The dashboard is full (60 widgets).";
    return r;
  }
  struct Box {
    int64_t x, y, w, h;
  };
  std::vector<Box> boxes;
  std::set<std::string> used;
  for (const Value& w : widgets->array) {
    boxes.push_back({IntOf(CMember(w, "x")), IntOf(CMember(w, "y")), IntOf(CMember(w, "w"), 1), IntOf(CMember(w, "h"), 1)});
    used.insert(StrOf(CMember(w, "id")));
  }
  auto free = [&](int64_t x, int64_t y) {
    for (const Box& b : boxes) {
      if (x < b.x + b.w && b.x < x + spec->w && y < b.y + b.h && b.y < y + spec->h) return false;
    }
    return true;
  };
  int64_t px = 0, py = 0;
  bool found = false;
  for (int64_t y = 0; y < 1000 && !found; ++y) {
    for (int64_t x = 0; x + spec->w <= kGridColumns; ++x) {
      if (free(x, y)) {
        px = x;
        py = y;
        found = true;
        break;
      }
    }
  }
  const std::string id = UniqueId(ids, [&](const std::string& x) { return used.count(x) > 0; });
  Value w = Obj();
  SetMember(&w, "id", Str(id));
  SetMember(&w, "type", Str(std::string(type)));
  SetMember(&w, "x", Num(px));
  SetMember(&w, "y", Num(py));
  SetMember(&w, "w", Num(spec->w));
  SetMember(&w, "h", Num(spec->h));
  SetMember(&w, "title", Str(Cut(Trim(title), 60)));
  SetMember(&w, "cfg", cfg.is_object() ? std::move(cfg) : Obj());
  SetMember(&w, "cache", Obj());
  widgets->array.push_back(std::move(w));
  r.ok = true;
  r.id = id;
  return r;
}

Value DashboardView(const Value& data) {
  Value out = Obj();
  Value list = Arr();
  if (const Value* ws = CMember(data, "widgets"); ws && ws->type == T::kArray) {
    for (const Value& w : ws->array) {
      Value v = Obj();
      const std::string type = StrOf(CMember(w, "type"));
      const WidgetSpec* spec = FindWidgetSpec(type);
      SetMember(&v, "id", Str(StrOf(CMember(w, "id"))));
      SetMember(&v, "type", Str(type));
      SetMember(&v, "name", Str(spec ? spec->name : "Unknown widget"));
      SetMember(&v, "title", Str(StrOf(CMember(w, "title"))));
      SetMember(&v, "x", Num(IntOf(CMember(w, "x"))));
      SetMember(&v, "y", Num(IntOf(CMember(w, "y"))));
      SetMember(&v, "w", Num(IntOf(CMember(w, "w"))));
      SetMember(&v, "h", Num(IntOf(CMember(w, "h"))));
      if (const Value* cfg = CMember(w, "cfg")) {
        Value c = *cfg;
        // Quick link icons are pictures (data: URLs): not useful as text.
        if (Value* items = Member(&c, "items"); items && items->type == T::kArray) {
          for (Value& i : items->array) {
            if (Value* icon = Member(&i, "icon"); icon && icon->is_string() && !icon->string.empty()) {
              *icon = Str("(picture)");
            }
          }
        }
        SetMember(&v, "config", std::move(c));
      }
      list.array.push_back(std::move(v));
    }
  }
  SetMember(&out, "widgets", std::move(list));
  return out;
}

std::string NotesHtml(std::string_view text) {
  std::string out;
  std::string para;
  size_t start = 0;
  std::vector<std::string> lines;
  for (size_t i = 0; i <= text.size(); ++i) {
    if (i == text.size() || text[i] == '\n') {
      std::string line(text.substr(start, i - start));
      if (!line.empty() && line.back() == '\r') line.pop_back();
      lines.push_back(line);
      start = i + 1;
    }
  }
  // Blank lines separate paragraphs; single newlines become <br>.
  std::vector<std::string> block;
  auto flush = [&]() {
    if (block.empty()) return;
    out += "<p>";
    for (size_t i = 0; i < block.size(); ++i) {
      if (i) out += "<br>";
      out += Escape(block[i]);
    }
    out += "</p>";
    block.clear();
  };
  for (const std::string& l : lines) {
    if (Trim(l).empty()) {
      flush();
    } else {
      block.push_back(l);
    }
  }
  flush();
  return out;
}

// ------------------------------------------------------------------ Canvas

Value CanvasView(const Value& data, size_t max_texts) {
  Value out = Obj();
  Value by_type = Obj();
  Value texts = Arr();
  int64_t count = 0;
  if (const Value* objs = CMember(data, "objects"); objs && objs->type == T::kArray) {
    for (const Value& o : objs->array) {
      const std::string type = StrOf(CMember(o, "type"));
      if (type.empty()) continue;
      ++count;
      Value* n = Member(&by_type, type);
      SetMember(&by_type, type, Num(n ? IntOf(n) + 1 : 1));
      const Value* rich = CMember(o, "text");
      if (!rich || rich->type != T::kArray || texts.array.size() >= max_texts) continue;
      std::string text;
      for (size_t bi = 0; bi < rich->array.size(); ++bi) {
        const Value& block = rich->array[bi];
        if (bi) text += "\n";
        if (const Value* runs = CMember(block, "r"); runs && runs->type == T::kArray) {
          for (const Value& r : runs->array) text += StrOf(CMember(r, "t"));
        }
      }
      if (Trim(text).empty()) continue;
      Value t = Obj();
      SetMember(&t, "id", Str(StrOf(CMember(o, "id"))));
      SetMember(&t, "type", Str(type));
      SetMember(&t, "text", Str(text));
      texts.array.push_back(std::move(t));
    }
  }
  SetMember(&out, "objects", Num(count));
  SetMember(&out, "by_type", std::move(by_type));
  SetMember(&out, "texts", std::move(texts));
  return out;
}

// ------------------------------------------------------------------ Pomodoro

Value PomodoroView(const Value& data, int64_t now_ms, int64_t day_start_ms) {
  const Value* settings = CMember(data, "settings");
  const Value* run = CMember(data, "run");
  auto setting = [&](const char* key, int64_t fallback, int64_t lo, int64_t hi) {
    return std::clamp<int64_t>(IntOf(settings ? CMember(*settings, key) : nullptr, fallback), lo, hi);
  };
  const int64_t focus = setting("focus", 25, 1, 180), shrt = setting("short", 5, 1, 60),
                lng = setting("long", 15, 1, 90), every = setting("every", 4, 2, 12);
  std::string phase = run ? StrOf(CMember(*run, "phase")) : "";
  if (phase != "focus" && phase != "short" && phase != "long") phase = "focus";
  std::string state = run ? StrOf(CMember(*run, "state")) : "";
  if (state != "running" && state != "paused") state = "idle";
  const int64_t minutes = phase == "focus" ? focus : phase == "short" ? shrt : lng;
  int64_t remaining = minutes * 60;
  if (state == "running") {
    const int64_t end = IntOf(run ? CMember(*run, "endMs") : nullptr);
    if (end <= 0) {
      state = "idle";
    } else {
      remaining = std::max<int64_t>(0, (end - now_ms + 999) / 1000);
    }
  } else if (state == "paused") {
    const int64_t left = IntOf(run ? CMember(*run, "leftMs") : nullptr);
    if (left <= 0) {
      state = "idle";
    } else {
      remaining = (left + 999) / 1000;
    }
  }
  Value out = Obj();
  SetMember(&out, "phase", Str(phase));
  SetMember(&out, "state", Str(state));
  SetMember(&out, "remaining_seconds", Num(remaining));
  SetMember(&out, "phase_minutes", Num(minutes));
  SetMember(&out, "task", Str(run ? StrOf(CMember(*run, "task")) : ""));
  SetMember(&out, "cycle", Num(run ? IntOf(CMember(*run, "cycle")) : 0));
  Value s = Obj();
  SetMember(&s, "focus", Num(focus));
  SetMember(&s, "short", Num(shrt));
  SetMember(&s, "long", Num(lng));
  SetMember(&s, "every", Num(every));
  SetMember(&out, "settings", std::move(s));
  int64_t sessions = 0, ms = 0;
  if (const Value* log = CMember(data, "log"); log && log->type == T::kArray) {
    for (const Value& e : log->array) {
      if (StrOf(CMember(e, "kind")) != "focus" || IntOf(CMember(e, "end")) < day_start_ms) continue;
      ms += IntOf(CMember(e, "ms"));
      if (BoolOf(CMember(e, "full"))) ++sessions;
    }
  }
  Value today = Obj();
  SetMember(&today, "focus_sessions", Num(sessions));
  SetMember(&today, "focus_minutes", Num(ms / 60000));
  SetMember(&out, "today", std::move(today));
  return out;
}

}  // namespace veyra::agent::workspace_docs
