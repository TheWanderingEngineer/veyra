// Names in Veyra Vault (docs/VAULT_SPEC.md §3.1, §3.2, §3.3 "keep both"): validation of names the user types,
// repair of names coming from the OS, folding for name tags, "keep both" and conflict-copy names, tag
// normalization, and the file category (for filters and icons) from mime type and extension.
// CONTRACT HEADER (2026-11-27). Pure functions, no CEF. Must agree with the Go reference (vectors 6, 7).
// Covers: VLT-003, VLT-006, VLT-009

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "app/features/vault/core/vault_types.h"

namespace veyra::vault {

// Why a typed name is refused ("" = valid). User-visible sentences, e.g. "Names can't contain : * ? \" < > |".
std::string NameProblem(std::string_view utf8);
// NFC + repair for names from the OS / clipboard / pages: forbidden characters -> '_', trimmed, cut to 255 bytes
// on a character boundary, reserved Windows names get '_' appended, empty -> |fallback|.
std::string RepairName(std::string_view utf8, std::string_view fallback = "Untitled");
// NFC, then ASCII A-Z -> a-z (§3.2). nullopt for invalid UTF-8.
std::optional<std::string> Fold(std::string_view utf8);

// Split for "keep both": the extension is the part after the last '.' if it is 1..10 characters and the name
// does not start with that dot ("archive.tar.gz" -> {"archive.tar", ".gz"}; ".bashrc" -> {".bashrc", ""}).
struct NameParts {
  std::string stem;
  std::string ext;  // with the dot, or ""
};
NameParts SplitName(std::string_view name);
// "stem (n).ext", n >= 2.
std::string NumberedName(std::string_view name, int n);
// "stem (conflict from <device, <= 40 chars> YYYY-MM-DD HH-MM).ext" in the writer's local time.
std::string ConflictName(std::string_view name, std::string_view device_name, int64_t local_ms_since_epoch,
                         int utc_offset_minutes);
// Note title from text: first non-empty line, trimmed, <= 60 characters, else "Note".
std::string TitleFromText(std::string_view text);

// Tags: NFC, trimmed, 1..64 characters, no control characters; duplicates by Fold removed; <= 32 kept.
std::vector<std::string> NormalizeTags(const std::vector<std::string>& tags);

// "folder" | "image" | "video" | "audio" | "document" | "archive" | "code" | "note" | "link" | "other".
Category CategoryFor(NodeKind kind, std::string_view mime, std::string_view name);
// Best mime type from the extension (and, if given, the first bytes: PNG/JPEG/GIF/WebP/PDF/MP4/ZIP magic).
std::string GuessMime(std::string_view name, const uint8_t* head = nullptr, size_t head_len = 0);
// True if veyra://vault-file may serve it inline in a tab (§11.5 allow-list); |*served_type| gets the
// Content-Type to send (e.g. text/html is served as text/plain;charset=utf-8).
bool ViewableInTab(std::string_view mime, std::string* served_type);

// Lowercase extension without the dot ("" if none), for display and `ext:` search.
std::string Extension(std::string_view name);

}  // namespace veyra::vault
