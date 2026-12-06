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
  std::string script;                  // Scriptlets (main engines have none).
  bool generichide = false;
};

// One filter list and whether its scriptlet rules may use trusted scriptlets
// (only the uBlock Origin lists; never user rules).
struct ListInput {
  std::string_view text;
  bool trusted = false;
};

// Kinds of ValidateRule.
enum class RuleKind {
  kInvalid = 0,
  kSkip = 1,             // Comment or empty line.
  kNetwork = 2,
  kCosmeticSite = 3,     // Hide rule for named sites.
  kCosmeticGeneric = 4,  // Hide rule for every site.
  kScriptlet = 5,
  kProcedural = 6,       // Procedural or action (:style, :remove...) rule.
  kException = 7,        // Cosmetic exception (#@#).
};

struct RuleCheck {
  RuleKind kind = RuleKind::kInvalid;
  std::string error;  // For kInvalid.
};

// Checks one filter line (custom rules editor, element picker).
RuleCheck ValidateRule(std::string_view line);

// Texts embedded in the Rust crate (js/agent.js, js/picker.js).
std::string_view AgentScript();
std::string_view PickerScript();

class Engine {
 public:
  ~Engine();
  Engine(const Engine&) = delete;
  Engine& operator=(const Engine&) = delete;

  // Compiles filter lists (already preprocessed, see filter_lists.h).
  // nullptr only on an internal engine failure.
  static std::unique_ptr<Engine> FromLists(const std::vector<std::string_view>& lists);
  // With per-list scriptlet permissions.
  static std::unique_ptr<Engine> FromLists(const std::vector<ListInput>& lists);
  // Loads Serialize() output of the same engine version; nullptr if corrupt.
  static std::unique_ptr<Engine> Deserialize(std::string_view bytes);

  // Empty on failure.
  std::string Serialize() const;

  // |type|: adblock request type ("script", "image", "sub_frame", ...).
  MatchResult Check(std::string_view url, std::string_view source_url,
                    std::string_view type, bool want_redirect = true) const;
  CosmeticResult Cosmetic(std::string_view url) const;

  // Check() plus $removeparam: |*rewritten| receives the URL without the
  // removed parameters when the request is not blocked and a rule changed it.
  MatchResult CheckWithRewrite(std::string_view url, std::string_view source_url,
                               std::string_view type, std::string* rewritten) const;
  // $csp directives for a document / sub_frame request ("" if none).
  std::string Csp(std::string_view url, std::string_view source_url,
                  std::string_view type) const;
  // Cosmetic data as JSON for the content agent (see lib.rs
  // veyra_shields_cosmetic_json); "" on failure.
  std::string CosmeticJson(std::string_view url) const;
  // Scriptlet code for a frame URL ("" if none).
  std::string Scriptlets(std::string_view url) const;
  // Generic class/id hide selectors for the classes and ids seen in a page.
  std::vector<std::string> HiddenClassIdSelectors(const std::vector<std::string>& classes,
                                                  const std::vector<std::string>& ids,
                                                  const std::vector<std::string>& exceptions) const;

 private:
  explicit Engine(VeyraShieldsEngine* raw) : raw_(raw) {}
  VeyraShieldsEngine* raw_;
};

}  // namespace veyra::shields
