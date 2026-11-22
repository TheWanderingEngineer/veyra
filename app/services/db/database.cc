#include "app/services/db/database.h"

#include <algorithm>

#include "sqlite3.h"

namespace veyra::db {

ErrorClass ClassifyError(int sqlite_code) {
  switch (sqlite_code & 0xFF) {  // Primary code of an extended code.
    case SQLITE_OK:
    case SQLITE_ROW:
    case SQLITE_DONE:
      return ErrorClass::kNone;
    case SQLITE_FULL:
      return ErrorClass::kFull;
    case SQLITE_CORRUPT:
    case SQLITE_NOTADB:
      return ErrorClass::kCorrupt;
    case SQLITE_BUSY:
    case SQLITE_LOCKED:
      return ErrorClass::kBusy;
    case SQLITE_IOERR:
      // Windows reports a full disk from some write paths as an I/O error
      // with ERROR_DISK_FULL; SQLite maps that to SQLITE_FULL itself, so a
      // remaining IOERR is a genuine I/O problem.
      return ErrorClass::kIo;
    case SQLITE_CANTOPEN:
    case SQLITE_PERM:
    case SQLITE_AUTH:
      return ErrorClass::kIo;
    case SQLITE_READONLY:
      return ErrorClass::kReadOnly;
    default:
      return ErrorClass::kOther;
  }
}

const char* ErrorClassName(ErrorClass error_class) {
  switch (error_class) {
    case ErrorClass::kNone: return "none";
    case ErrorClass::kFull: return "full";
    case ErrorClass::kCorrupt: return "corrupt";
    case ErrorClass::kBusy: return "busy";
    case ErrorClass::kIo: return "io";
    case ErrorClass::kReadOnly: return "readonly";
    case ErrorClass::kOther: break;
  }
  return "other";
}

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
  if (rc != SQLITE_DONE) {
    ok_ = false;
    owner_->OnError(rc);
  }
  return false;
}

