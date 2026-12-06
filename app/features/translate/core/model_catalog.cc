#include "app/features/translate/core/model_catalog.h"

#include <algorithm>
#include <set>

#include "app/services/update/json.h"
#include "app/services/update/manifest.h"

namespace veyra::translate {
namespace {

#include "app/features/translate/core/model_catalog_entries.inc"

bool IsSha256Hex(std::string_view s) {
  return s.size() == 64 &&
         std::all_of(s.begin(), s.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

bool IsKind(std::string_view kind) {
  return kind == "model" || kind == "lex" || kind == "vocab" || kind == "srcvocab" || kind == "trgvocab" ||
         kind == "engine";
}

bool IsLangCode(std::string_view s) {
  return s.size() >= 2 && s.size() <= 3 && std::all_of(s.begin(), s.end(), [](char c) { return c >= 'a' && c <= 'z'; });
}

ModelCatalog ValidBuiltIn() {
  ModelCatalog raw;
  raw.engine = ModelFile VEYRA_TRANSLATE_ENGINE;
  raw.engine_version = VEYRA_TRANSLATE_ENGINE_VERSION;
  raw.pairs = {VEYRA_TRANSLATE_PAIRS};
  ModelCatalog out;
  if (IsValidModelFile(raw.engine) && raw.engine.kind == "engine") {
    out.engine = raw.engine;
    out.engine_version = raw.engine_version;
  }
  std::set<std::string> names = {out.engine.name}, ids;
  for (const ModelPair& p : raw.pairs) {
    if (!IsValidPair(p) || !ids.insert(p.id()).second) continue;
    bool unique = true;
    for (const ModelFile& f : p.files) unique = unique && names.insert(f.name).second;
    if (unique) out.pairs.push_back(p);
  }
  return out;
}

const update::json::Value* Member(const update::json::Value& v, std::string_view key, update::json::Value::Type type) {
  const update::json::Value* m = v.Find(key);
  return m && m->type == type ? m : nullptr;
}

std::optional<ModelFile> ParseFile(const update::json::Value& v, std::string_view default_kind) {
  using T = update::json::Value::Type;
  if (!v.is_object()) return std::nullopt;
  const auto* name = Member(v, "name", T::kString);
  const auto* bytes = Member(v, "bytes", T::kNumber);
  const auto* sha = Member(v, "sha256", T::kString);
  const auto* kind = Member(v, "kind", T::kString);
  if (!name || !bytes || !bytes->integer || *bytes->integer <= 0 || !sha) return std::nullopt;
  ModelFile f{name->string, static_cast<uint64_t>(*bytes->integer), sha->string,
              kind ? kind->string : std::string(default_kind)};
  if (!IsValidModelFile(f)) return std::nullopt;
  return f;
}

}  // namespace

uint64_t ModelPair::bytes() const {
  uint64_t n = 0;
  for (const ModelFile& f : files) n += f.bytes;
  return n;
}

const ModelCatalog& BuiltInModelCatalog() {
  static const ModelCatalog catalog = ValidBuiltIn();
  return catalog;
}

bool IsValidModelFileName(std::string_view name) {
  if (name.empty() || name.size() > 80 || name.front() == '.' || name.front() == '-') return false;
  if (name.find("..") != std::string_view::npos) return false;
  if (name.size() > 5 && name.substr(name.size() - 5) == ".part") return false;
  return std::all_of(name.begin(), name.end(), [](char c) {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.';
  });
}

bool IsValidModelFile(const ModelFile& f, std::string* why) {
  auto fail = [&](const char* what) {
    if (why) *why = (f.name.empty() ? std::string("file") : f.name) + ": " + what;
    return false;
  };
  if (!IsValidModelFileName(f.name)) return fail("invalid file name");
  if (f.bytes == 0 || f.bytes > kMaxModelFileBytes) return fail("invalid size");
  if (!IsSha256Hex(f.sha256)) return fail("invalid sha256");
  if (!IsKind(f.kind)) return fail("invalid kind");
  return true;
}

bool IsValidPair(const ModelPair& p, std::string* why) {
  auto fail = [&](const std::string& what) {
    if (why) *why = p.from + p.to + ": " + what;
    return false;
  };
  if (!IsLangCode(p.from) || !IsLangCode(p.to) || p.from == p.to) return fail("invalid languages");
  if (p.version.empty() || p.version.size() > 16) return fail("invalid version");
  bool model = false, vocab = false, src = false, trg = false;
  std::set<std::string> kinds;
  for (const ModelFile& f : p.files) {
    std::string w;
    if (!IsValidModelFile(f, &w)) return fail(w);
    if (f.kind == "engine") return fail("engine file in a pair");
    if (!kinds.insert(f.kind).second) return fail("two files of kind " + f.kind);
    model = model || f.kind == "model";
    vocab = vocab || f.kind == "vocab";
    src = src || f.kind == "srcvocab";
    trg = trg || f.kind == "trgvocab";
  }
  if (!model) return fail("no model file");
  if (!(vocab || (src && trg)) || (vocab && (src || trg))) return fail("needs a vocab or a srcvocab + trgvocab pair");
  return true;
}

const ModelPair* FindPair(const ModelCatalog& catalog, std::string_view from, std::string_view to) {
  for (const ModelPair& p : catalog.pairs) {
    if (p.from == from && p.to == to) return &p;
  }
  return nullptr;
}

const ModelPair* FindPairById(const ModelCatalog& catalog, std::string_view id) {
  for (const ModelPair& p : catalog.pairs) {
    if (p.id() == id) return &p;
  }
  return nullptr;
}

const ModelFile* FindModelFile(const ModelCatalog& catalog, std::string_view name) {
  if (name.empty()) return nullptr;
  if (catalog.engine.name == name) return &catalog.engine;
  for (const ModelPair& p : catalog.pairs) {
    for (const ModelFile& f : p.files) {
      if (f.name == name) return &f;
    }
  }
  return nullptr;
}

Route RouteFor(const ModelCatalog& catalog, std::string_view from, std::string_view to) {
  Route r;
  if (from.empty() || to.empty() || from == to) return r;
  if (const ModelPair* direct = FindPair(catalog, from, to)) {
    r.pairs.push_back(direct);
    return r;
  }
  if (from != "en" && to != "en") {
    const ModelPair* a = FindPair(catalog, from, "en");
    const ModelPair* b = FindPair(catalog, "en", to);
    if (a && b) r.pairs = {a, b};
  }
  return r;
}

std::string ModelFileUrl(std::string_view base, std::string_view file) {
  if (!IsValidModelFileName(file) || base.empty() || base.back() != '/' || !update::IsValidFeedUrl(base)) return {};
  return std::string(base) + std::string(kTranslationFeedFolder) + std::string(file);
}

std::vector<std::string> StaleModelFiles(const ModelCatalog& catalog, const std::vector<FoundFile>& files) {
  std::vector<std::string> out;
  for (const FoundFile& f : files) {
    std::string_view name = f.name;
    const bool part = name.size() > 5 && name.substr(name.size() - 5) == ".part";
    if (part) name.remove_suffix(5);
    const ModelFile* known = FindModelFile(catalog, name);
    const bool keep = known && (part ? f.size < known->bytes : f.size == known->bytes);
    if (!keep) out.push_back(f.name);
  }
  return out;
}

std::optional<ModelCatalog> ParseModelCatalog(std::string_view json, std::string* error) {
  using T = update::json::Value::Type;
  auto fail = [&](const char* what) -> std::optional<ModelCatalog> {
    if (error) *error = what;
    return std::nullopt;
  };
  std::optional<update::json::Value> doc = update::json::Parse(json, error);
  if (!doc || !doc->is_object()) return fail("not a JSON object");
  ModelCatalog c;
  const auto* engine = doc->Find("engine");
  if (!engine) return fail("no engine");
  auto ef = ParseFile(*engine, "engine");
  if (!ef || ef->kind != "engine") return fail("invalid engine");
  c.engine = *ef;
  if (const auto* v = Member(*doc, "engineVersion", T::kString)) c.engine_version = v->string;
  const auto* pairs = Member(*doc, "pairs", T::kArray);
  if (!pairs) return fail("no pairs");
  std::set<std::string> names = {c.engine.name}, ids;
  for (const auto& pv : pairs->array) {
    if (!pv.is_object()) return fail("invalid pair");
    ModelPair p;
    const auto* from = Member(pv, "from", T::kString);
    const auto* to = Member(pv, "to", T::kString);
    const auto* version = Member(pv, "version", T::kString);
    const auto* files = Member(pv, "files", T::kArray);
    if (!from || !to || !version || !files) return fail("invalid pair");
    p.from = from->string;
    p.to = to->string;
    p.version = version->string;
    if (const auto* q = Member(pv, "quality", T::kString)) p.quality = q->string.substr(0, 80);
    for (const auto& fv : files->array) {
      auto f = ParseFile(fv, "");
      if (!f) return fail("invalid file");
      if (!names.insert(f->name).second) return fail("repeated file name");
      p.files.push_back(*f);
    }
    if (!IsValidPair(p)) return fail("invalid pair");
    if (!ids.insert(p.id()).second) return fail("repeated pair");
    c.pairs.push_back(std::move(p));
  }
  return c;
}

}  // namespace veyra::translate
