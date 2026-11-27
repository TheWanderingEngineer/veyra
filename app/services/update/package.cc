#include "app/services/update/package.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <set>
#include <system_error>

#if !defined(_WIN32)
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "miniz.h"

#include "app/services/util/utf8_path.h"

namespace veyra::update {
namespace {

namespace fs = std::filesystem;

fs::path U8(const std::string& p) { return veyra::PathFromUtf8(p); }

// Characters allowed in archive paths and link targets (see IsSafeArchivePath).
bool SafeChars(std::string_view s) {
  for (char c : s) {
    const auto u = static_cast<unsigned char>(c);
    if (u < 0x20 || u == 0x7f || u >= 0x80) return false;
    if (std::strchr("\\:*?\"<>|", c)) return false;
  }
  return true;
}

uint16_t Le16(const unsigned char* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t Le32(const unsigned char* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
         (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}
void PutLe16(unsigned char* p, uint16_t v) {
  p[0] = static_cast<unsigned char>(v);
  p[1] = static_cast<unsigned char>(v >> 8);
}
void PutLe32(unsigned char* p, uint32_t v) {
  for (int i = 0; i < 4; ++i) p[i] = static_cast<unsigned char>(v >> (8 * i));
}

// The zip spec's "version made by" for Unix (host 3), spec version 2.0.
constexpr uint16_t kMadeByUnix = (3 << 8) | 20;

// True if a strict prefix ("a", "a/b" of "a/b/c") of |path| is in |links|.
bool BelowLink(std::string_view path, const std::set<std::string, std::less<>>& links) {
  for (size_t slash = path.find('/'); slash != std::string_view::npos;
       slash = path.find('/', slash + 1)) {
    if (links.count(path.substr(0, slash))) return true;
  }
  return false;
}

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
constexpr const char* kRequiredFiles[] = {"Veyra.app/Contents/MacOS/Veyra"};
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
  if (!SafeChars(name)) return false;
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

bool IsSafeSymlinkTarget(std::string_view link, std::string_view target) {
  if (!IsSafeArchivePath(link)) return false;
  if (target.empty() || target.size() > 240 || target.front() == '/' || target.back() == '/') {
    return false;
  }
  if (!SafeChars(target)) return false;
  // Depth of the link's folder below the package root.
  size_t depth = static_cast<size_t>(std::count(link.begin(), link.end(), '/'));
  bool leading = true;  // ".." allowed only before the first normal segment.
  size_t start = 0;
  while (start <= target.size()) {
    size_t end = target.find('/', start);
    if (end == std::string_view::npos) end = target.size();
    const std::string_view seg = target.substr(start, end - start);
    if (seg.empty() || seg == ".") return false;
    if (seg == "..") {
      if (!leading || depth == 0) return false;
      --depth;
    } else {
      leading = false;
      if (seg.back() == '.' || seg.back() == ' ') return false;
    }
    start = end + 1;
  }
  return !leading;  // A target of only ".." segments names a folder above the link: refused.
}

bool SetZipUnixModes(const std::string& zip_path,
                     const std::vector<std::pair<std::string, uint32_t>>& modes,
                     std::string* error) {
  auto fail = [&](const char* why) {
    if (error) *error = why;
    return false;
  };
  std::error_code ec;
  const uint64_t file_size = fs::file_size(U8(zip_path), ec);
  // Packages stay below 2 GB (kMaxPackageBytes): long offsets suffice.
  if (ec || file_size < 22 || file_size > uint64_t{0x7fffffff}) {
    return fail("cannot read the package to set file modes");
  }
  FILE* f = OpenFile(U8(zip_path), "r+b");
  if (!f) return fail("cannot open the package to set file modes");
  auto close_fail = [&](const char* why) {
    std::fclose(f);
    return fail(why);
  };
  auto read_at = [&](uint64_t ofs, size_t n, std::string* out) {
    out->assign(n, '\0');
    return std::fseek(f, static_cast<long>(ofs), SEEK_SET) == 0 &&
           std::fread(out->data(), 1, n, f) == n;
  };
  // End of central directory record (no zip64: packages stay below 2 GB and
  // 65535 entries; miniz writes no archive comment, but up to 64 KB is allowed).
  const size_t tail_size = static_cast<size_t>(std::min<uint64_t>(file_size, 22 + 65535));
  std::string tail;
  if (!read_at(file_size - tail_size, tail_size, &tail)) return close_fail("cannot read the package");
  const auto* t = reinterpret_cast<const unsigned char*>(tail.data());
  size_t eocd = std::string::npos;
  for (size_t i = tail_size - 22 + 1; i-- > 0;) {
    if (Le32(t + i) == 0x06054b50) {
      eocd = i;
      break;
    }
  }
  if (eocd == std::string::npos) return close_fail("package has no zip directory");
  const uint16_t entries = Le16(t + eocd + 10);
  const uint32_t cd_size = Le32(t + eocd + 12);
  const uint32_t cd_ofs = Le32(t + eocd + 16);
  if (entries == 0xFFFF || cd_ofs == 0xFFFFFFFFu ||
      uint64_t{cd_ofs} + cd_size > file_size - tail_size + eocd) {
    return close_fail("package zip directory is not supported");
  }
  std::string dir;
  if (!read_at(cd_ofs, cd_size, &dir)) return close_fail("cannot read the package's zip directory");
  auto* cd = reinterpret_cast<unsigned char*>(dir.data());
  size_t p = 0;
  size_t set = 0;
  for (uint16_t i = 0; i < entries; ++i) {
    if (p + 46 > cd_size || Le32(cd + p) != 0x02014b50) return close_fail("package zip directory is damaged");
    const size_t name_len = Le16(cd + p + 28);
    const size_t next = p + 46 + name_len + Le16(cd + p + 30) + Le16(cd + p + 32);
    if (next > cd_size) return close_fail("package zip directory is damaged");
    const std::string_view name(reinterpret_cast<const char*>(cd + p + 46), name_len);
    for (const auto& [n, mode] : modes) {
      if (n != name) continue;
      PutLe16(cd + p + 4, kMadeByUnix);
      PutLe32(cd + p + 38, mode << 16);
      ++set;
      break;
    }
    p = next;
  }
  if (set != modes.size()) return close_fail("package is missing an entry whose mode was to be set");
  if (std::fseek(f, static_cast<long>(cd_ofs), SEEK_SET) != 0 ||
      std::fwrite(cd, 1, cd_size, f) != cd_size) {
    return close_fail("cannot write the package's file modes");
  }
  return std::fclose(f) == 0 || fail("cannot write the package's file modes");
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
    fs::remove_all(dest, ec);  // Never follows links.
    r.ok = false;
    r.error = std::move(why);
    return r;
  };
  const mz_uint count = mz_zip_reader_get_num_files(&zip);
  if (count == 0 || count > kMaxPackageEntries) return fail("package has a bad entry count");
  // Unix mode of an entry (0 for entries made on other systems).
  auto unix_mode = [](const mz_zip_archive_file_stat& st) -> uint32_t {
    return (st.m_version_made_by >> 8) == 3 ? (st.m_external_attr >> 16) : 0;
  };
  // Symbolic links first: no entry may lie below one (so no write ever goes
  // through a link), and they are created after every file.
  std::set<std::string, std::less<>> links;
  for (mz_uint i = 0; i < count; ++i) {
    mz_zip_archive_file_stat st;
    if (!mz_zip_reader_file_stat(&zip, i, &st)) return fail("package entry is unreadable");
    if ((unix_mode(st) & kUnixTypeMask) == kUnixSymlink) links.insert(st.m_filename);
  }
#if defined(_WIN32)
  if (!links.empty()) return fail("package contains a symbolic link: " + *links.begin());
#endif
  if (!fs::create_directories(dest, ec) || ec) return fail("cannot create the version folder");

  std::vector<std::pair<fs::path, std::string>> pending_links;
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
    if (BelowLink(clean, links)) return fail("package contains an entry inside a link: " + name);
    const fs::path target = dest / U8(std::string(clean));
    const uint32_t mode = unix_mode(st);
    if (is_dir) {
      fs::create_directories(target, ec);
      if (ec) return fail("cannot create a folder");
      continue;
    }
    if ((mode & kUnixTypeMask) == kUnixSymlink) {
      if (st.m_uncomp_size == 0 || st.m_uncomp_size > 240) return fail("package has a bad link: " + name);
      std::string link_target(static_cast<size_t>(st.m_uncomp_size), '\0');
      if (!mz_zip_reader_extract_to_mem(&zip, i, link_target.data(), link_target.size(), 0)) {
        return fail("cannot unpack " + name);
      }
      if (!IsSafeSymlinkTarget(clean, link_target)) return fail("package contains an unsafe link: " + name);
      pending_links.emplace_back(target, std::move(link_target));
      continue;
    }
    if (mode != 0 && (mode & kUnixTypeMask) != kUnixRegular) {
      return fail("package entry is not a regular file: " + name);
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
#if !defined(_WIN32)
    // Execute bits as packaged (the bundle's executables); nothing else.
    if (mode != 0 && ::chmod(target.c_str(), (mode & 0111) ? 0755 : 0644) != 0) {
      return fail("cannot set the mode of " + name);
    }
#endif
    ++r.files;
  }
#if !defined(_WIN32)
  for (const auto& [path, link_target] : pending_links) {
    fs::create_directories(path.parent_path(), ec);
    if (fs::symlink_status(path, ec).type() != fs::file_type::not_found) {
      return fail("package contains a duplicate entry: " + Utf8Path(path.filename()));
    }
    if (::symlink(link_target.c_str(), path.c_str()) != 0) {
      return fail("cannot create a link in the version folder");
    }
    ++r.links;
  }
#endif
  mz_zip_reader_end(&zip);
  r.ok = true;
  return r;
}

bool CreatePackage(const std::string& src_dir, const std::string& zip_path,
                   std::string* error) {
  std::error_code ec;
  const fs::path src = U8(src_dir);
  struct Entry {
    std::string rel;
    bool link = false;
    std::string target;  // Links only.
    uint32_t mode = 0;   // Unix mode (macOS packages); 0 = not recorded (Windows).
  };
  std::vector<Entry> entries;
  // Links to folders are not followed (directory_options::none).
  for (fs::recursive_directory_iterator it(src, ec), end; !ec && it != end; it.increment(ec)) {
    Entry e;
#if defined(_WIN32)
    if (!it->is_regular_file(ec)) continue;
#else
    const fs::file_status status = it->symlink_status(ec);
    if (ec) break;
    if (fs::is_symlink(status)) {
      e.link = true;
      e.target = Utf8GenericPath(fs::read_symlink(it->path(), ec));
      e.mode = kUnixSymlink | 0755;
    } else if (fs::is_regular_file(status)) {
      const bool exec = (status.permissions() & fs::perms::owner_exec) != fs::perms::none;
      e.mode = kUnixRegular | (exec ? 0755 : 0644);
    } else {
      continue;
    }
#endif
    // Lexically: fs::relative() would resolve a link to its target.
    e.rel = Utf8GenericPath(it->path().lexically_relative(src));
    if (ec || !IsSafeArchivePath(e.rel)) {
      if (error) *error = "unsafe or unreadable file name: " + e.rel;
      return false;
    }
    if (e.link && !IsSafeSymlinkTarget(e.rel, e.target)) {
      if (error) *error = "link leaves the package or has an unsafe target: " + e.rel;
      return false;
    }
    entries.push_back(std::move(e));
  }
  if (ec || entries.empty()) {
    if (error) *error = "cannot list " + src_dir;
    return false;
  }
  std::sort(entries.begin(), entries.end(),
            [](const Entry& a, const Entry& b) { return a.rel < b.rel; });
  mz_zip_archive zip;
  std::memset(&zip, 0, sizeof(zip));
  if (!mz_zip_writer_init_file_v2(&zip, zip_path.c_str(), 0, 0)) {
    if (error) *error = "cannot create " + zip_path;
    return false;
  }
  std::vector<std::pair<std::string, uint32_t>> modes;
  for (const Entry& e : entries) {
    MZ_TIME_T t = kEntryTime;
    mz_bool ok = MZ_FALSE;
    if (e.link) {
      ok = mz_zip_writer_add_mem_ex_v2(&zip, e.rel.c_str(), e.target.data(), e.target.size(),
                                       nullptr, 0, MZ_NO_COMPRESSION, 0, 0, &t, nullptr, 0,
                                       nullptr, 0);
    } else {
      FILE* in = OpenFile(src / U8(e.rel), "rb");
      if (!in) {
        if (error) *error = "cannot read " + e.rel;
        mz_zip_writer_end(&zip);
        return false;
      }
      const uint64_t size = fs::file_size(src / U8(e.rel), ec);
      ok = mz_zip_writer_add_cfile(&zip, e.rel.c_str(), in, size, &t, nullptr, 0,
                                   MZ_DEFAULT_LEVEL, nullptr, 0, nullptr, 0);
      std::fclose(in);
    }
    if (!ok) {
      if (error) *error = "cannot add " + e.rel + " to the package";
      mz_zip_writer_end(&zip);
      return false;
    }
    if (e.mode != 0) modes.emplace_back(e.rel, e.mode);
  }
  const bool ok = mz_zip_writer_finalize_archive(&zip) && mz_zip_writer_end(&zip);
  if (!ok) {
    if (error) *error = "cannot finish the package";
    return false;
  }
  return modes.empty() || SetZipUnixModes(zip_path, modes, error);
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
