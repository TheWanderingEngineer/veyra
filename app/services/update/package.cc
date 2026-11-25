#include "app/services/update/package.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <system_error>

#include "miniz.h"

#include "app/services/util/utf8_path.h"

namespace veyra::update {
namespace {

namespace fs = std::filesystem;

fs::path U8(const std::string& p) { return veyra::PathFromUtf8(p); }

FILE* OpenFile(const fs::path& path, const char* mode) {
#if defined(_WIN32)
  std::wstring wmode(mode, mode + std::strlen(mode));
  return _wfopen(path.c_str(), wmode.c_str());
#else
  return std::fopen(path.c_str(), mode);
#endif
}

// Fixed time stamp for package entries (reproducible packages).
constexpr MZ_TIME_T kEntryTime = 1577836800;  // 2020-01-01T00:00:00Z

#if defined(_WIN32)
constexpr const char* kRequiredFiles[] = {"veyra.exe", "veyra.dll"};
#else
constexpr const char* kRequiredFiles[] = {"Veyra.app"};
#endif

size_t WriteToFile(void* opaque, mz_uint64 offset, const void* buf, size_t n) {
  FILE* f = static_cast<FILE*>(opaque);
  (void)offset;  // Entries are written sequentially from offset 0.
  return std::fwrite(buf, 1, n, f);
}

}  // namespace

std::string PackageStatement(std::string_view platform, std::string_view version,
                             int64_t size, std::string_view sha256_hex) {
  std::string s(kPackageDomain);
  s += std::string(platform) + "\n" + std::string(version) + "\n" + std::to_string(size) +
       "\n" + std::string(sha256_hex) + "\n";
  return s;
}

Signature SignPackage(const SecretSeed& seed, std::string_view platform,
                      std::string_view version, int64_t size, std::string_view sha256_hex) {
  return Ed25519Sign(seed, PackageStatement(platform, version, size, sha256_hex));
}

bool VerifyPackageSignature(const std::vector<PublicKey>& keys, std::string_view platform,
                            std::string_view version, int64_t size,
                            std::string_view sha256_hex, const Signature& signature) {
  return VerifyWithAny(keys, PackageStatement(platform, version, size, sha256_hex), signature);
}

bool IsSafeArchivePath(std::string_view name) {
  if (name.empty() || name.size() > 240) return false;
  if (name.front() == '/' || name.back() == '/') return false;
  for (char c : name) {
    const auto u = static_cast<unsigned char>(c);
    if (u < 0x20 || u == 0x7f || u >= 0x80) return false;
    if (std::strchr("\\:*?\"<>|", c)) return false;
  }
  size_t start = 0;
  while (start <= name.size()) {
    size_t end = name.find('/', start);
    if (end == std::string_view::npos) end = name.size();
    const std::string_view seg = name.substr(start, end - start);
    if (seg.empty() || seg == "." || seg == "..") return false;
    // Windows strips trailing dots/spaces, which would alias other names.
    if (seg.back() == '.' || seg.back() == ' ') return false;
    start = end + 1;
  }
  return true;
}

UnpackResult UnpackPackage(const std::string& zip_path, const std::string& dest_dir,
                           uint64_t offset, uint64_t size) {
  UnpackResult r;
  std::error_code ec;
  const fs::path dest = U8(dest_dir);
  if (fs::exists(dest, ec)) {
    r.error = "destination already exists";
    return r;
  }
  mz_zip_archive zip;
  std::memset(&zip, 0, sizeof(zip));
  if (!mz_zip_reader_init_file_v2(&zip, zip_path.c_str(), 0, offset, size)) {
    r.error = "package is not a valid zip archive";
    return r;
  }
  auto fail = [&](std::string why) {
    mz_zip_reader_end(&zip);
    fs::remove_all(dest, ec);
    r.ok = false;
    r.error = std::move(why);
    return r;
  };
  const mz_uint count = mz_zip_reader_get_num_files(&zip);
  if (count == 0 || count > kMaxPackageEntries) return fail("package has a bad entry count");
  if (!fs::create_directories(dest, ec) || ec) return fail("cannot create the version folder");

  for (mz_uint i = 0; i < count; ++i) {
    mz_zip_archive_file_stat st;
    if (!mz_zip_reader_file_stat(&zip, i, &st)) return fail("package entry is unreadable");
    const std::string name = st.m_filename;
    const bool is_dir = mz_zip_reader_is_file_a_directory(&zip, i);
    const std::string_view clean =
        is_dir && !name.empty() && name.back() == '/' ? std::string_view(name).substr(0, name.size() - 1)
                                                      : std::string_view(name);
    if (!IsSafeArchivePath(clean)) return fail("package contains an unsafe path: " + name);
    if (st.m_is_encrypted || !st.m_is_supported) return fail("package entry is not supported");
    const fs::path target = dest / U8(std::string(clean));
    if (is_dir) {
      fs::create_directories(target, ec);
      if (ec) return fail("cannot create a folder");
      continue;
    }
    r.bytes += st.m_uncomp_size;
    if (st.m_uncomp_size > kMaxUnpackedBytes || r.bytes > kMaxUnpackedBytes) {
      return fail("package is too large");
    }
    fs::create_directories(target.parent_path(), ec);
    // exclusive create: two entries with the same (case-folded) name fail.
    if (fs::exists(target, ec)) return fail("package contains a duplicate entry: " + name);
    FILE* out = OpenFile(target, "wb");
    if (!out) return fail("cannot write " + name);
    const mz_bool ok = mz_zip_reader_extract_to_callback(&zip, i, WriteToFile, out, 0);
    const bool closed = std::fclose(out) == 0;
    if (!ok || !closed) return fail("cannot unpack " + name);  // Includes CRC mismatch.
    ++r.files;
  }
  mz_zip_reader_end(&zip);
  r.ok = true;
  return r;
}

bool CreatePackage(const std::string& src_dir, const std::string& zip_path,
                   std::string* error) {
  std::error_code ec;
  const fs::path src = U8(src_dir);
  std::vector<std::string> files;
  for (fs::recursive_directory_iterator it(src, ec), end; !ec && it != end; it.increment(ec)) {
    if (!it->is_regular_file(ec)) continue;
    std::string rel = Utf8GenericPath(fs::relative(it->path(), src, ec));
    if (ec || !IsSafeArchivePath(rel)) {
      if (error) *error = "unsafe or unreadable file name: " + rel;
      return false;
    }
    files.push_back(std::move(rel));
  }
  if (ec || files.empty()) {
    if (error) *error = "cannot list " + src_dir;
    return false;
  }
  std::sort(files.begin(), files.end());
  mz_zip_archive zip;
  std::memset(&zip, 0, sizeof(zip));
  if (!mz_zip_writer_init_file_v2(&zip, zip_path.c_str(), 0, 0)) {
    if (error) *error = "cannot create " + zip_path;
    return false;
  }
  for (const std::string& rel : files) {
    FILE* in = OpenFile(src / U8(rel), "rb");
    if (!in) {
      if (error) *error = "cannot read " + rel;
      mz_zip_writer_end(&zip);
      return false;
    }
    const uint64_t size = fs::file_size(src / U8(rel), ec);
    const MZ_TIME_T t = kEntryTime;
    const mz_bool ok = mz_zip_writer_add_cfile(&zip, rel.c_str(), in, size, &t, nullptr, 0,
                                               MZ_DEFAULT_LEVEL, nullptr, 0, nullptr, 0);
    std::fclose(in);
    if (!ok) {
      if (error) *error = "cannot add " + rel + " to the package";
      mz_zip_writer_end(&zip);
      return false;
    }
  }
  const bool ok = mz_zip_writer_finalize_archive(&zip) && mz_zip_writer_end(&zip);
  if (!ok && error) *error = "cannot finish the package";
  return ok;
}

bool IsCompleteVersionDir(const std::string& dir, std::string_view version) {
  std::string marker;
  if (!ReadSmallFile(Utf8Path((fs::path(U8(dir)) / kCompleteMarker)), &marker, 64)) {
    return false;
  }
  if (marker != version) return false;
  std::error_code ec;
  for (const char* f : kRequiredFiles) {
    if (!fs::exists(U8(dir) / f, ec)) return false;
  }
  return true;
}

bool WriteCompleteMarker(const std::string& dir, std::string_view version) {
  return WriteFileAtomically(Utf8Path((U8(dir) / kCompleteMarker)), version);
}

std::FILE* OpenFileUtf8(const std::string& path, const char* mode) {
  return OpenFile(U8(path), mode);
}

std::string Utf8Path(const std::filesystem::path& path) {
  const std::u8string s = path.u8string();
  return std::string(s.begin(), s.end());
}

std::string Utf8GenericPath(const std::filesystem::path& path) {
  const std::u8string s = path.generic_u8string();
  return std::string(s.begin(), s.end());
}

bool ReadSmallFile(const std::string& path, std::string* out, size_t max_bytes) {
  FILE* f = OpenFile(U8(path), "rb");
  if (!f) return false;
  out->clear();
  char buf[4096];
  size_t n;
  bool ok = true;
  while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) {
    if (out->size() + n > max_bytes) {
      ok = false;
      break;
    }
    out->append(buf, n);
  }
  ok = ok && !std::ferror(f);
  std::fclose(f);
  return ok;
}

bool WriteFileAtomically(const std::string& path, std::string_view content) {
  const fs::path target = U8(path);
  fs::path tmp = target;
  tmp += ".tmp";
  FILE* f = OpenFile(tmp, "wb");
  if (!f) return false;
  const bool written = std::fwrite(content.data(), 1, content.size(), f) == content.size() &&
                       std::fflush(f) == 0;
  const bool closed = std::fclose(f) == 0;
  std::error_code ec;
  if (!written || !closed) {
    fs::remove(tmp, ec);
    return false;
  }
  fs::rename(tmp, target, ec);  // MoveFileExW(REPLACE_EXISTING) on Windows.
  if (ec) {
    fs::remove(tmp, ec);
    return false;
  }
  return true;
}

}  // namespace veyra::update
