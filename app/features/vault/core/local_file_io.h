// The real FileIo (file_io.h) on std::filesystem and the C runtime: UTF-8 paths (app/services/util/utf8_path.h),
// staged downloads written as hidden "<name>.<random>.vaultpart" files next to the target, flushed to disk, then
// moved to a free name without ever replacing an existing file, with the Mark-of-the-Web on Windows
// (Zone.Identifier stream, ZoneId=3). CEF-free, so the browser (vault_service.cc) and the unit tests use the same
// code. Blocking: background threads only. Covers: VLT-005 (downloads), VLT-024 (local storage)

#pragma once

#include "app/features/vault/core/file_io.h"

namespace veyra::vault {

class LocalFileIo : public FileIo {
 public:
  FileStat Stat(const std::string& path) override;
  std::unique_ptr<ReadableFile> OpenRead(const std::string& path) override;
  std::optional<std::vector<DirEntry>> List(const std::string& dir) override;
  std::unique_ptr<StagedFile> CreateStaged(const std::string& dir, const std::string& file_name,
                                           uint64_t expected_size) override;
  uint64_t FreeSpace(const std::string& path) override;
  bool WriteWhole(const std::string& path, const Bytes& data) override;
  std::optional<Bytes> ReadWhole(const std::string& path, size_t max_bytes) override;
  bool Remove(const std::string& path) override;
  bool RemoveTree(const std::string& dir) override;
  uint64_t TreeSize(const std::string& dir) override;
};

// "name.ext" -> "name (n).ext" for downloads (n >= 1; the name itself for n == 0).
std::string DownloadName(const std::string& file_name, int n);

}  // namespace veyra::vault
