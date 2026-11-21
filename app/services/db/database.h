// Thin, safe wrapper around one SQLite database file.
// Not thread-safe: each Database is created, used and destroyed on a single
// thread (in the app: the DB thread, see db_thread.h).
// Covers: ARC-020 (WAL, foreign keys, versioned forward-only migrations),
//         REL-001 (transactional writes)

#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct sqlite3;
struct sqlite3_stmt;

namespace veyra::db {

struct Migration {
  int version;      // 1, 2, 3, ... (stored in PRAGMA user_version)
  const char* sql;  // One or more statements.
};

class Statement {
 public:
  ~Statement();
  Statement(const Statement&) = delete;
  Statement& operator=(const Statement&) = delete;

  // Parameters are 1-based, like SQLite.
  Statement& Bind(int index, int64_t value);
  Statement& Bind(int index, int value) { return Bind(index, static_cast<int64_t>(value)); }
  Statement& Bind(int index, double value);
  Statement& Bind(int index, std::string_view value);
  Statement& Bind(int index, const char* value) { return Bind(index, std::string_view(value)); }
  Statement& BindNull(int index);

  // Returns true if a row is available; false when done (or on error, see ok()).
  bool Step();
  // Runs a statement that returns no rows. Returns false on error.
  bool Run();
  void Reset();

  int64_t ColumnInt64(int col) const;
  int ColumnInt(int col) const { return static_cast<int>(ColumnInt64(col)); }
  double ColumnDouble(int col) const;
  std::string ColumnText(int col) const;
  bool ColumnIsNull(int col) const;

  bool ok() const { return ok_; }

 private:
  friend class Database;
  Statement(sqlite3* db, sqlite3_stmt* stmt) : db_(db), stmt_(stmt) {}
  sqlite3* db_;
  sqlite3_stmt* stmt_;
  bool ok_ = true;
};

class Database {
 public:
  // Opens (creating if needed) |path| with WAL, foreign keys and a busy
  // timeout. Use ":memory:" for tests. Returns nullptr and fills |error|.
  static std::unique_ptr<Database> Open(const std::string& path,
                                        std::string* error = nullptr);
  ~Database();
  Database(const Database&) = delete;
  Database& operator=(const Database&) = delete;

  // Applies migrations with version > current user_version, each in its own
  // transaction, in ascending order. Refuses to open a database whose
  // version is newer than the newest known migration (forward safety).
  bool Migrate(const std::vector<Migration>& migrations, std::string* error = nullptr);
  int SchemaVersion();

  bool Execute(std::string_view sql, std::string* error = nullptr);
  std::unique_ptr<Statement> Prepare(std::string_view sql);

  bool BeginTransaction();
  bool Commit();
  void Rollback();

  int64_t LastInsertRowId() const;
  int Changes() const;
  std::string LastError() const;

  // PRAGMA integrity_check == "ok" (REL-002).
  bool CheckIntegrity();

 private:
  explicit Database(sqlite3* db) : db_(db) {}
  sqlite3* db_;
};

// RAII transaction: rolls back unless Commit() was called.
class Transaction {
 public:
  explicit Transaction(Database& db) : db_(db), active_(db.BeginTransaction()) {}
  ~Transaction() { if (active_) db_.Rollback(); }
  bool Commit() { if (!active_) return false; active_ = false; return db_.Commit(); }
  bool active() const { return active_; }

 private:
  Database& db_;
  bool active_;
};

}  // namespace veyra::db
