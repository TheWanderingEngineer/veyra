#include "app/features/workspace/core/workspace_store.h"

#include <algorithm>
#include <random>

namespace veyra::workspace {
namespace {

const std::vector<db::Migration> kMigrations = {
    {1,
     "CREATE TABLE docs ("
     " id TEXT PRIMARY KEY,"
     " kind TEXT NOT NULL,"
     " title TEXT NOT NULL,"
     " created_ms INTEGER NOT NULL,"
     " modified_ms INTEGER NOT NULL,"
     " rev INTEGER NOT NULL DEFAULT 1,"
     " deleted_ms INTEGER NOT NULL DEFAULT 0,"
     " data TEXT NOT NULL DEFAULT '{}');"
     "CREATE INDEX docs_by_modified ON docs(deleted_ms, modified_ms DESC);"},
};

constexpr char kMetaColumns[] = "id, kind, title, created_ms, modified_ms, rev, deleted_ms";

struct KindRow {
  Kind kind;
  std::string_view name;
  std::string_view title;
};
constexpr KindRow kKindRows[] = {
    {Kind::kKanban, "kanban", "Kanban board"}, {Kind::kCanvas, "canvas", "Canvas"},
    {Kind::kMindmap, "mindmap", "Mind map"},   {Kind::kDashboard, "dashboard", "Dashboard"},
    {Kind::kPomodoro, "pomodoro", "Pomodoro"},
};

std::optional<DocMeta> ReadMeta(const db::Statement& s) {
  DocMeta m;
  m.id = s.ColumnText(0);
  const std::optional<Kind> kind = ParseKind(s.ColumnText(1));
  if (!kind) return std::nullopt;  // Written by a newer build: not shown here.
  m.kind = *kind;
  m.title = s.ColumnText(2);
  m.created_ms = s.ColumnInt64(3);
  m.modified_ms = s.ColumnInt64(4);
  m.rev = s.ColumnInt64(5);
  m.deleted_ms = s.ColumnInt64(6);
  return m;
}

// Decodes one UTF-8 sequence at |s[*i]|; -1 if invalid.
int32_t NextCodePoint(std::string_view s, size_t* i) {
  const auto u = [&](size_t k) { return static_cast<unsigned char>(s[k]); };
  const unsigned char c = u(*i);
  int len = 0;
  int32_t cp = 0;
  if (c < 0x80) {
    ++*i;
    return c;
  } else if ((c & 0xE0) == 0xC0) {
    len = 2;
    cp = c & 0x1F;
  } else if ((c & 0xF0) == 0xE0) {
    len = 3;
    cp = c & 0x0F;
  } else if ((c & 0xF8) == 0xF0) {
    len = 4;
    cp = c & 0x07;
  } else {
    return -1;
  }
  if (*i + len > s.size()) return -1;
  for (int k = 1; k < len; ++k) {
    if ((u(*i + k) & 0xC0) != 0x80) return -1;
    cp = (cp << 6) | (u(*i + k) & 0x3F);
  }
  // Overlong forms, surrogates and values past U+10FFFF.
  if ((len == 2 && cp < 0x80) || (len == 3 && cp < 0x800) || (len == 4 && cp < 0x10000) || cp > 0x10FFFF ||
      (cp >= 0xD800 && cp <= 0xDFFF)) {
    return -1;
  }
  *i += len;
  return cp;
}

bool IsSpaceCodePoint(int32_t cp) {
  return cp == 0x20 || cp == 0xA0 || cp == 0x1680 || (cp >= 0x2000 && cp <= 0x200B) || cp == 0x2028 ||
         cp == 0x2029 || cp == 0x202F || cp == 0x205F || cp == 0x3000 || cp == 0xFEFF;
}

bool IsControlCodePoint(int32_t cp) { return cp < 0x20 || (cp >= 0x7F && cp < 0xA0); }

}  // namespace

std::string_view KindName(Kind kind) {
  for (const KindRow& r : kKindRows) {
    if (r.kind == kind) return r.name;
  }
  return "kanban";
}

std::optional<Kind> ParseKind(std::string_view name) {
  for (const KindRow& r : kKindRows) {
    if (r.name == name) return r.kind;
  }
  return std::nullopt;
}

std::string_view DefaultTitle(Kind kind) {
  for (const KindRow& r : kKindRows) {
    if (r.kind == kind) return r.title;
  }
  return "Untitled";
}

bool IsDocId(std::string_view id) {
  return id.size() == 16 &&
         std::all_of(id.begin(), id.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

std::string NewDocId() {
  static constexpr char kHex[] = "0123456789abcdef";
  std::random_device rd;
  std::string out;
  for (int i = 0; i < 16; ++i) out.push_back(kHex[rd() & 0xF]);
  return out;
}

std::string DocUrl(Kind kind, std::string_view id) {
  return "veyra://" + std::string(KindName(kind)) + "/?id=" + std::string(id);
}

std::string CleanTitle(std::string_view raw) {
  // Code points with their byte ranges, control characters dropped.
  struct Cp {
    int32_t cp;
    size_t from, to;
  };
  std::vector<Cp> cps;
  size_t i = 0;
  while (i < raw.size()) {
    const size_t from = i;
    const int32_t cp = NextCodePoint(raw, &i);
    if (cp < 0) return {};
    if (cp == '\t' || cp == '\n' || cp == '\r') {
      cps.push_back({0x20, from, i});  // A line break or tab reads as a space.
      continue;
    }
    if (IsControlCodePoint(cp)) continue;
    cps.push_back({cp, from, i});
  }
  size_t b = 0;
  size_t e = cps.size();
  while (b < e && IsSpaceCodePoint(cps[b].cp)) ++b;
  while (e > b && IsSpaceCodePoint(cps[e - 1].cp)) --e;
  e = std::min(e, b + kMaxTitleChars);
  while (e > b && IsSpaceCodePoint(cps[e - 1].cp)) --e;  // A cut may end in spaces.
  std::string out;
  for (size_t k = b; k < e; ++k) {
    out += cps[k].cp == 0x20 ? std::string_view(" ") : raw.substr(cps[k].from, cps[k].to - cps[k].from);
  }
  return out;
}

std::string JsonString(std::string_view s) {
  static constexpr char kHex[] = "0123456789abcdef";
  std::string out = "\"";
  for (char ch : s) {
    const unsigned char c = static_cast<unsigned char>(ch);
    if (c == '"' || c == '\\') {
      out += '\\';
      out += ch;
    } else if (c < 0x20) {
      out += "\\u00";
      out += kHex[c >> 4];
      out += kHex[c & 0xF];
    } else {
      out += ch;
    }
  }
  out += '"';
  return out;
}

std::string MetaJson(const DocMeta& m) {
  return "{\"id\":" + JsonString(m.id) + ",\"kind\":" + JsonString(KindName(m.kind)) + ",\"title\":" +
         JsonString(m.title) + ",\"createdMs\":" + std::to_string(m.created_ms) +
         ",\"modifiedMs\":" + std::to_string(m.modified_ms) + ",\"rev\":" + std::to_string(m.rev) +
         (m.deleted_ms ? ",\"deletedMs\":" + std::to_string(m.deleted_ms) : std::string()) + "}";
}

std::string DocJson(const Doc& d) {
  std::string out = MetaJson(d.meta);
  out.pop_back();
  out += ",\"data\":";
  out += d.data.empty() ? std::string("{}") : d.data;
  out += '}';
  return out;
}

const std::vector<db::Migration>& WorkspaceStore::Migrations() { return kMigrations; }

std::optional<DocMeta> WorkspaceStore::Create(const std::string& id, Kind kind, std::string_view title,
                                              std::string_view data, int64_t now_ms) {
  if (!IsDocId(id)) return std::nullopt;
  DocMeta m;
  m.id = id;
  m.kind = kind;
  m.title = CleanTitle(title);
  if (m.title.empty()) m.title = std::string(DefaultTitle(kind));
  m.created_ms = now_ms;
  m.modified_ms = now_ms;
  m.rev = 1;
  auto s = db_.Prepare(
      "INSERT INTO docs(id, kind, title, created_ms, modified_ms, rev, deleted_ms, data)"
      " VALUES (?1, ?2, ?3, ?4, ?4, 1, 0, ?5);");
  if (!s) return std::nullopt;
  s->Bind(1, m.id).Bind(2, KindName(kind)).Bind(3, m.title).Bind(4, now_ms).Bind(5, data.empty() ? "{}" : data);
  if (!s->Run()) return std::nullopt;
  return m;
}

std::optional<DocMeta> WorkspaceStore::GetMeta(const std::string& id, bool include_deleted) {
  if (!IsDocId(id)) return std::nullopt;
  auto s = db_.Prepare(std::string("SELECT ") + kMetaColumns + " FROM docs WHERE id = ?1" +
                       (include_deleted ? ";" : " AND deleted_ms = 0;"));
  if (!s || !s->Bind(1, id).Step()) return std::nullopt;
  return ReadMeta(*s);
}

std::optional<Doc> WorkspaceStore::Get(const std::string& id, bool include_deleted) {
  if (!IsDocId(id)) return std::nullopt;
  auto s = db_.Prepare(std::string("SELECT ") + kMetaColumns + ", data FROM docs WHERE id = ?1" +
                       (include_deleted ? ";" : " AND deleted_ms = 0;"));
  if (!s || !s->Bind(1, id).Step()) return std::nullopt;
  std::optional<DocMeta> m = ReadMeta(*s);
  if (!m) return std::nullopt;
  return Doc{std::move(*m), s->ColumnText(7)};
}

SaveResult WorkspaceStore::Save(const std::string& id, int64_t base_rev, const std::string* data,
                                const std::string* title, int64_t now_ms) {
  SaveResult r;
  db::Transaction tx(db_);
  if (!tx.active()) return r;
  const std::optional<DocMeta> m = GetMeta(id);
  if (!m) {
    r.status = SaveStatus::kNotFound;
    return r;
  }
  if (m->rev != base_rev) {
    r.status = SaveStatus::kConflict;
    r.rev = m->rev;
    return r;
  }
  std::string clean = title ? CleanTitle(*title) : std::string();
  if (clean.empty()) clean = m->title;
  auto s = data ? db_.Prepare("UPDATE docs SET title = ?2, modified_ms = ?3, rev = rev + 1, data = ?4 WHERE id = ?1;")
                : db_.Prepare("UPDATE docs SET title = ?2, modified_ms = ?3, rev = rev + 1 WHERE id = ?1;");
  if (!s) return r;
  s->Bind(1, id).Bind(2, clean).Bind(3, std::max(now_ms, m->modified_ms));
  if (data) s->Bind(4, *data);
  if (!s->Run() || !tx.Commit()) return r;
  r.status = SaveStatus::kOk;
  r.rev = m->rev + 1;
  return r;
}

std::vector<DocMeta> WorkspaceStore::List(std::optional<Kind> kind, size_t limit) {
  std::vector<DocMeta> out;
  auto s = db_.Prepare(std::string("SELECT ") + kMetaColumns +
                       " FROM docs WHERE deleted_ms = 0 AND (?1 = '' OR kind = ?1)"
                       " ORDER BY modified_ms DESC, id LIMIT ?2;");
  if (!s) return out;
  // A std::string, never a default string_view: its null data() would bind SQL NULL, and NULL = '' is not true.
  const std::string kind_name(kind ? KindName(*kind) : std::string_view(""));
  s->Bind(1, kind_name).Bind(2, static_cast<int64_t>(limit));
  while (s->Step()) {
    if (std::optional<DocMeta> m = ReadMeta(*s)) out.push_back(std::move(*m));
  }
  return out;
}

std::vector<DocMeta> WorkspaceStore::ListDeleted(int64_t now_ms, size_t limit) {
  std::vector<DocMeta> out;
  auto s = db_.Prepare(std::string("SELECT ") + kMetaColumns +
                       " FROM docs WHERE deleted_ms > 0 AND deleted_ms > ?1"
                       " ORDER BY deleted_ms DESC, id LIMIT ?2;");
  if (!s) return out;
  s->Bind(1, now_ms - kDeletedRetentionMs).Bind(2, static_cast<int64_t>(limit));
  while (s->Step()) {
    if (std::optional<DocMeta> m = ReadMeta(*s)) out.push_back(std::move(*m));
  }
  return out;
}

bool WorkspaceStore::Delete(const std::string& id, int64_t now_ms) {
  if (!IsDocId(id)) return false;
  auto s = db_.Prepare("UPDATE docs SET deleted_ms = ?2, rev = rev + 1 WHERE id = ?1 AND deleted_ms = 0;");
  return s && s->Bind(1, id).Bind(2, std::max<int64_t>(now_ms, 1)).Run() && db_.Changes() == 1;
}

bool WorkspaceStore::Restore(const std::string& id, int64_t now_ms) {
  const std::optional<DocMeta> m = GetMeta(id, /*include_deleted=*/true);
  if (!m) return false;
  if (m->deleted_ms == 0) return true;
  if (now_ms - m->deleted_ms >= kDeletedRetentionMs) return false;
  auto s = db_.Prepare("UPDATE docs SET deleted_ms = 0, rev = rev + 1 WHERE id = ?1;");
  return s && s->Bind(1, id).Run() && db_.Changes() == 1;
}

std::optional<DocMeta> WorkspaceStore::Duplicate(const std::string& id, const std::string& new_id, int64_t now_ms) {
  std::optional<Doc> d = Get(id);
  if (!d) return std::nullopt;
  return Create(new_id, d->meta.kind, d->meta.title + " copy", d->data, now_ms);
}

int WorkspaceStore::PurgeDeleted(int64_t now_ms) {
  auto s = db_.Prepare("DELETE FROM docs WHERE deleted_ms > 0 AND deleted_ms <= ?1;");
  if (!s || !s->Bind(1, now_ms - kDeletedRetentionMs).Run()) return 0;
  return db_.Changes();
}

}  // namespace veyra::workspace
