// The on-device translation models Veyra can download (TRN-009): Mozilla's Firefox Translations models
// (Bergamot / Marian, MPL-2.0) and the Bergamot translator WebAssembly engine that runs them, compiled into the
// browser with every file's exact size and SHA-256. CEF-free, unit tested (tests/unit/translate_catalog_test.cc).
//
// Nothing is bundled: the files are hosted on the update feed (<feed>/translation/<file>, published with
// tools/release/publish_translation_models.ps1 from Mozilla's Remote Settings CDN, pinned by hash) and downloaded
// on demand by app/features/translate/translation_models.h into <user data root>/Veyra/translation/, once per
// install. A download is kept only if its size and hash match, so the feed (plain HTTP on the owner's tailnet)
// cannot hand out anything else. The engine is one more catalog file (the WebAssembly binary), downloaded with the
// first language pair.
//
// Covers: TRN-002 (local engine), TRN-009 (model management: source, integrity hashes, sizes)

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::translate {

struct ModelFile {
  std::string name;    // file name on the feed and on disk: [a-z0-9.-]{1,80}
  uint64_t bytes = 0;  // exact size, 1 .. kMaxModelFileBytes
  std::string sha256;  // 64 lowercase hex characters
  std::string kind;    // "model" | "lex" | "vocab" | "srcvocab" | "trgvocab" | "engine"
};

// One direction of the local engine, e.g. Arabic -> English.
struct ModelPair {
  std::string from;     // "ar"
  std::string to;       // "en"
  std::string version;  // Mozilla's model version ("2.2")
  std::string quality;  // a short note shown in Settings ("Mozilla base-memory, COMET 0.86")
  std::vector<ModelFile> files;  // model + vocab (+ lex): what the engine needs
  uint64_t bytes() const;
  std::string id() const { return from + to; }  // "aren"
};

struct ModelCatalog {
  ModelFile engine;  // the Bergamot WebAssembly binary
  std::string engine_version;
  std::vector<ModelPair> pairs;
};

inline constexpr uint64_t kMaxModelFileBytes = 256ull * 1024 * 1024;
// Folder of the files below the feed URL.
inline constexpr std::string_view kTranslationFeedFolder = "translation/";

// The catalog of this build (model_catalog_entries.inc), validated once (an invalid entry is dropped and fails the
// unit test that checks the table).
const ModelCatalog& BuiltInModelCatalog();

bool IsValidModelFileName(std::string_view name);
bool IsValidModelFile(const ModelFile& file, std::string* why = nullptr);
bool IsValidPair(const ModelPair& pair, std::string* why = nullptr);

// The pair |from| -> |to| (null if the catalog has none).
const ModelPair* FindPair(const ModelCatalog& catalog, std::string_view from, std::string_view to);
const ModelPair* FindPairById(const ModelCatalog& catalog, std::string_view id);
// The catalog file called |name| (the engine or a model file), null if unknown.
const ModelFile* FindModelFile(const ModelCatalog& catalog, std::string_view name);

// How the local engine translates |from| -> |to|: one pair, two pairs through English ("pivot"), or not at all.
struct Route {
  std::vector<const ModelPair*> pairs;  // 1 or 2; empty: unsupported
  bool ok() const { return !pairs.empty(); }
};
Route RouteFor(const ModelCatalog& catalog, std::string_view from, std::string_view to);

// <base>translation/<file> for a valid feed base URL (http(s), ending in "/", no query); "" otherwise.
std::string ModelFileUrl(std::string_view base, std::string_view file);

// Folder housekeeping (like the live backgrounds' cache): the files found on disk (name, size) to delete. Kept: a
// catalog file with its exact size and "<catalog file>.part" smaller than it (a resumable download).
struct FoundFile {
  std::string name;
  uint64_t size = 0;
};
std::vector<std::string> StaleModelFiles(const ModelCatalog& catalog, const std::vector<FoundFile>& files);

// A catalog in JSON, as the test switch --veyra-translate-catalog-test reads it:
// {"engine": {"name", "bytes", "sha256"}, "engineVersion": "...",
//  "pairs": [{"from", "to", "version", "quality", "files": [{"name", "bytes", "sha256", "kind"}]}]}
std::optional<ModelCatalog> ParseModelCatalog(std::string_view json, std::string* error = nullptr);

}  // namespace veyra::translate