bool Statement::Run() {
  if (!ok_) return false;
  const int rc = sqlite3_step(stmt_);
  ok_ = rc == SQLITE_DONE || rc == SQLITE_ROW;
  if (!ok_) {
    owner_->OnError(rc);
  } else if (!sqlite3_stmt_readonly(stmt_) && sqlite3_get_autocommit(owner_->db_)) {
    owner_->OnWriteCommitted();  // A write outside a transaction is committed.
  }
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
std::unique_ptr<Database> Database::OpenWithFlags(const std::string& path, int flags,
                                                  bool configure, std::string* error,
                                                  int* error_code) {
  if (error_code) *error_code = 0;
  sqlite3* raw = nullptr;
  if (const int rc = sqlite3_open_v2(path.c_str(), &raw, flags, nullptr); rc != SQLITE_OK) {
    if (error) *error = raw ? sqlite3_errmsg(raw) : "out of memory";
    if (error_code) *error_code = raw ? sqlite3_extended_errcode(raw) : rc;
    sqlite3_close(raw);
    return nullptr;
  }
  sqlite3_extended_result_codes(raw, 1);
  std::unique_ptr<Database> db(new Database(raw));
  sqlite3_busy_timeout(raw, 5000);
  const bool in_memory = path == ":memory:";
  bool ok = true;
  if (configure) {
    ok = db->Execute("PRAGMA foreign_keys = ON;", error) &&
         (in_memory || db->Execute("PRAGMA journal_mode = WAL;", error)) &&
         db->Execute("PRAGMA synchronous = NORMAL;", error);
  } else {
    // Read the header now so a damaged file fails here, like Open().
    ok = db->SchemaVersion() >= 0;
    if (!ok && error) *error = db->LastError();
  }
  if (!ok) {
    if (error_code) *error_code = db->LastErrorCode();
    return nullptr;
  }
  return db;
}

// static
std::unique_ptr<Database> Database::Open(const std::string& path, std::string* error,
                                         int* error_code) {
  return OpenWithFlags(path, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_NOMUTEX,
                       /*configure=*/true, error, error_code);
}

// static
std::unique_ptr<Database> Database::OpenReadOnly(const std::string& path, std::string* error,
                                                 int* error_code) {
  return OpenWithFlags(path, SQLITE_OPEN_READONLY | SQLITE_OPEN_NOMUTEX,
                       /*configure=*/false, error, error_code);
}

Database::~Database() { sqlite3_close_v2(db_); }

void Database::OnError(int code) {
  if (code == SQLITE_OK || code == SQLITE_ROW || code == SQLITE_DONE) return;
  last_error_code_ = code;
  if (ClassifyError(code) == ErrorClass::kFull) full_ = true;
  if (observer_) observer_(code);
}

void Database::OnWriteCommitted() {
  if (!full_) return;
  full_ = false;
  if (observer_) observer_(SQLITE_OK);
}

bool Database::Execute(std::string_view sql, std::string* error) {
  char* msg = nullptr;
  const std::string text(sql);
  if (sqlite3_exec(db_, text.c_str(), nullptr, nullptr, &msg) != SQLITE_OK) {
    if (error) *error = msg ? msg : "sqlite error";
    sqlite3_free(msg);
    OnError(sqlite3_extended_errcode(db_));
    return false;
  }
  return true;
}

std::unique_ptr<Statement> Database::Prepare(std::string_view sql) {
  sqlite3_stmt* stmt = nullptr;
  if (sqlite3_prepare_v2(db_, sql.data(), static_cast<int>(sql.size()), &stmt,
                         nullptr) != SQLITE_OK) {
    OnError(sqlite3_extended_errcode(db_));
    return nullptr;
  }
  return std::unique_ptr<Statement>(new Statement(this, stmt));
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

bool Database::Commit() {
  if (Execute("COMMIT;")) {
    OnWriteCommitted();
    return true;
  }
  // A COMMIT that fails with SQLITE_FULL/IOERR leaves the transaction open;
  // roll it back so the connection is usable and nothing half-written stays
  // pending (REL-009: the previous committed state is kept).
  if (!sqlite3_get_autocommit(db_)) sqlite3_exec(db_, "ROLLBACK;", nullptr, nullptr, nullptr);
  return false;
}

void Database::Rollback() {
  // SQLite rolls a transaction back itself after some errors (e.g. a full
  // disk); a second ROLLBACK would only replace the real error code.
  if (sqlite3_get_autocommit(db_)) return;
  sqlite3_exec(db_, "ROLLBACK;", nullptr, nullptr, nullptr);
}

int64_t Database::LastInsertRowId() const { return sqlite3_last_insert_rowid(db_); }
int Database::Changes() const { return sqlite3_changes(db_); }
std::string Database::LastError() const { return sqlite3_errmsg(db_); }

bool Database::CheckIntegrity() {
  auto stmt = Prepare("PRAGMA integrity_check;");
  return stmt && stmt->Step() && stmt->ColumnText(0) == "ok";
}

bool Database::QuickCheck(std::string* detail) {
  auto stmt = Prepare("PRAGMA quick_check;");
  if (!stmt) {
    if (detail) *detail = LastError();
    return false;
  }
  if (!stmt->Step()) {
    if (detail) *detail = LastError();
    return false;
  }
  const std::string first = stmt->ColumnText(0);
  if (first == "ok") return true;
  if (detail) *detail = first.substr(0, 200);
  return false;
}

bool Database::BackupTo(const std::string& dest_path, std::string* error) {
  sqlite3* dest = nullptr;
  if (sqlite3_open_v2(dest_path.c_str(), &dest,
                      SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_NOMUTEX,
                      nullptr) != SQLITE_OK) {
    if (error) *error = dest ? sqlite3_errmsg(dest) : "out of memory";
    sqlite3_close(dest);
    return false;
  }
  bool ok = false;
  if (sqlite3_backup* backup = sqlite3_backup_init(dest, "main", db_, "main")) {
    // One step copies everything under one read transaction of the source:
    // a consistent snapshot, while writers of a WAL database keep going.
    const int rc = sqlite3_backup_step(backup, -1);
    ok = sqlite3_backup_finish(backup) == SQLITE_OK && rc == SQLITE_DONE;
  }
  if (!ok) {
    if (error) *error = sqlite3_errmsg(dest);
  } else if (sqlite3_exec(dest, "PRAGMA journal_mode = DELETE;", nullptr, nullptr, nullptr) !=
             SQLITE_OK) {
    // The copy carries the source's WAL flag; without the switch it would
    // need -wal/-shm files next to it to be read.
    ok = false;
    if (error) *error = sqlite3_errmsg(dest);
  }
  sqlite3_close(dest);
  return ok;
}

bool Database::SetSizeLimitForTesting(bool limited) {
  if (!limited) return Execute("PRAGMA max_page_count = 4294967294;");
  auto count = Prepare("PRAGMA page_count;");
  if (!count || !count->Step()) return false;
  // SQLite never lowers the cap below the current size, so this is the
  // tightest possible limit: any write that needs a new page fails.
  return Execute("PRAGMA max_page_count = " + std::to_string(count->ColumnInt64(0)) + ";");
}

}  // namespace veyra::db
