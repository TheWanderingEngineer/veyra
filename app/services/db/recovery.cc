#include "app/services/db/recovery.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <system_error>

#include "app/services/db/database.h"
#include "app/services/util/utf8_path.h"

namespace veyra::db {
namespace {

namespace fs = std::filesystem;

fs::path U8(const std::string& path) { return veyra::PathFromUtf8(path); }
std::string Utf8(const fs::path& path) {
  const auto s = path.u8string();
  return std::string(s.begin(), s.end());
}

// Proleptic Gregorian calendar <-> days since 1970-01-01 (H. Hinnant's
// algorithms): deterministic, no time zone or C runtime state involved.
int64_t DaysFromCivil(int64_t y, unsigned m, unsigned d) {
  y -= m <= 2;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(y - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

void CivilFromDays(int64_t z, int64_t* y, unsigned* m, unsigned* d) {
  z += 719468;
  const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const unsigned doe = static_cast<unsigned>(z - era * 146097);
  const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp = (5 * doy + 2) / 153;
  *d = doy - (153 * mp + 2) / 5 + 1;
  *m = mp < 10 ? mp + 3 : mp - 9;
  *y = static_cast<int64_t>(yoe) + era * 400 + (*m <= 2);
}

bool ParseDigits(std::string_view s, size_t pos, size_t count, unsigned* out) {
  if (pos + count > s.size()) return false;
  unsigned v = 0;
  for (size_t i = pos; i < pos + count; ++i) {
    if (s[i] < '0' || s[i] > '9') return false;
    v = v * 10 + static_cast<unsigned>(s[i] - '0');
  }
  *out = v;
  return true;
}

// "20261122-153000" for |time_ms| (UTC).
std::string Stamp(int64_t time_ms) {
  const int64_t secs = time_ms >= 0 ? time_ms / 1000 : 0;
  const int64_t days = secs / 86400;
  const int64_t rem = secs % 86400;
  int64_t y = 0;
  unsigned m = 0, d = 0;
  CivilFromDays(days, &y, &m, &d);
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%04d%02u%02u-%02d%02d%02d", static_cast<int>(y), m, d,
                static_cast<int>(rem / 3600), static_cast<int>((rem / 60) % 60),
                static_cast<int>(rem % 60));
  return buf;
}

// Renames |from| to |to|, replacing |to|. False if |from| exists and could
// not be moved.
bool MoveReplacing(const fs::path& from, const fs::path& to, std::string* error) {
  std::error_code ec;
  if (!fs::exists(from, ec)) return true;
  fs::rename(from, to, ec);
  if (ec && error) *error = "cannot move " + Utf8(from.filename()) + ": " + ec.message();
  return !ec;
}

void PruneDamaged(const fs::path& dir, const std::string& stem) {
  std::error_code ec;
  std::vector<std::string> names;
  for (const auto& entry : fs::directory_iterator(dir, ec)) {
    const std::string name = Utf8(entry.path().filename());
    int64_t t = 0;
    if (ParseBackupFileName(name, stem, &t)) names.push_back(name);
  }
  if (names.size() <= kDamagedKept) return;
  std::sort(names.begin(), names.end());  // The stamp sorts by time.
  for (size_t i = 0; i + kDamagedKept < names.size(); ++i) {
    for (const char* suffix : {"", "-wal", "-shm"}) {
      fs::remove(dir / veyra::PathFromUtf8(names[i] + suffix), ec);
    }
  }
}

}  // namespace

std::string BackupDirFor(const std::string& db_path) {
  return Utf8(U8(db_path).parent_path() / kBackupDirName);
}

std::string DbStem(const std::string& db_path) { return Utf8(U8(db_path).stem()); }

std::string BackupFileName(std::string_view stem, int64_t time_ms) {
  return std::string(stem) + "-" + Stamp(time_ms) + ".db";
}

bool ParseBackupFileName(std::string_view name, std::string_view stem, int64_t* time_ms) {
  // <stem>-YYYYMMDD-HHMMSS.db
  constexpr size_t kStampLen = 15;
  if (stem.empty() || name.size() != stem.size() + 1 + kStampLen + 3) return false;
  if (name.substr(0, stem.size()) != stem || name[stem.size()] != '-') return false;
  if (name.substr(name.size() - 3) != ".db") return false;
  const size_t p = stem.size() + 1;
  unsigned y = 0, mo = 0, d = 0, h = 0, mi = 0, s = 0;
  if (!ParseDigits(name, p, 4, &y) || !ParseDigits(name, p + 4, 2, &mo) ||
      !ParseDigits(name, p + 6, 2, &d) || name[p + 8] != '-' ||
      !ParseDigits(name, p + 9, 2, &h) || !ParseDigits(name, p + 11, 2, &mi) ||
      !ParseDigits(name, p + 13, 2, &s)) {
    return false;
  }
  if (y < 1970 || mo < 1 || mo > 12 || d < 1 || d > 31 || h > 23 || mi > 59 || s > 59) {
    return false;
  }
  const int64_t days = DaysFromCivil(y, mo, d);
  if (time_ms) *time_ms = ((days * 24 + h) * 60 + mi) * 60000LL + s * 1000LL;
  return true;
}

std::vector<BackupFile> ListBackups(const std::string& db_path) {
  std::vector<BackupFile> out;
  const std::string stem = DbStem(db_path);
  std::error_code ec;
  for (const auto& entry : fs::directory_iterator(U8(BackupDirFor(db_path)), ec)) {
    std::error_code fec;
    if (!entry.is_regular_file(fec)) continue;
    BackupFile file;
    file.name = Utf8(entry.path().filename());
    if (!ParseBackupFileName(file.name, stem, &file.time_ms)) continue;
    file.path = Utf8(entry.path());
    file.size = entry.file_size(fec);
    out.push_back(std::move(file));
  }
  std::sort(out.begin(), out.end(), [](const BackupFile& a, const BackupFile& b) {
    return a.time_ms != b.time_ms ? a.time_ms > b.time_ms : a.name > b.name;
  });
  return out;
}

int DeleteBackups(const std::string& db_path) {
  int removed = 0;
  std::error_code ec;
  for (const BackupFile& b : ListBackups(db_path)) {
    if (fs::remove(U8(b.path), ec)) ++removed;
  }
  const fs::path damaged = U8(BackupDirFor(db_path)) / kDamagedDirName;
  const std::string stem = DbStem(db_path);
  std::vector<fs::path> doomed;  // Collected first: no removal while iterating.
  for (const auto& entry : fs::directory_iterator(damaged, ec)) {
    std::string name = Utf8(entry.path().filename());
    for (const char* suffix : {"-wal", "-shm"}) {
      const std::string s = suffix;
      if (name.size() > s.size() && name.compare(name.size() - s.size(), s.size(), s) == 0) {
        name.resize(name.size() - s.size());
      }
    }
    int64_t t = 0;
    if (ParseBackupFileName(name, stem, &t)) doomed.push_back(entry.path());
  }
  for (const fs::path& p : doomed) {
    std::error_code rec;
    if (fs::remove(p, rec)) ++removed;
  }
  return removed;
}

std::vector<BackupFile> BackupsToPrune(std::vector<BackupFile> backups, size_t keep) {
  std::sort(backups.begin(), backups.end(), [](const BackupFile& a, const BackupFile& b) {
    return a.time_ms != b.time_ms ? a.time_ms > b.time_ms : a.name > b.name;
  });
  if (backups.size() <= keep) return {};
  return std::vector<BackupFile>(backups.begin() + static_cast<std::ptrdiff_t>(keep),
                                 backups.end());
}

bool VerifyDatabaseFile(const std::string& path, std::string* detail) {
  std::string error;
  std::unique_ptr<Database> db = Database::OpenReadOnly(path, &error);
  if (!db) {
    if (detail) *detail = error;
    return false;
  }
  return db->QuickCheck(detail);
}

BackupResult CreateBackup(Database& source, const std::string& db_path, int64_t now_ms,
                          size_t keep) {
  BackupResult result;
  const fs::path dir = U8(BackupDirFor(db_path));
  std::error_code ec;
  fs::create_directories(dir, ec);
  if (ec) {
    result.error = "cannot create the backup folder: " + ec.message();
    return result;
  }
  const std::string name = BackupFileName(DbStem(db_path), now_ms);
  const fs::path final_path = dir / veyra::PathFromUtf8(name);
  const fs::path temp_path = dir / veyra::PathFromUtf8(name + ".tmp");
  fs::remove(temp_path, ec);
  std::string error;
  if (!source.BackupTo(Utf8(temp_path), &error)) {
    fs::remove(temp_path, ec);
    result.error = "backup failed: " + error;
    return result;
  }
  std::string detail;
  if (!VerifyDatabaseFile(Utf8(temp_path), &detail)) {
    fs::remove(temp_path, ec);
    result.error = "the backup copy did not verify: " + detail;
    return result;
  }
  fs::rename(temp_path, final_path, ec);
  if (ec) {
    fs::remove(temp_path, ec);
    result.error = "cannot rename the backup: " + ec.message();
    return result;
  }
  for (const BackupFile& old : BackupsToPrune(ListBackups(db_path), keep)) {
    fs::remove(U8(old.path), ec);
  }
  result.ok = true;
  result.path = Utf8(final_path);
  return result;
}

std::string PendingRestorePath(const std::string& db_path) {
  return db_path + kPendingRestoreSuffix;
}

bool HasPendingRestore(const std::string& db_path) {
  std::error_code ec;
  return fs::exists(U8(PendingRestorePath(db_path)), ec);
}

bool ScheduleRestore(const std::string& db_path, const std::string& backup_path,
                     std::string* error) {
  std::string detail;
  if (!VerifyDatabaseFile(backup_path, &detail)) {
    if (error) *error = "the backup is not usable: " + detail;
    return false;
  }
  const fs::path pending = U8(PendingRestorePath(db_path));
  const fs::path temp = U8(PendingRestorePath(db_path) + ".tmp");
  std::error_code ec;
  fs::copy_file(U8(backup_path), temp, fs::copy_options::overwrite_existing, ec);
  if (!ec) fs::rename(temp, pending, ec);
  if (ec) {
    fs::remove(temp, ec);
    if (error) *error = "cannot copy the backup: " + ec.message();
    return false;
  }
  return true;
}

bool CancelRestore(const std::string& db_path) {
  std::error_code ec;
  fs::remove(U8(PendingRestorePath(db_path)), ec);
  return !ec;
}

bool QuarantineDamaged(const std::string& db_path, int64_t now_ms, std::string* error) {
  const fs::path dir = U8(BackupDirFor(db_path)) / kDamagedDirName;
  std::error_code ec;
  fs::create_directories(dir, ec);
  if (ec) {
    if (error) *error = "cannot create the Damaged folder: " + ec.message();
    return false;
  }
  const std::string stem = DbStem(db_path);
  const std::string name = BackupFileName(stem, now_ms);
  // The main file last: if a -wal/-shm move fails, the database is untouched.
  for (const char* suffix : {"-wal", "-shm", ""}) {
    if (!MoveReplacing(U8(db_path + suffix), dir / veyra::PathFromUtf8(name + suffix), error)) {
      return false;
    }
  }
  PruneDamaged(dir, stem);
  return true;
}

RestoreOutcome ApplyPendingRestore(const std::string& db_path, int64_t now_ms,
                                   std::string* error) {
  const fs::path pending = U8(PendingRestorePath(db_path));
  std::error_code ec;
  if (!fs::exists(pending, ec)) return RestoreOutcome::kNone;
  if (!QuarantineDamaged(db_path, now_ms, error)) return RestoreOutcome::kFailed;
  fs::rename(pending, U8(db_path), ec);
  if (ec) {
    if (error) *error = "cannot put the restored copy in place: " + ec.message();
    return RestoreOutcome::kFailed;
  }
  return RestoreOutcome::kRestored;
}

bool RestoreLatestBackup(const std::string& db_path, int64_t now_ms,
                         int64_t* restored_from_ms, std::string* error) {
  for (const BackupFile& backup : ListBackups(db_path)) {
    if (!VerifyDatabaseFile(backup.path)) continue;
    const fs::path temp = U8(db_path + ".restoring");
    std::error_code ec;
    fs::copy_file(U8(backup.path), temp, fs::copy_options::overwrite_existing, ec);
    if (ec) {
      fs::remove(temp, ec);
      if (error) *error = "cannot copy the backup: " + ec.message();
      return false;
    }
    if (!QuarantineDamaged(db_path, now_ms, error)) {
      fs::remove(temp, ec);
      return false;
    }
    fs::rename(temp, U8(db_path), ec);
    if (ec) {
      if (error) *error = "cannot put the backup in place: " + ec.message();
      return false;
    }
    if (restored_from_ms) *restored_from_ms = backup.time_ms;
    return true;
  }
  if (error) *error = "no usable backup";
  return false;
}

}  // namespace veyra::db
