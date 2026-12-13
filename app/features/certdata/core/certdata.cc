#include "app/features/certdata/core/certdata.h"

#include <array>
#include <system_error>

#include "app/services/update/crypto.h"
#include "app/services/update/json.h"
#include "app/services/util/utf8_path.h"

namespace veyra::certdata {
namespace {

namespace fs = std::filesystem;

constexpr ComponentSpec kComponents[] = {
    {"hfnkpimlhhgieaddgfemjhofmfblmnib", "CRLSet", "CertificateRevocation",
     {0x75, 0xda, 0xf8, 0xcb, 0x77, 0x68, 0x40, 0x33, 0x65, 0x4c, 0x97, 0xe5, 0xc5, 0x1b, 0xcd, 0x81,
      0x7b, 0x1e, 0xeb, 0x11, 0x2c, 0xe1, 0xa4, 0x33, 0x8c, 0xf5, 0x72, 0x5e, 0xed, 0xb8, 0x43, 0x97},
     "crl-set", 4 * 1024 * 1024},
    {"efniojlnjndmcbiieegkicadnoecjjef", "PKI Metadata", "PKIMetadata",
     {0x45, 0xd8, 0xe9, 0xbd, 0x9d, 0x3c, 0x21, 0x88, 0x44, 0x6a, 0x82, 0x03, 0xde, 0x42, 0x99, 0x45,
      0x66, 0x25, 0xfe, 0xb3, 0xd1, 0xf8, 0x11, 0x65, 0xb4, 0x6f, 0xd3, 0x1b, 0x21, 0x89, 0xbe, 0x9c},
     "", 8 * 1024 * 1024},
};

// Splits "1.2.3" into numbers; false if not a component version.
bool SplitVersion(std::string_view v, std::array<uint64_t, 4>* parts) {
  parts->fill(0);
  if (v.empty() || v.size() > 4 * 10) return false;
  size_t n = 0;
  size_t start = 0;
  while (true) {
    const size_t dot = v.find('.', start);
    const std::string_view part = v.substr(start, dot == std::string_view::npos ? v.npos : dot - start);
    if (part.empty() || part.size() > 9 || n >= 4) return false;
    if (part.size() > 1 && part[0] == '0') return false;
    uint64_t value = 0;
    for (char c : part) {
      if (c < '0' || c > '9') return false;
      value = value * 10 + static_cast<uint64_t>(c - '0');
    }
    (*parts)[n++] = value;
    if (dot == std::string_view::npos) break;
    start = dot + 1;
  }
  return true;
}

bool IsPlainFileName(std::string_view name) {
  if (name.empty() || name.size() > 128 || name[0] == '.') return false;
  for (char c : name) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                    c == '.' || c == '_' || c == '-';
    if (!ok) return false;
  }
  return true;
}

}  // namespace

std::span<const ComponentSpec> Components() { return kComponents; }

const ComponentSpec* FindComponent(std::string_view id) {
  for (const ComponentSpec& c : kComponents) {
    if (id == c.id) return &c;
  }
  return nullptr;
}

bool IsComponentVersion(std::string_view v) {
  std::array<uint64_t, 4> parts;
  return SplitVersion(v, &parts);
}

int CompareComponentVersions(std::string_view a, std::string_view b) {
  std::array<uint64_t, 4> pa, pb;
  SplitVersion(a, &pa);
  SplitVersion(b, &pb);
  for (size_t i = 0; i < 4; ++i) {
    if (pa[i] != pb[i]) return pa[i] < pb[i] ? -1 : 1;
  }
  return 0;
}

