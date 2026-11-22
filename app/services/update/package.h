// Update packages (UPD-002, UPD-004, ADR-0004): a zip (deflate, via miniz
// 3.0.2) of one version folder of the install layout. No CEF dependency;
// used by the browser (unpack a staged update), the installer (unpack its
// payload) and veyra_release_tool (create + sign).
//
// The package signature is an Ed25519 signature over a short statement that
// binds the package's SHA-256 and size to platform and version
// (PackageStatement), so a package can be verified on its own (installer
// payload) while being hashed in a stream, never loaded into memory.

#pragma once

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "app/services/update/crypto.h"

namespace veyra::update {

inline constexpr std::string_view kPackageDomain = "veyra-package-v1\n";
// Written last into an unpacked version folder: its content is the version.
// A folder without it is incomplete and never launched.
inline constexpr char kCompleteMarker[] = ".veyra-complete";
inline constexpr size_t kMaxPackageEntries = 10000;
inline constexpr uint64_t kMaxUnpackedBytes = uint64_t{4} * 1024 * 1024 * 1024;

std::string PackageStatement(std::string_view platform, std::string_view version,
                             int64_t size, std::string_view sha256_hex);
Signature SignPackage(const SecretSeed& seed, std::string_view platform,
                      std::string_view version, int64_t size, std::string_view sha256_hex);
bool VerifyPackageSignature(const std::vector<PublicKey>& keys, std::string_view platform,
                            std::string_view version, int64_t size,
                            std::string_view sha256_hex, const Signature& signature);

// Entry names allowed inside a package: relative, '/'-separated, no empty,
// "." or ".." segments, no drive letters, backslashes, controls or the
// characters Windows forbids in names, ≤ 240 chars. Blocks "zip slip".
bool IsSafeArchivePath(std::string_view name);

struct UnpackResult {
  bool ok = false;
  std::string error;
  uint64_t files = 0;
  uint64_t bytes = 0;
};

// Unpacks the zip at |zip_path| (starting |offset| bytes into the file, for
// the installer's appended payload; |size| 0 = to the end) into |dest_dir|,
// which must not exist yet. On failure |dest_dir| is removed again.
UnpackResult UnpackPackage(const std::string& zip_path, const std::string& dest_dir,
                           uint64_t offset = 0, uint64_t size = 0);

// Zips every regular file under |src_dir| (sorted, fixed timestamps:
// identical input gives an identical package). Release tool only.
bool CreatePackage(const std::string& src_dir, const std::string& zip_path,
                   std::string* error);

// True if |dir| is a complete version folder of |version|: the marker holds
// the version and the browser's executable and library exist.
bool IsCompleteVersionDir(const std::string& dir, std::string_view version);
// Writes the marker (last step of unpacking).
bool WriteCompleteMarker(const std::string& dir, std::string_view version);

// UTF-8 string of a path (C++20's u8string() returns std::u8string).
std::string Utf8Path(const std::filesystem::path& path);
std::string Utf8GenericPath(const std::filesystem::path& path);  // '/' separators

// fopen with a UTF-8 path (_wfopen on Windows).
std::FILE* OpenFileUtf8(const std::string& path, const char* mode);

// Small file helpers (UTF-8 paths).
bool ReadSmallFile(const std::string& path, std::string* out, size_t max_bytes = 1 << 20);
// Writes |path| via a temporary file and rename, so readers see the old or
// the new content, never a torn file.
bool WriteFileAtomically(const std::string& path, std::string_view content);

}  // namespace veyra::update
