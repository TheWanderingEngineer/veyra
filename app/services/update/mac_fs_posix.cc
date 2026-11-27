#include "app/services/update/mac_fs_posix.h"

#if defined(__APPLE__)

#include <copyfile.h>
#include <errno.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>

#include <filesystem>
#include <system_error>

#include "app/services/update/package.h"
#include "app/services/util/utf8_path.h"

namespace veyra::update::mac {
namespace {

namespace stdfs = std::filesystem;

constexpr char kQuarantine[] = "com.apple.quarantine";

}  // namespace

bool PosixFileSystem::Exists(const std::string& path) {
  struct stat st;
  return ::lstat(path.c_str(), &st) == 0;
}

bool PosixFileSystem::ReadFile(const std::string& path, std::string* out) {
  return ReadSmallFile(path, out, 1 << 20);
}

bool PosixFileSystem::WriteFile(const std::string& path, std::string_view content) {
  return WriteFileAtomically(path, content);
}

bool PosixFileSystem::RemoveFile(const std::string& path) {
  return ::unlink(path.c_str()) == 0 || errno == ENOENT;
}

bool PosixFileSystem::MakeDirs(const std::string& path) {
  std::error_code ec;
  stdfs::create_directories(PathFromUtf8(path), ec);
  return stdfs::is_directory(PathFromUtf8(path), ec);
}

bool PosixFileSystem::RemoveTree(const std::string& path) {
  std::error_code ec;
  stdfs::remove_all(PathFromUtf8(path), ec);  // Removes links, never follows them.
  return !Exists(path);
}

std::vector<std::string> PosixFileSystem::List(const std::string& dir) {
  std::vector<std::string> names;
  std::error_code ec;
  for (stdfs::directory_iterator it(PathFromUtf8(dir), ec), end; !ec && it != end;
       it.increment(ec)) {
    names.push_back(PathToUtf8(it->path().filename()));
  }
  return names;
}

int PosixFileSystem::Rename(const std::string& from, const std::string& to) {
  return ::rename(from.c_str(), to.c_str()) == 0 ? 0 : errno;
}

int PosixFileSystem::Swap(const std::string& a, const std::string& b) {
  return ::renamex_np(a.c_str(), b.c_str(), RENAME_SWAP) == 0 ? 0 : errno;
}

bool PosixFileSystem::CopyTree(const std::string& from, const std::string& to) {
  if (Exists(to)) return false;
  // Data, modes, extended attributes; links copied as links.
  return ::copyfile(from.c_str(), to.c_str(), nullptr,
                    COPYFILE_ALL | COPYFILE_RECURSIVE | COPYFILE_NOFOLLOW) == 0;
}

void PosixFileSystem::ClearQuarantine(const std::string& path) {
  ::removexattr(path.c_str(), kQuarantine, XATTR_NOFOLLOW);
  std::error_code ec;
  for (stdfs::recursive_directory_iterator it(PathFromUtf8(path), ec), end; !ec && it != end;
       it.increment(ec)) {
    ::removexattr(it->path().c_str(), kQuarantine, XATTR_NOFOLLOW);
  }
}

}  // namespace veyra::update::mac

#endif  // __APPLE__