std::optional<std::vector<IndexEntry>> ParseIndex(std::string_view text, std::string* error) {
  auto fail = [&](const char* why) -> std::optional<std::vector<IndexEntry>> {
    if (error) *error = why;
    return std::nullopt;
  };
  if (text.size() > kMaxIndexSize) return fail("index too large");
  std::string parse_error;
  const std::optional<update::json::Value> doc = update::json::Parse(text, &parse_error);
  if (!doc || !doc->is_object()) return fail("index is not a JSON object");
  const update::json::Value* format = doc->Find("format");
  if (!format || format->integer != 1) return fail("unknown index format");
  const update::json::Value* list = doc->Find("components");
  if (!list || list->type != update::json::Value::Type::kArray) return fail("no component list");
  if (list->array.size() > 16) return fail("too many components");
  std::vector<IndexEntry> out;
  for (const update::json::Value& item : list->array) {
    if (!item.is_object()) return fail("component entry is not an object");
    const update::json::Value* id = item.Find("id");
    const update::json::Value* version = item.Find("version");
    const update::json::Value* file = item.Find("file");
    const update::json::Value* size = item.Find("size");
    const update::json::Value* sha = item.Find("sha256");
    if (!id || !id->is_string() || !version || !version->is_string() || !file ||
        !file->is_string() || !size || !size->integer || !sha || !sha->is_string()) {
      return fail("component entry incomplete");
    }
    const ComponentSpec* spec = FindComponent(id->string);
    if (!spec) continue;  // A component this Veyra does not install.
    for (const IndexEntry& e : out) {
      if (e.spec == spec) return fail("component listed twice");
    }
    IndexEntry e;
    e.spec = spec;
    e.version = version->string;
    e.file = file->string;
    e.size = *size->integer;
    if (!IsComponentVersion(e.version)) return fail("bad component version");
    if (!IsPlainFileName(e.file)) return fail("bad file name");
    if (e.size <= 0 || e.size > spec->max_size) return fail("bad file size");
    if (!update::FromHexExact(sha->string, &e.sha256)) return fail("bad sha256");
    out.push_back(std::move(e));
  }
  return out;
}

std::string FolderUrl(std::string_view feed) {
  std::string base(feed);
  while (!base.empty() && base.back() == '/') base.pop_back();
  return base + "/certdata/";
}

std::optional<std::string> ManifestVersion(std::string_view manifest_json) {
  if (manifest_json.size() > 64 * 1024) return std::nullopt;
  const std::optional<update::json::Value> doc = update::json::Parse(manifest_json);
  if (!doc || !doc->is_object()) return std::nullopt;
  const update::json::Value* v = doc->Find("version");
  if (!v || !v->is_string() || !IsComponentVersion(v->string)) return std::nullopt;
  return v->string;
}

bool IsSafeEntryName(std::string_view name) {
  if (name.empty() || name.size() > 200 || name[0] == '/') return false;
  for (char c : name) {
    if (c < 0x20 || c > 0x7e || c == '\\' || c == ':') return false;
  }
  std::string_view rest = name;
  if (rest.back() == '/') rest.remove_suffix(1);  // A folder entry.
  while (true) {
    const size_t slash = rest.find('/');
    const std::string_view part = rest.substr(0, slash);
    if (part.empty() || part == "." || part == "..") return false;
    if (slash == std::string_view::npos) break;
    rest.remove_prefix(slash + 1);
  }
  return true;
}

std::optional<std::string> HighestInstalledVersion(const fs::path& component_dir,
                                                   std::string_view required_file) {
  std::error_code ec;
  std::optional<std::string> best;
  for (fs::directory_iterator it(component_dir, ec), end; !ec && it != end; it.increment(ec)) {
    if (!it->is_directory(ec)) continue;
    const std::string name = PathToUtf8(it->path().filename());
    if (!IsComponentVersion(name)) continue;
    if (!fs::is_regular_file(it->path() / "manifest.json", ec)) continue;
    if (!required_file.empty() &&
        !fs::is_regular_file(it->path() / PathFromUtf8(required_file), ec)) {
      continue;
    }
    if (!best || CompareComponentVersions(name, *best) > 0) best = name;
  }
  return best;
}

}  // namespace veyra::certdata
