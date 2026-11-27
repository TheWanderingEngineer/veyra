// The real file system of mac_install.h (macOS only): rename/renamex_np
// (RENAME_SWAP, the atomic exchange), copyfile for trees across volumes,
// removexattr for quarantine. No CEF; used by the updater helper, the
// browser's start-up check (update_platform_mac.mm) and the unit tests.

#pragma once

#if defined(__APPLE__)

#include "app/services/update/mac_install.h"

namespace veyra::update::mac {

class PosixFileSystem : public FileSystem {
 public:
  bool Exists(const std::string& path) override;
  bool ReadFile(const std::string& path, std::string* out) override;
  bool WriteFile(const std::string& path, std::string_view content) override;
  bool RemoveFile(const std::string& path) override;
  bool MakeDirs(const std::string& path) override;
  bool RemoveTree(const std::string& path) override;
  std::vector<std::string> List(const std::string& dir) override;
  int Rename(const std::string& from, const std::string& to) override;
  int Swap(const std::string& a, const std::string& b) override;
  bool CopyTree(const std::string& from, const std::string& to) override;
  void ClearQuarantine(const std::string& path) override;
};

}  // namespace veyra::update::mac

#endif  // __APPLE__
