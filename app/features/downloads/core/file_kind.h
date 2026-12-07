// What kind of file a download is (DL-008, Smart Downloads): the category the
// downloads page groups and filters by. CEF-free; unit tested in
// tests/unit/downloads_file_kind_test.cc.
//
// Three sources, from most to least reliable:
//   1. the file's signature (its first bytes, read from a finished file only,
//      never more than kSignatureBytes);
//   2. the file name's extension;
//   3. the MIME type the server sent.
// A "strong" signature (PDF, PNG, JPEG, an executable, RAR, ...) decides on
// its own: "photo.php" that is really a PNG is an image. A container
// signature (ZIP, OLE2, ISO media, Matroska, Ogg, gzip) only says "some
// archive / document / media": a known extension decides then (.docx is a
// ZIP but a document, .m4a an MP4 but audio), else the container's own kind.
// Only the downloads list is organized: files on disk are never moved or
// renamed.

#pragma once

#include <cstddef>
#include <optional>
#include <string_view>

namespace veyra::downloads {

// The categories of veyra://downloads/. Sent over the bridge by name
// (KindName): never rename the strings.
enum class Kind {
  kDocument,  // "documents": PDF, Office, text, e-books, saved pages
  kImage,     // "images"
  kVideo,     // "video"
  kAudio,     // "audio"
  kArchive,   // "archives": ZIP, 7z, RAR, tar, disk images (ISO)
  kApp,       // "apps": programs and installers (EXE, MSI, DMG, PKG, APK, ...)
  kCode,      // "code": source, scripts, data (JSON, CSV, SQL, SQLite, XML)
  kOther,     // "other"
};

// How many leading bytes the signature check reads.
inline constexpr size_t kSignatureBytes = 64;

std::string_view KindName(Kind kind);

// From the extension of |file_name| (case-insensitive); nullopt if unknown.
std::optional<Kind> KindFromExtension(std::string_view file_name);

// From a MIME type ("image/png; charset=..."); nullopt if unknown or generic
// (application/octet-stream).
std::optional<Kind> KindFromMime(std::string_view mime);

// From the first bytes of a file. |strong| tells whether the signature
// decides on its own (see above).
struct SignatureKind {
  Kind kind = Kind::kOther;
  bool strong = false;
};
std::optional<SignatureKind> KindFromSignature(std::string_view head);

// The category: signature, else extension, else MIME type, else kOther.
// |head| may be empty (an unfinished or missing file).
Kind DetectKind(std::string_view file_name, std::string_view mime, std::string_view head = {});

}  // namespace veyra::downloads
