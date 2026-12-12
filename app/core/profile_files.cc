#include "app/core/profile_files.h"

#include <cstdint>
#include <filesystem>
#include <system_error>

#include "app/services/util/utf8_path.h"

namespace veyra {

const std::vector<std::string_view>& ChromiumProfileFilesToRemove() {
  static const std::vector<std::string_view> names = {
      // Session restore (folders).
      "Sessions", "Sessions_Encrypted",
      // History databases.
      "History", "Top Sites", "Shortcuts", "Network Action Predictor",
      // Page address -> icon mappings (PRIV-022).
      "Favicons",
  };
  return names;
}

int CleanChromiumProfileFiles(const std::string& profile_dir) {
  if (profile_dir.empty()) return 0;
  const std::filesystem::path dir = PathFromUtf8(profile_dir);
  int removed = 0;
  for (std::string_view name : ChromiumProfileFilesToRemove()) {
    for (std::string_view suffix : {"", "-journal", "-wal", "-shm"}) {
      std::error_code ec;
      const std::filesystem::path path = dir / PathFromUtf8(std::string(name) + std::string(suffix));
      // symlink_status: a link is removed itself, never what it points to.
      if (!std::filesystem::exists(std::filesystem::symlink_status(path, ec))) continue;
      const std::uintmax_t n = std::filesystem::remove_all(path, ec);
      if (!ec && n > 0) ++removed;
    }
  }
  return removed;
}

}  // namespace veyra
