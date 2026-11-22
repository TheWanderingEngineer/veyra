// RAII wrapper around one compiled adblock-rust engine (ADR-0005).
// No CEF dependency (unit tested: tests/unit/shields_engine_test.cc).
//
// Threading: an Engine is immutable after creation; Check() and Cosmetic()
// may run on any number of threads at once (the Rust engine is Sync).

#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

struct VeyraShieldsEngine;

namespace veyra::shields {

struct MatchResult {
  bool valid = false;        // The URL could be parsed and checked.
  bool matched = false;      // A blocking rule matched.
  bool block = false;        // Block: important, or matched without exception.
  bool exception = false;    // An exception (@@) rule matched.
  bool important = false;    // The blocking rule had $important.
  bool third_party = false;  // Request eTLD+1 differs from the source's.
  // "data:<mime>;base64,..." resource to serve instead (only when |block|).
  std::string redirect;
};

struct CosmeticResult {
  std::vector<std::string> selectors;  // Hide selectors, sorted.
  std::string script;                  // Scriptlets (empty in v1).
  bool generichide = false;
};

class Engine {
 public:
  ~Engine();
  Engine(const Engine&) = delete;
  Engine& operator=(const Engine&) = delete;

  // Compiles filter lists (already preprocessed, see filter_lists.h).
  // nullptr only on an internal engine failure.
  static std::unique_ptr<Engine> FromLists(const std::vector<std::string_view>& lists);
  // Loads Serialize() output of the same engine version; nullptr if corrupt.
  static std::unique_ptr<Engine> Deserialize(std::string_view bytes);

  // Empty on failure.
  std::string Serialize() const;

  // |type|: adblock request type ("script", "image", "sub_frame", ...).
  MatchResult Check(std::string_view url, std::string_view source_url,
                    std::string_view type, bool want_redirect = true) const;
  CosmeticResult Cosmetic(std::string_view url) const;

 private:
  explicit Engine(VeyraShieldsEngine* raw) : raw_(raw) {}
  VeyraShieldsEngine* raw_;
};

}  // namespace veyra::shields
