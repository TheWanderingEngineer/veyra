#include "app/features/certdata/core/install.h"

#include <cstring>
#include <fstream>
#include <iterator>
#include <optional>
#include <system_error>

#include "app/services/util/utf8_path.h"
#include "miniz.h"

namespace veyra::certdata {
namespace {

namespace fs = std::filesystem;

constexpr unsigned kMaxEntries = 64;
constexpr uint32_t kUnixTypeMask = 0170000;
constexpr uint32_t kUnixRegular = 0100000;
constexpr uint32_t kUnixDirectory = 0040000;

}  // namespace

std::string UnpackArchive(std::string_view data, const fs::path& dest, int64_t max_total) {
  mz_zip_archive zip;
  std::memset(&zip, 0, sizeof(zip));
  if (!mz_zip_reader_init_mem(&zip, data.data(), data.size(), 0)) return "not a ZIP archive";
  std::string error;
  std::error_code ec;
  int64_t total = 0;
  const mz_uint count = mz_zip_reader_get_num_files(&zip);
  if (count == 0 || count > kMaxEntries) error = "bad number of files in the archive";
  for (mz_uint i = 0; error.empty() && i < count; ++i) {
    mz_zip_archive_file_stat st;
    if (!mz_zip_reader_file_stat(&zip, i, &st)) {
      error = "unreadable archive entry";
      break;
    }
    const std::string name = st.m_filename;
    if (!IsSafeEntryName(name)) {
      error = "unsafe file name in the archive";
      break;
    }
    if (st.m_is_encrypted || !st.m_is_supported) {
      error = "unsupported archive entry";
      break;
    }
    const bool is_dir = mz_zip_reader_is_file_a_directory(&zip, i);
    // Entries made on Unix carry a file type: only folders and regular files.
    const uint32_t mode = (st.m_version_made_by >> 8) == 3 ? (st.m_external_attr >> 16) : 0;
    const uint32_t type = mode & kUnixTypeMask;
    if (type != 0 && type != (is_dir ? kUnixDirectory : kUnixRegular)) {
      error = "archive entry is not a file";
      break;
    }
    if (is_dir != (name.back() == '/')) {
      error = "unsafe file name in the archive";
      break;
    }
    const fs::path target = dest / PathFromUtf8(name);
    if (is_dir) {
      fs::create_directories(target, ec);
      if (ec) error = "cannot create a folder";
      continue;
    }
    if (st.m_uncomp_size > static_cast<mz_uint64>(max_total - total)) {
      error = "archive too large";
      break;
    }
    total += static_cast<int64_t>(st.m_uncomp_size);
    std::string bytes(static_cast<size_t>(st.m_uncomp_size), '\0');
    // Checks the CRC-32 of the entry.
    if (!mz_zip_reader_extract_to_mem(&zip, i, bytes.data(), bytes.size(), 0)) {
      error = "cannot unpack the archive";
      break;
    }
    fs::create_directories(target.parent_path(), ec);
    // A second entry with the same (case-folded) name is refused.
    if (ec || fs::exists(target, ec)) {
      error = "cannot create a file";
      break;
    }
    std::ofstream out(target, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
    if (!out) error = "cannot write a file";
  }
  mz_zip_reader_end(&zip);
  return error;
}

std::string InstallComponent(const fs::path& root, const ComponentSpec& spec, std::string_view version,
                             std::string_view crx) {
  if (!IsComponentVersion(version)) return "bad version";
  const CrxCheck check = VerifyCrx3(crx, spec.key_hash);
  if (!check.ok) return "not signed by the component's key (" + check.error + ")";
  std::error_code ec;
  const fs::path dir = root / spec.dir;
  const fs::path staging = dir / kStagingDir;
  fs::remove_all(staging, ec);
  fs::create_directories(staging, ec);
  if (ec) return "cannot create the " + std::string(spec.dir) + " folder";
  std::string error = UnpackArchive(check.archive, staging, spec.max_size * 4);
  if (error.empty()) {
    std::ifstream f(staging / "manifest.json", std::ios::binary);
    const std::string manifest((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    const std::optional<std::string> v = ManifestVersion(manifest);
    if (!v || *v != version) {
      error = "the file holds another version";
    } else if (*spec.required_file &&
               !fs::is_regular_file(staging / PathFromUtf8(spec.required_file), ec)) {
      error = std::string("the file has no ") + spec.required_file;
    }
  }
  if (error.empty()) {
    // A leftover folder of this version is not a valid install (otherwise the
    // version would not have been downloaded): replace it.
    const fs::path target = dir / PathFromUtf8(version);
    fs::remove_all(target, ec);
    fs::rename(staging, target, ec);
    if (ec) error = "cannot move the new version into place";
  }
  if (!error.empty()) fs::remove_all(staging, ec);
  return error;
}

}  // namespace veyra::certdata
