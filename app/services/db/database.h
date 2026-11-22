// Thin, safe wrapper around one SQLite database file.
// Not thread-safe: each Database is created, used and destroyed on a single
// thread (in the app: the DB thread, see db_thread.h).
// Covers: ARC-020 (WAL, foreign keys, versioned forward-only migrations),
//         REL-001 (transactional writes), REL-002 (integrity check, online
//         backup), REL-009 (disk-full detection: error classes, observer)

#pragma once

#include <cstdint>
#include <functional>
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

// What a failed SQLite call means for the user (REL-004, REL-009). Built from
// the (extended) result code, so it is stable across SQLite versions.
enum class ErrorClass {
  kNone,
  kFull,      // Disk (or the database's size limit) is full: SQLITE_FULL.
  kCorrupt,   // The file is damaged or not a database: CORRUPT, NOTADB.
  kBusy,      // Locked by another connection: BUSY, LOCKED.
  kIo,        // Other disk errors: IOERR_*, CANTOPEN, PERM.
  kReadOnly,  // SQLITE_READONLY.
  kOther,     // SQL errors, constraint violations, misuse, ...
};

ErrorClass ClassifyError(int sqlite_code);
const char* ErrorClassName(ErrorClass error_class);

class Database;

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
  Statement(Database* owner, sqlite3_stmt* stmt) : owner_(owner), stmt_(stmt) {}
  Database* owner_;
  sqlite3_stmt* stmt_;
  bool ok_ = true;
};

class Database {
 public:
  // Opens (creating if needed) |path| with WAL, foreign keys and a busy
  // timeout. Use ":memory:" for tests. Returns nullptr and fills |error|
  // (and |error_code|, the extended SQLite result code, if given).
  static std::unique_ptr<Database> Open(const std::string& path,
                                        std::string* error = nullptr,
                                        int* error_code = nullptr);
  // Opens an existing database read-only, without changing its journal mode
  // (integrity checks and backups next to the connection that owns it).
  static std::unique_ptr<Database> OpenReadOnly(const std::string& path,
                                                std::string* error = nullptr,
                                                int* error_code = nullptr);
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

  // Extended result code of the most recent failure (0 if nothing failed
  // yet) and its class.
  int LastErrorCode() const { return last_error_code_; }
  ErrorClass LastErrorClass() const { return ClassifyError(last_error_code_); }
  // True from a write that failed because the disk is full until a write
  // commits again (REL-009).
  bool full() const { return full_; }

  // Called on this database's thread with the extended result code of every
  // failed call, and with 0 when a write commits after a disk-full failure
  // (the disk has room again). Used by DbWorker to report health.
  using ErrorObserver = std::function<void(int code)>;
  void SetErrorObserver(ErrorObserver observer) { observer_ = std::move(observer); }

  // PRAGMA integrity_check == "ok" (REL-002). Thorough; reads every page and
  // index. Prefer QuickCheck for routine checks.
  bool CheckIntegrity();
  // PRAGMA quick_check (REL-002): page and structure checks without
  // verifying index contents; O(N) but several times faster. On failure
  // |detail| receives the first problem SQLite reports.
  bool QuickCheck(std::string* detail = nullptr);

  // Copies a consistent snapshot of the whole database into |dest_path|
  // (SQLite online backup API; the file is created or overwritten) and
  // leaves the copy in rollback-journal mode, so it is one self-contained
  // file. Works while other connections keep using the source (REL-003).
  bool BackupTo(const std::string& dest_path, std::string* error = nullptr);

  // Tests (REL-009): |limited| caps the database at its current page count,
  // so any write that needs another page fails with SQLITE_FULL exactly as
  // on a full disk; false lifts the cap.
  bool SetSizeLimitForTesting(bool limited);

 private:
  friend class Statement;
  explicit Database(sqlite3* db) : db_(db) {}
  static std::unique_ptr<Database> OpenWithFlags(const std::string& path, int flags,
                                                 bool configure, std::string* error,
                                                 int* error_code);
  // Bookkeeping for every failed call / successful write (see full()).
  void OnError(int code);
  void OnWriteCommitted();

  sqlite3* db_;
  int last_error_code_ = 0;
  bool full_ = false;
  ErrorObserver observer_;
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
