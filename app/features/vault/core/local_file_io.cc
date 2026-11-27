#include "app/features/vault/core/local_file_io.h"

#include <cstdio>
#include <filesystem>
#include <system_error>

#include "app/features/sync/core/protocol_crypto.h"
#include "app/features/vault/core/name_rules.h"
#include "app/services/crypto/crypto.h"
#include "app/services/util/utf8_path.h"

#if defined(_WIN32)
#include <io.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace veyra::vault {

namespace fs = std::filesystem;

namespace {

std::FILE* OpenFile(const fs::path& p, const char* mode) {
#if defined(_WIN32)
  std::wstring wmode(mode, mode + std::char_traits<char>::length(mode));
  return _wfopen(p.c_str(), wmode.c_str());
#else
  return std::fopen(p.c_str(), mode);
#endif
}

bool Seek(std::FILE* f, uint64_t offset) {
#if defined(_WIN32)
  return _fseeki64(f, static_cast<__int64>(offset), SEEK_SET) == 0;
#else
  return fseeko(f, static_cast<off_t>(offset), SEEK_SET) == 0;
#endif
}

bool SyncFile(std::FILE* f) {
  if (std::fflush(f) != 0) return false;
#if defined(_WIN32)
  return _commit(_fileno(f)) == 0;
#else
  return fsync(fileno(f)) == 0;
#endif
}

int64_t MtimeMs(const fs::path& p) {
#if defined(_WIN32)
  WIN32_FILE_ATTRIBUTE_DATA d;
  if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &d)) return 0;
  ULARGE_INTEGER t;
  t.LowPart = d.ftLastWriteTime.dwLowDateTime;
  t.HighPart = d.ftLastWriteTime.dwHighDateTime;
  // 100 ns ticks since 1601-01-01.
  return static_cast<int64_t>(t.QuadPart / 10000) - 11644473600000LL;
#else
  struct stat st;
  if (::stat(p.c_str(), &st) != 0) return 0;
#if defined(__APPLE__)
  return static_cast<int64_t>(st.st_mtimespec.tv_sec) * 1000 + st.st_mtimespec.tv_nsec / 1000000;
#else
  return static_cast<int64_t>(st.st_mtim.tv_sec) * 1000 + st.st_mtim.tv_nsec / 1000000;
#endif
#endif
}

FileStat StatPath(const fs::path& p) {
  FileStat s;
  std::error_code ec;
  const fs::file_status st = fs::symlink_status(p, ec);
  if (ec || !fs::exists(st)) return s;
  s.exists = true;
  s.is_dir = fs::is_directory(st);
  s.is_regular = fs::is_regular_file(st);
  if (s.is_regular) {
    s.size = static_cast<uint64_t>(fs::file_size(p, ec));
    if (ec) s.size = 0;
  }
  s.mtime_ms = MtimeMs(p);
  return s;
}

class LocalReadable : public ReadableFile {
 public:
  explicit LocalReadable(std::FILE* f) : f_(f) {}
  ~LocalReadable() override { std::fclose(f_); }
  bool ReadAt(uint64_t offset, uint8_t* out, size_t len) override {
    if (!len) return true;
    if (!Seek(f_, offset)) return false;
    return std::fread(out, 1, len, f_) == len;
  }

 private:
  std::FILE* f_;
};

// No existing file is ever replaced: the rename fails if the name is taken.
bool MoveNoReplace(const fs::path& from, const fs::path& to) {
#if defined(_WIN32)
  return MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_WRITE_THROUGH) != 0;
#else
  if (::link(from.c_str(), to.c_str()) != 0) return false;
  ::unlink(from.c_str());
  return true;
#endif
}

class LocalStaged : public StagedFile {
 public:
  LocalStaged(fs::path dir, std::string file_name, fs::path temp, std::FILE* f)
      : dir_(std::move(dir)), name_(std::move(file_name)), temp_(std::move(temp)), f_(f) {}
  ~LocalStaged() override { Discard(); }

  bool WriteAt(uint64_t offset, const uint8_t* data, size_t len) override {
    if (!f_) return false;
    if (!Seek(f_, offset)) return false;
    return std::fwrite(data, 1, len, f_) == len;
  }

  std::optional<std::string> Commit() override {
    if (!f_) return std::nullopt;
    const bool synced = SyncFile(f_);
    std::fclose(f_);
    f_ = nullptr;
    if (!synced) {
      Discard();
      return std::nullopt;
    }
#if defined(_WIN32)
    SetFileAttributesW(temp_.c_str(), FILE_ATTRIBUTE_NORMAL);
#endif
    for (int n = 0; n < 1000; ++n) {
      const fs::path target = dir_ / PathFromUtf8(DownloadName(name_, n));
      std::error_code ec;
      if (fs::exists(fs::symlink_status(target, ec))) continue;
      if (MoveNoReplace(temp_, target)) {
        temp_.clear();
#if defined(_WIN32)
        // Mark-of-the-Web (§7.2): the file came from the internet zone, without a URL.
        fs::path zone = target;
        zone += L":Zone.Identifier";
        if (std::FILE* z = OpenFile(zone, "wb")) {
          static constexpr char kZone[] = "[ZoneTransfer]\r\nZoneId=3\r\n";
          std::fwrite(kZone, 1, sizeof kZone - 1, z);
          std::fclose(z);
        }
#endif
        return PathToUtf8(target);
      }
    }
    Discard();
    return std::nullopt;
  }

