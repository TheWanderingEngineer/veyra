// Local file access of Veyra Vault (docs/VAULT_SPEC.md §7.1, §7.2, §11.3, §11.6) behind interfaces, so the
// transfer state machines stay CEF-free and testable with in-memory files. Paths are UTF-8
// (app/services/util/utf8_path.h in the browser implementation app/features/vault/cef_file_io.cc).
// Blocking: call only from background threads (Env::RunInBackground), never the UI thread.
// CONTRACT HEADER (2026-11-27). Covers: VLT-004, VLT-005, VLT-024

#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "app/features/vault/core/vault_types.h"

namespace veyra::vault {

struct FileStat {
  bool exists = false;
  bool is_dir = false;
  bool is_regular = false;  // false for symlinks, devices, pipes (skipped, §7.1)
  uint64_t size = 0;
  int64_t mtime_ms = 0;
};

class ReadableFile {
 public:
  virtual ~ReadableFile() = default;
  // Reads exactly |len| bytes at |offset| (short read = error). False on any I/O error.
  virtual bool ReadAt(uint64_t offset, uint8_t* out, size_t len) = 0;
};

// A file written under a temporary name and moved into place only by Commit (§7.2: never a partial or
// wrong file under its real name).
class StagedFile {
 public:
  virtual ~StagedFile() = default;
  virtual bool WriteAt(uint64_t offset, const uint8_t* data, size_t len) = 0;
  // fsync, then rename to a free name in the target folder ("name.ext", "name (1).ext", ...); on Windows also
  // writes the Mark-of-the-Web (Zone.Identifier, ZoneId=3). Returns the final path, nullopt on failure (the
  // temporary file is removed).
  virtual std::optional<std::string> Commit() = 0;
  // Removes the temporary file (also done by the destructor without Commit).
  virtual void Discard() = 0;
};

class FileIo {
 public:
  virtual ~FileIo() = default;
  virtual FileStat Stat(const std::string& path) = 0;
  virtual std::unique_ptr<ReadableFile> OpenRead(const std::string& path) = 0;
  struct DirEntry {
    std::string name;  // UTF-8, no path
    FileStat stat;
  };
  // Direct children; nullopt if it is not a readable directory.
  virtual std::optional<std::vector<DirEntry>> List(const std::string& dir) = 0;
  // A staged file for |file_name| in |dir| (temp name "<name>.vaultpart", hidden on Windows).
  virtual std::unique_ptr<StagedFile> CreateStaged(const std::string& dir, const std::string& file_name,
                                                   uint64_t expected_size) = 0;
  // Free space on the volume of |path| (0 if unknown): checked before a download starts.
  virtual uint64_t FreeSpace(const std::string& path) = 0;

  // Private files of the Vault under <user data root>/Veyra/vault/ (cache/, spool/): whole-file helpers.
  virtual bool WriteWhole(const std::string& path, const Bytes& data) = 0;  // temp + rename
  virtual std::optional<Bytes> ReadWhole(const std::string& path, size_t max_bytes) = 0;
  virtual bool Remove(const std::string& path) = 0;
  virtual bool RemoveTree(const std::string& dir) = 0;  // never follows links out of |dir|
  virtual uint64_t TreeSize(const std::string& dir) = 0;
};

}  // namespace veyra::vault
