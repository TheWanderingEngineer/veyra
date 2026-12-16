#include "app/services/prefs/prefs.h"

#include <charconv>
#include <filesystem>
#include <tuple>

#include "app/services/db/db_worker.h"
#include "app/services/util/utf8_path.h"

namespace veyra::prefs {
namespace {

// Stored type tags (column "type"): the variant index.
constexpr int kBool = 0;
constexpr int kInt = 1;
constexpr int kString = 2;

const std::vector<db::Migration>& Migrations() {
  static const std::vector<db::Migration> migrations = {
      {1,
       "CREATE TABLE prefs ("
       "  key TEXT PRIMARY KEY NOT NULL,"
       "  type INTEGER NOT NULL,"
       "  value TEXT NOT NULL"
       ") WITHOUT ROWID;"},
  };
  return migrations;
}

std::string ToText(const Value& value) {
  switch (value.index()) {
    case kBool:
      return std::get<bool>(value) ? "1" : "0";
    case kInt:
      return std::to_string(std::get<int64_t>(value));
    default:
      return std::get<std::string>(value);
  }
}

// Parses a stored row into a value of type |type|; false if malformed.
bool FromText(int type, const std::string& text, Value* out) {
  switch (type) {
    case kBool:
      if (text != "0" && text != "1") return false;
      *out = text == "1";
      return true;
    case kInt: {
      int64_t v = 0;
      const char* end = text.data() + text.size();
      auto [ptr, ec] = std::from_chars(text.data(), end, v);
      if (ec != std::errc() || ptr != end || text.empty()) return false;
      *out = v;
      return true;
    }
    case kString:
      *out = text;
      return true;
    default:
      return false;
  }
}

}  // namespace

Prefs::Prefs() = default;

Prefs::~Prefs() { Shutdown(); }

void Prefs::Load(const std::string& db_path) {
  Shutdown();
  std::error_code ec;
  was_new_ = db_path == ":memory:" || !std::filesystem::exists(PathFromUtf8(db_path), ec);
  // No log callback (this service is CEF-free): open and write problems go
  // to db::HealthRegistry, which the reliability feature logs and shows
  // (REL-004).
  worker_ = std::make_unique<db::DbWorker>(db_path, Migrations());
  std::vector<std::tuple<std::string, int, std::string>> rows;
  worker_->Post([&rows](db::Database& db) {
    auto stmt = db.Prepare("SELECT key, type, value FROM prefs");
    if (!stmt) return;
    while (stmt->Step()) {
      rows.emplace_back(stmt->ColumnText(0), stmt->ColumnInt(1),
                        stmt->ColumnText(2));
    }
  });
  worker_->Flush();  // |rows| is filled after this.
  for (auto& [key, type, text] : rows) {
    if (auto it = entries_.find(key); it != entries_.end()) {
      Value v;
      if (static_cast<size_t>(type) == it->second.default_value.index() &&
          FromText(type, text, &v)) {
        it->second.value = std::move(v);
      }
    } else {
      stored_[key] = {type, std::move(text)};
    }
  }
}

void Prefs::Shutdown() {
  if (!worker_) return;
  worker_->Shutdown();
  worker_.reset();
}

void Prefs::Register(const std::string& key, Value default_value) {
  if (auto it = entries_.find(key); it != entries_.end()) {
    // Same type: keep the current value. Another type: a programming error;
    // the first registration wins.
    return;
  }
  Entry entry{default_value, default_value};
  if (auto it = stored_.find(key); it != stored_.end()) {
    Value v;
    if (static_cast<size_t>(it->second.first) == default_value.index() &&
        FromText(it->second.first, it->second.second, &v)) {
      entry.value = std::move(v);
    }
    stored_.erase(it);
  }
  entries_.emplace(key, std::move(entry));
}

bool Prefs::IsRegistered(std::string_view key) const {
  return entries_.find(key) != entries_.end();
}

const Value* Prefs::Find(std::string_view key) const {
  auto it = entries_.find(key);
  return it == entries_.end() ? nullptr : &it->second.value;
}

const Value* Prefs::Default(std::string_view key) const {
  auto it = entries_.find(key);
  return it == entries_.end() ? nullptr : &it->second.default_value;
}

bool Prefs::GetBool(std::string_view key) const {
  const Value* v = Find(key);
  return v && v->index() == kBool ? std::get<bool>(*v) : false;
}

int64_t Prefs::GetInt(std::string_view key) const {
  const Value* v = Find(key);
  return v && v->index() == kInt ? std::get<int64_t>(*v) : 0;
}

std::string Prefs::GetString(std::string_view key) const {
  const Value* v = Find(key);
  return v && v->index() == kString ? std::get<std::string>(*v) : std::string();
}

bool Prefs::Set(std::string_view key, Value value) {
  auto it = entries_.find(key);
  if (it == entries_.end() || it->second.value.index() != value.index()) {
    return false;
  }
  if (it->second.value == value) return true;
  it->second.value = std::move(value);
  const std::string name = it->first;
  Persist(name, &it->second.value);
  Notify(name);
  return true;
}

bool Prefs::Reset(std::string_view key) {
  auto it = entries_.find(key);
  if (it == entries_.end()) return false;
  const std::string name = it->first;
  Persist(name, nullptr);
  if (it->second.value == it->second.default_value) return true;
  it->second.value = it->second.default_value;
  Notify(name);
  return true;
}

int Prefs::AddObserver(Observer observer) {
  const int id = next_observer_id_++;
  observers_[id] = std::move(observer);
  return id;
}

void Prefs::RemoveObserver(int id) { observers_.erase(id); }

std::vector<std::pair<std::string, Value>> Prefs::All() const {
  std::vector<std::pair<std::string, Value>> out;
  out.reserve(entries_.size());
  for (const auto& [key, entry] : entries_) out.emplace_back(key, entry.value);
  return out;
}

void Prefs::Persist(const std::string& key, const Value* value) {
  if (!worker_) return;  // Not loaded (tests): memory only.
  // One pending write per key: on a full disk the latest value is retried
  // until there is room again (REL-009).
  if (!value) {
    worker_->PostWrite(key, [key](db::Database& db) {
      auto stmt = db.Prepare("DELETE FROM prefs WHERE key = ?");
      return stmt && stmt->Bind(1, key).Run();
    });
    return;
  }
  const int type = static_cast<int>(value->index());
  worker_->PostWrite(key, [key, type, text = ToText(*value)](db::Database& db) {
    auto stmt = db.Prepare(
        "INSERT INTO prefs (key, type, value) VALUES (?, ?, ?) "
        "ON CONFLICT(key) DO UPDATE SET type = excluded.type, "
        "value = excluded.value");
    return stmt && stmt->Bind(1, key).Bind(2, type).Bind(3, text).Run();
  });
}

void Prefs::Notify(const std::string& key) {
  // Copy: an observer may add or remove observers.
  const auto observers = observers_;
  for (const auto& [id, observer] : observers) {
    if (observer) observer(key);
  }
}

}  // namespace veyra::prefs
