// Read-only listing of the keys of a LevelDB database (Chromium keeps site
// storage indexes in LevelDB: "Local Storage/leveldb", "Service
// Worker/Database", "File System/Origins"). Veyra needs only the keys, to know
// which sites have data there (PRIV-022, app/services/sitedata/site_storage.h);
// it never writes these files.
//
// Reads the write-ahead logs (*.log) and the tables (*.ldb, *.sst) directly:
// no LevelDB library, no lock. Chromium may have the database open: its files
// are append-only or immutable, so reading them is safe; a log being appended
// to may end in a partial record, which is skipped. Over-inclusive on purpose:
// keys of entries that were deleted or overwritten since may be listed too
// (callers clear by site, and clearing a site without data is harmless).
// Blocks compressed with Snappy are supported (Chromium's setting); a table
// using another compression makes the read incomplete.
//
// CEF-free, unit tested in tests/unit/site_storage_test.cc.

#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::sitedata {

// Every key found in the LevelDB database in |dir|, in no particular order
// (duplicates possible). False if |dir| has none of a LevelDB database's
// files, or if a file could not be read or parsed completely (|keys| then has
// what was found).
bool ReadLevelDbKeys(const std::filesystem::path& dir, std::vector<std::string>* keys);

// The parts, for tests.
// Snappy "raw" format (a length preamble, then literals and copies).
bool SnappyUncompress(std::string_view in, std::string* out);
// The user keys of every WriteBatch in a log file's contents. A partial or
// damaged record at the end is skipped (true); damage before it: false.
bool ParseLogKeys(std::string_view data, std::vector<std::string>* keys);
// The user keys of every data block of a table file's contents.
bool ParseTableKeys(std::string_view data, std::vector<std::string>* keys);

}  // namespace veyra::sitedata
