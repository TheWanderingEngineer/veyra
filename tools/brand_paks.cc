// Build-time tool: puts Veyra's name into CEF's locale packs (LIC-002,
// KNOWN_GAPS #12; see app/services/branding/pak_rebrand.h). Run after CEF's
// locales are copied next to veyra.exe; running it twice changes nothing.
//
// Usage: veyra_brand_paks <locales folder>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>

#include "app/services/branding/pak_rebrand.h"

namespace fs = std::filesystem;
using veyra::branding::Pak;

namespace {

bool ReadFile(const fs::path& path, std::string& out) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  out.assign(std::istreambuf_iterator<char>(in), {});
  return true;
}

bool WriteFileAtomic(const fs::path& path, const std::string& data) {
  fs::path tmp = path;
  tmp += L".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out.write(data.data(), static_cast<std::streamsize>(data.size()))) return false;
  }
  std::error_code ec;
  fs::rename(tmp, path, ec);
  return !ec;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::fprintf(stderr, "usage: veyra_brand_paks <locales folder>\n");
    return 2;
  }
  const fs::path dir = fs::path(argv[1]);
  std::string bytes;
  Pak english;
  if (!ReadFile(dir / "en-US.pak", bytes) || !veyra::branding::ParsePak(bytes, english)) {
    std::fprintf(stderr, "veyra_brand_paks: cannot read %s\n", (dir / "en-US.pak").string().c_str());
    return 1;
  }
  const auto skip = veyra::branding::ProtectedIds(english);
  int files = 0, strings = 0, failed = 0;
  std::error_code ec;
  for (const auto& item : fs::directory_iterator(dir, ec)) {
    if (item.path().extension() != ".pak") continue;
    Pak pak;
    if (!ReadFile(item.path(), bytes) || !veyra::branding::ParsePak(bytes, pak)) {
      std::fprintf(stderr, "veyra_brand_paks: skipped unreadable %s\n", item.path().string().c_str());
      ++failed;
      continue;
    }
    const bool is_english = item.path().filename().string().rfind("en", 0) == 0;
    const int changed = veyra::branding::Rebrand(pak, skip, is_english);
    if (changed == 0) continue;
    if (!WriteFileAtomic(item.path(), veyra::branding::SerializePak(pak))) {
      std::fprintf(stderr, "veyra_brand_paks: cannot write %s\n", item.path().string().c_str());
      return 1;
    }
    ++files;
    strings += changed;
  }
  std::printf("veyra_brand_paks: %d strings in %d packs (%zu credit strings kept)\n", strings, files, skip.size());
  return failed ? 1 : 0;
}
