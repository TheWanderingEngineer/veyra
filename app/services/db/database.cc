#include "app/services/db/database.h"

#include <algorithm>

#include "sqlite3.h"

namespace veyra::db {

// ------------------------------------------------------------------ Statement

Statement::~Statement() { sqlite3_finalize(stmt_); }

Statement& Statement::Bind(int index, int64_t value) {
  ok_ = ok_ && sqlite3_bind_int64(stmt_, index, value) == SQLITE_OK;
  return *this;
}

Statement& Statement::Bind(int index, double value) {
  ok_ = ok_ && sqlite3_bind_double(stmt_, index, value) == SQLITE_OK;
  return *this;
}

Statement& Statement::Bind(int index, std::string_view value) {
  ok_ = ok_ && sqlite3_bind_text(stmt_, index, value.data(),
                                 static_cast<int>(value.size()),
                                 SQLITE_TRANSIENT) == SQLITE_OK;
  return *this;
}

Statement& Statement::BindNull(int index) {
  ok_ = ok_ && sqlite3_bind_null(stmt_, index) == SQLITE_OK;
  return *this;
}

bool Statement::Step() {
  if (!ok_) return false;
  const int rc = sqlite3_step(stmt_);
  if (rc == SQLITE_ROW) return true;
  if (rc != SQLITE_DONE) ok_ = false;
  return false;
}

bool Statement::Run() {
  if (!ok_) return false;
  const int rc = sqlite3_step(stmt_);
  ok_ = rc == SQLITE_DONE || rc == SQLITE_ROW;
  return ok_;
}

void Statement::Reset() {
  sqlite3_reset(stmt_);
  sqlite3_clear_bindings(stmt_);
  ok_ = true;
}

int64_t Statement::ColumnInt64(int col) const { return sqlite3_column_int64(stmt_, col); }
double Statement::ColumnDouble(int col) const { return sqlite3_column_double(stmt_, col); }
bool Statement::ColumnIsNull(int col) const {
  return sqlite3_column_type(stmt_, col) == SQLITE_NULL;
}
std::string Statement::ColumnText(int col) const {
  const auto* text = reinterpret_cast<const char*>(sqlite3_column_text(stmt_, col));
  if (!text) return {};
  return std::string(text, static_cast<size_t>(sqlite3_column_bytes(stmt_, col)));
}

// ------------------------------------------------------------------- Database

// static
std::unique_ptr<Database> Database::Open(const std::string& path, std::string* error) {
  sqlite3* raw = nullptr;
  const int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_NOMUTEX;
  if (sqlite3_open_v2(path.c_str(), &raw, flags, nullptr) != SQLITE_OK) {
    if (error) *error = raw ? sqlite3_errmsg(raw) : "out of memory";
    sqlite3_close(raw);
    return nullptr;
  }
  std::unique_ptr<Database> db(new Database(raw));
  sqlite3_busy_timeout(raw, 5000);
  const bool in_memory = path == ":memory:";
  if (!db->Execute("PRAGMA foreign_keys = ON;", error) ||
      (!in_memory && !db->Execute("PRAGMA journal_mode = WAL;", error)) ||
      !db->Execute("PRAGMA synchronous = NORMAL;", error)) {
    return nullptr;
  }
  return db;
}

Database::~Database() { sqlite3_close_v2(db_); }

bool Database::Execute(std::string_view sql, std::string* error) {
  char* msg = nullptr;
  const std::string text(sql);
  if (sqlite3_exec(db_, text.c_str(), nullptr, nullptr, &msg) != SQLITE_OK) {
    if (error) *error = msg ? msg : "sqlite error";
    sqlite3_free(msg);
    return false;
  }
  return true;
}

std::unique_ptr<Statement> Database::Prepare(std::string_view sql) {
  sqlite3_stmt* stmt = nullptr;
  if (sqlite3_prepare_v2(db_, sql.data(), static_cast<int>(sql.size()), &stmt,
                         nullptr) != SQLITE_OK) {
    return nullptr;
  }
  return std::unique_ptr<Statement>(new Statement(db_, stmt));
}

int Database::SchemaVersion() {
  auto stmt = Prepare("PRAGMA user_version;");
  return stmt && stmt->Step() ? stmt->ColumnInt(0) : -1;
}

bool Database::Migrate(const std::vector<Migration>& migrations, std::string* error) {
  std::vector<Migration> sorted = migrations;
  std::sort(sorted.begin(), sorted.end(),
            [](const Migration& a, const Migration& b) { return a.version < b.version; });
  const int newest = sorted.empty() ? 0 : sorted.back().version;
  const int current = SchemaVersion();
  if (current < 0) {
    if (error) *error = "cannot read schema version";
    return false;
  }
  if (current > newest) {
    if (error) *error = "database is newer than this build (" + std::to_string(current) + ")";
    return false;
  }
  for (const auto& m : sorted) {
    if (m.version <= current) continue;
    Transaction tx(*this);
    if (!tx.active() || !Execute(m.sql, error) ||
        !Execute("PRAGMA user_version = " + std::to_string(m.version) + ";", error) ||
        !tx.Commit()) {
      return false;
    }
  }
  return true;
}

bool Database::BeginTransaction() { return Execute("BEGIN IMMEDIATE;"); }
bool Database::Commit() { return Execute("COMMIT;"); }
void Database::Rollback() { Execute("ROLLBACK;"); }

int64_t Database::LastInsertRowId() const { return sqlite3_last_insert_rowid(db_); }
int Database::Changes() const { return sqlite3_changes(db_); }
std::string Database::LastError() const { return sqlite3_errmsg(db_); }

bool Database::CheckIntegrity() {
  auto stmt = Prepare("PRAGMA integrity_check;");
  return stmt && stmt->Step() && stmt->ColumnText(0) == "ok";
}

}  // namespace veyra::db
