#include "app/features/newtab/core/live_catalog.h"

#include <algorithm>
#include <charconv>
#include <set>

#include "app/features/newtab/core/newtab_config.h"
#include "app/services/update/json.h"
#include "app/services/update/manifest.h"

namespace veyra::newtab {
namespace {

bool IsLowerAlnumDash(std::string_view s) {
  return std::all_of(s.begin(), s.end(),
                     [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'; });
}

// "<stem>.<ext>" with a stem of 1..64 [a-z0-9-] not starting with '-'.
bool IsFileName(std::string_view name, std::string_view ext) {
  if (name.size() <= ext.size() + 1 || name.size() > 64 + ext.size() + 1) return false;
  if (name.substr(name.size() - ext.size() - 1) != std::string(".") + std::string(ext)) return false;
  const std::string_view stem = name.substr(0, name.size() - ext.size() - 1);
  return stem.front() != '-' && IsLowerAlnumDash(stem);
}

bool IsSha256Hex(std::string_view s) {
  return s.size() == 64 &&
         std::all_of(s.begin(), s.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

bool IsPlainName(std::string_view s) {
  if (s.empty() || CodePointCount(s) > 40) return false;
  return CleanText(s, 40) == s;  // no control characters, bidi overrides or stray whitespace
}

// Adds the file names of |e| to |files|; false if one is taken already.
bool ClaimFiles(const LiveBackground& e, std::set<std::string>& files) {
  if (!files.insert(e.file).second || !files.insert(e.poster).second) return false;
  return e.preview.empty() || files.insert(e.preview).second;
}

std::vector<LiveBackground> ValidBuiltIns() {
  static const LiveBackground kEntries[] = {
      {},  // keeps the array non-empty while the table is empty; skipped below (invalid)
#include "app/features/newtab/core/live_catalog_entries.inc"
  };
  std::vector<LiveBackground> out;
  std::set<std::string> ids, files;
  for (const LiveBackground& e : kEntries) {
    if (out.size() >= kMaxLiveItems || !IsValidLiveEntry(e) || !ids.insert(e.id).second || !ClaimFiles(e, files)) {
      continue;
    }
    out.push_back(e);
  }
  return out;
}

std::vector<LiveCollection> ValidCollections() {
  static const LiveCollection kCollections[] = {
#include "app/features/newtab/core/live_collections.inc"
  };
  std::vector<LiveCollection> out;
  std::set<std::string_view> ids;
  for (const LiveCollection& c : kCollections) {
    if (!IsValidLiveId(c.id) || !IsPlainName(c.name) || c.description.size() > 120 || !ids.insert(c.id).second) {
      continue;
    }
    out.push_back(c);
  }
  return out;
}

}  // namespace

const std::vector<LiveBackground>& BuiltInLiveCatalog() {
  static const std::vector<LiveBackground> catalog = ValidBuiltIns();
  return catalog;
}

const std::vector<LiveCollection>& LiveCollections() {
  static const std::vector<LiveCollection> collections = ValidCollections();
  return collections;
}

bool IsLiveCollection(std::string_view id) {
  for (const LiveCollection& c : LiveCollections()) {
    if (c.id == id) return true;
  }
  return false;
}

bool IsValidLiveTags(std::string_view tags) {
  if (tags.size() > kMaxLiveTagChars) return false;
  if (tags.empty()) return true;
  if (tags.front() == ' ' || tags.back() == ' ' || tags.find("  ") != std::string_view::npos) return false;
  return std::all_of(tags.begin(), tags.end(), [](char c) {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == ' ';
  });
}

bool IsValidLiveId(std::string_view id) {
  return !id.empty() && id.size() <= 32 && id.front() != '-' && IsLowerAlnumDash(id);
}

bool IsLiveBackgroundValue(std::string_view value) {
  return value.substr(0, kLivePrefix.size()) == kLivePrefix && IsValidLiveId(value.substr(kLivePrefix.size()));
}

bool IsValidLiveEntry(const LiveBackground& e, std::string* why) {
  auto fail = [&](const char* what) {
    if (why) *why = (e.id.empty() ? std::string("entry") : e.id) + ": " + what;
    return false;
  };
  if (!IsValidLiveId(e.id)) return fail("invalid id");
  if (!IsPlainName(e.name)) return fail("invalid name");
  if (!IsLiveCollection(e.collection)) return fail("unknown collection");
  if (!IsValidLiveTags(e.tags)) return fail("invalid tags");
  if (!IsFileName(e.file, "webm")) return fail("invalid file name");
  if (e.bytes == 0 || e.bytes > kMaxLiveVideoBytes) return fail("invalid size");
  if (!IsSha256Hex(e.sha256)) return fail("invalid sha256");
  if (!IsFileName(e.poster, "webp")) return fail("invalid poster name");
  if (e.poster_bytes == 0 || e.poster_bytes > kMaxLivePosterBytes) return fail("invalid poster size");
  if (!IsSha256Hex(e.poster_sha256)) return fail("invalid poster sha256");
  if (e.preview.empty()) {
    if (e.preview_bytes != 0 || !e.preview_sha256.empty()) return fail("preview size or sha256 without a preview");
  } else {
    if (!IsFileName(e.preview, "webm")) return fail("invalid preview name");
    if (e.preview_bytes == 0 || e.preview_bytes > kMaxLivePreviewBytes) return fail("invalid preview size");
    if (!IsSha256Hex(e.preview_sha256)) return fail("invalid preview sha256");
  }
  if (e.width < 320 || e.width > 3840 || e.height < 180 || e.height > 2160) return fail("invalid dimensions");
  if (e.tone != "dark" && e.tone != "light") return fail("invalid tone");
  if (e.seconds < 1 || e.seconds > kMaxLiveSeconds) return fail("invalid seconds");
  return true;
}

std::optional<std::vector<LiveBackground>> ParseLiveCatalog(std::string_view json, std::string* error) {
  auto fail = [&](const std::string& why) -> std::optional<std::vector<LiveBackground>> {
    if (error) *error = why;
    return std::nullopt;
  };
  if (json.size() > 1024 * 1024) return fail("catalog too large");
  std::string parse_error;
  const std::optional<update::json::Value> doc = update::json::Parse(json, &parse_error);
  if (!doc || !doc->is_object()) return fail("not a JSON object: " + parse_error);
  const update::json::Value* items = doc->Find("items");
  if (!items || items->type != update::json::Value::Type::kArray) return fail("items missing");
  if (items->array.size() > kMaxLiveItems) return fail("too many items");
  std::vector<LiveBackground> out;
  std::set<std::string> ids, files;
  for (const update::json::Value& v : items->array) {
    if (!v.is_object()) return fail("item is not an object");
    auto text = [&](const char* key) {
      const update::json::Value* f = v.Find(key);
      return f && f->is_string() ? f->string : std::string();
    };
    auto number = [&](const char* key) -> int64_t {
      const update::json::Value* f = v.Find(key);
      return f && f->integer ? *f->integer : -1;
    };
    LiveBackground e;
    e.id = text("id");
    e.name = text("name");
    e.collection = text("collection");
    e.tags = text("tags");
    e.file = text("file");
    e.sha256 = text("sha256");
    e.poster = text("poster");
    e.poster_sha256 = text("posterSha256");
    e.preview = text("preview");
    e.preview_sha256 = text("previewSha256");
    e.tone = text("tone");
    const int64_t bytes = number("bytes"), poster_bytes = number("posterBytes"), preview_bytes = number("previewBytes");
    const int64_t seconds = number("seconds");
    const int64_t width = number("width"), height = number("height");
    e.bytes = bytes > 0 ? static_cast<uint64_t>(bytes) : 0;
    e.poster_bytes = poster_bytes > 0 ? static_cast<uint64_t>(poster_bytes) : 0;
    e.preview_bytes = preview_bytes > 0 ? static_cast<uint64_t>(preview_bytes) : 0;
    e.seconds = seconds > 0 && seconds <= kMaxLiveSeconds ? static_cast<int>(seconds) : 0;
    e.width = width > 0 && width < 100000 ? static_cast<int>(width) : 0;
    e.height = height > 0 && height < 100000 ? static_cast<int>(height) : 0;
    std::string why;
    if (!IsValidLiveEntry(e, &why)) return fail(why);
    if (!ids.insert(e.id).second) return fail(e.id + ": repeated id");
    if (!ClaimFiles(e, files)) return fail(e.id + ": repeated file name");
    out.push_back(std::move(e));
  }
  return out;
}

const LiveBackground* FindLive(const std::vector<LiveBackground>& catalog, std::string_view id) {
  for (const LiveBackground& e : catalog) {
    if (e.id == id) return &e;
  }
  return nullptr;
}

std::optional<LiveFile> FindLiveFile(const std::vector<LiveBackground>& catalog, std::string_view name) {
  for (const LiveBackground& e : catalog) {
    if (e.file == name) return LiveFile{&e, LiveFileKind::kVideo};
    if (e.poster == name) return LiveFile{&e, LiveFileKind::kPoster};
    if (!e.preview.empty() && e.preview == name) return LiveFile{&e, LiveFileKind::kPreview};
  }
  return std::nullopt;
}

std::string LiveFileUrl(std::string_view base, std::string_view file) {
  if (base.empty() || base.back() != '/' || !update::IsValidFeedUrl(base)) return {};
  if (!IsFileName(file, "webm") && !IsFileName(file, "webp")) return {};
  return std::string(base) + std::string(kLiveFeedFolder) + std::string(file);
}

std::vector<std::string> StaleLiveFiles(const std::vector<LiveBackground>& catalog,
                                        const std::vector<CacheFile>& files) {
  std::vector<std::string> out;
  for (const CacheFile& f : files) {
    std::string_view name = f.name;
    const bool part = name.size() > 5 && name.substr(name.size() - 5) == ".part";
    if (part) name.remove_suffix(5);
    const std::optional<LiveFile> known = FindLiveFile(catalog, name);
    const bool keep = known && (part ? f.size < known->bytes() : f.size == known->bytes());
    if (!keep) out.push_back(f.name);
  }
  return out;
}

std::set<std::string> LiveIdsInUse(const std::vector<std::string>& backgrounds) {
  std::set<std::string> out;
  for (const std::string& value : backgrounds) {
    if (IsLiveBackgroundValue(value)) out.insert(value.substr(kLivePrefix.size()));
  }
  return out;
}

std::vector<std::string> UnusedLiveVideos(const std::vector<LiveBackground>& catalog,
                                          const std::set<std::string>& downloaded,
                                          const std::set<std::string>& in_use, const std::set<std::string>& keep) {
  std::vector<std::string> out;
  for (const std::string& id : downloaded) {
    if (FindLive(catalog, id) && !in_use.count(id) && !keep.count(id)) out.push_back(id);
  }
  return out;
}

std::vector<std::string> PreviewsToEvict(std::vector<PreviewUse> previews, uint64_t cap, std::string_view keep) {
  uint64_t total = 0;
  for (const PreviewUse& p : previews) total += p.size;
  // Oldest use first (ties: by name, so the choice is stable).
  std::sort(previews.begin(), previews.end(), [](const PreviewUse& a, const PreviewUse& b) {
    return a.last_used != b.last_used ? a.last_used < b.last_used : a.name < b.name;
  });
  std::vector<std::string> out;
  for (const PreviewUse& p : previews) {
    if (total <= cap) break;
    if (p.name == keep) continue;
    out.push_back(p.name);
    total -= p.size;
  }
  return out;
}

std::optional<std::pair<uint64_t, uint64_t>> ParseByteRange(std::string_view header, uint64_t size,
                                                            bool* unsatisfiable) {
  *unsatisfiable = false;
  constexpr std::string_view kUnit = "bytes=";
  if (header.substr(0, kUnit.size()) != kUnit) return std::nullopt;
  std::string_view spec = header.substr(kUnit.size());
  while (!spec.empty() && spec.front() == ' ') spec.remove_prefix(1);
  while (!spec.empty() && spec.back() == ' ') spec.remove_suffix(1);
  if (spec.find(',') != std::string_view::npos) return std::nullopt;  // several ranges: send it all
  const size_t dash = spec.find('-');
  if (dash == std::string_view::npos) return std::nullopt;
  auto number = [](std::string_view s, uint64_t* out) {
    if (s.empty() || s.size() > 19) return false;
    auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), *out);
    return ec == std::errc() && ptr == s.data() + s.size();
  };
  const std::string_view a = spec.substr(0, dash), b = spec.substr(dash + 1);
  uint64_t first = 0, last = 0;
  if (a.empty()) {  // suffix: the last |b| bytes
    uint64_t n = 0;
    if (!number(b, &n)) return std::nullopt;
    if (n == 0 || size == 0) {
      *unsatisfiable = true;
      return std::nullopt;
    }
    n = std::min(n, size);
    return std::make_pair(size - n, size - 1);
  }
  if (!number(a, &first)) return std::nullopt;
  if (b.empty()) {
    last = size == 0 ? 0 : size - 1;
  } else if (!number(b, &last) || last < first) {
    return std::nullopt;
  }
  if (first >= size) {
    *unsatisfiable = true;
    return std::nullopt;
  }
  return std::make_pair(first, std::min(last, size - 1));
}

}  // namespace veyra::newtab