  void Discard() override {
    if (f_) {
      std::fclose(f_);
      f_ = nullptr;
    }
    if (!temp_.empty()) {
      std::error_code ec;
      fs::remove(temp_, ec);
      temp_.clear();
    }
  }

 private:
  fs::path dir_;
  std::string name_;
  fs::path temp_;
  std::FILE* f_;
};

}  // namespace

std::string DownloadName(const std::string& file_name, int n) {
  if (n <= 0) return file_name;
  const NameParts p = SplitName(file_name);
  return p.stem + " (" + std::to_string(n) + ")" + p.ext;
}

FileStat LocalFileIo::Stat(const std::string& path) { return StatPath(PathFromUtf8(path)); }

std::unique_ptr<ReadableFile> LocalFileIo::OpenRead(const std::string& path) {
  std::FILE* f = OpenFile(PathFromUtf8(path), "rb");
  if (!f) return nullptr;
  return std::make_unique<LocalReadable>(f);
}

std::optional<std::vector<FileIo::DirEntry>> LocalFileIo::List(const std::string& dir) {
  std::error_code ec;
  fs::directory_iterator it(PathFromUtf8(dir), fs::directory_options::skip_permission_denied, ec);
  if (ec) return std::nullopt;
  std::vector<DirEntry> out;
  for (const fs::directory_entry& e : it) {
    DirEntry d;
    d.name = PathToUtf8(e.path().filename());
    d.stat = StatPath(e.path());
    out.push_back(std::move(d));
  }
  return out;
}

std::unique_ptr<StagedFile> LocalFileIo::CreateStaged(const std::string& dir, const std::string& file_name,
                                                       uint64_t expected_size) {
  const fs::path d = PathFromUtf8(dir);
  std::error_code ec;
  fs::create_directories(d, ec);
  const std::string tag = sync::Hex(veyra::crypto::RandomBytes(3));
  const fs::path temp = d / PathFromUtf8(file_name + "." + tag + ".vaultpart");
  std::FILE* f = OpenFile(temp, "w+b");
  if (!f) return nullptr;
#if defined(_WIN32)
  SetFileAttributesW(temp.c_str(), FILE_ATTRIBUTE_HIDDEN);
#endif
  (void)expected_size;
  return std::make_unique<LocalStaged>(d, file_name, temp, f);
}

uint64_t LocalFileIo::FreeSpace(const std::string& path) {
  std::error_code ec;
  fs::path p = PathFromUtf8(path);
  while (!p.empty() && !fs::exists(p, ec)) p = p.parent_path();
  const fs::space_info s = fs::space(p, ec);
  return ec ? 0 : static_cast<uint64_t>(s.available);
}

bool LocalFileIo::WriteWhole(const std::string& path, const Bytes& data) {
  const fs::path p = PathFromUtf8(path);
  std::error_code ec;
  fs::create_directories(p.parent_path(), ec);
  fs::path tmp = p;
  tmp += ".tmp";
  std::FILE* f = OpenFile(tmp, "wb");
  if (!f) return false;
  const bool ok = (data.empty() || std::fwrite(data.data(), 1, data.size(), f) == data.size()) && std::fflush(f) == 0;
  std::fclose(f);
  if (!ok) {
    fs::remove(tmp, ec);
    return false;
  }
  fs::rename(tmp, p, ec);
  if (ec) {
    fs::remove(tmp, ec);
    return false;
  }
  return true;
}

std::optional<Bytes> LocalFileIo::ReadWhole(const std::string& path, size_t max_bytes) {
  const fs::path p = PathFromUtf8(path);
  std::error_code ec;
  const uint64_t size = fs::file_size(p, ec);
  if (ec || size > max_bytes) return std::nullopt;
  std::FILE* f = OpenFile(p, "rb");
  if (!f) return std::nullopt;
  Bytes out(static_cast<size_t>(size));
  const bool ok = out.empty() || std::fread(out.data(), 1, out.size(), f) == out.size();
  std::fclose(f);
  if (!ok) return std::nullopt;
  return out;
}

bool LocalFileIo::Remove(const std::string& path) {
  std::error_code ec;
  fs::remove(PathFromUtf8(path), ec);
  return !ec;
}

bool LocalFileIo::RemoveTree(const std::string& dir) {
  std::error_code ec;
  fs::remove_all(PathFromUtf8(dir), ec);  // Removes links themselves, never what they point to.
  return !ec;
}

uint64_t LocalFileIo::TreeSize(const std::string& dir) {
  uint64_t total = 0;
  std::error_code ec;
  fs::recursive_directory_iterator it(PathFromUtf8(dir), fs::directory_options::skip_permission_denied, ec);
  if (ec) return 0;
  for (; it != fs::recursive_directory_iterator(); it.increment(ec)) {
    if (ec) break;
    std::error_code ec2;
    if (it->is_regular_file(ec2)) total += static_cast<uint64_t>(it->file_size(ec2));
  }
  return total;
}

}  // namespace veyra::vault
