// The settings an agent may read and change (AGT-*, tools get_settings / search_settings / set_setting in
// app/features/agent/tools_settings.cc). CEF-free; unit tested in tests/unit/agent_tools_test.cc.
//
// Every entry is one user-facing setting of veyra://settings: the key the agent uses (the pref key when the
// setting is a pref), the Settings section it is in, a label and a description written for an agent, its type and
// allowed values, where its current value comes from, and how a change is made. A change always goes through the
// same bridge command the Settings page uses (settings.set, memory.setSettings, privacy.setSettings, ...), so the
// feature validates it exactly as it does for the page; Validate() below checks type, choices and ranges first so
// the agent gets a precise error without a round trip.
//
// Never in the catalog: secrets (sync keys, recovery kit, translation API keys, passwords), the agent connector's
// own settings (an agent must never configure itself), the update feed address, profiles. Password settings are
// read-only (the passwords.* bridge family is closed to agents).

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "app/features/agent/core/json_write.h"

namespace veyra::agent::settings_catalog {

enum class Type {
  kBool,    // true / false
  kInt,     // an integer: min..max, or one of int_choices
  kChoice,  // one of choices (strings)
  kText,    // a string of at most max_length bytes (the feature checks the rest)
  kList,    // a list of strings (read-only here)
};

enum class Writer {
  kNone,      // read-only (read_only says why / where to change it)
  kTemplate,  // setter with args_template ("$v" = the JSON value)
  kDns,       // privacy.setDns: "off" / "automatic" -> {mode}; a provider -> {mode: "secure", provider}
};

struct Def {
  std::string key;          // what the agent uses ("appearance.theme")
  std::string section;      // Settings section id ("appearance"); veyra://settings/#<section>
  std::string label;        // short ("Theme")
  std::string description;  // for an agent: what it does, what the values mean
  Type type = Type::kBool;
  std::vector<std::string> choices;   // kChoice
  std::vector<int64_t> int_choices;   // kInt with fixed values
  int64_t min = 0, max = 0;           // kInt range (when int_choices is empty)
  size_t max_length = 0;              // kText
  // Where the value comes from: the pref |pref| when set, else |path| in the reply of bridge command |getter|.
  std::string pref;
  std::string getter;
  std::string path;  // "a.b", "list[id=x].field"; "dns" for the DNS reader
  // How a change is made.
  Writer writer = Writer::kNone;
  std::string setter;          // bridge command
  std::string args_template;   // JSON object text with $v
  std::string read_only;       // kNone: why, and where the user changes it
  // Values that lower a protection (shown in the approval card and the reply): "off", false, ...
  std::vector<std::string> weaker;  // JSON texts ("false", "\"off\"")
  bool synced_explicit = false;  // for getter-backed settings (pref-backed: the sync allow-list decides)
  std::string platform;          // "" both, "mac" or "windows" only
};

// Every entry, in Settings page order (sections, then rows).
const std::vector<Def>& All();
const Def* Find(std::string_view key);
// Section ids in page order, with their titles.
struct Section {
  std::string id, title;
};
const std::vector<Section>& Sections();
const Section* FindSection(std::string_view id);

// Checks |value| for |def|. Empty = fine; else a message for the agent ("Expected one of: system, light, dark").
// Settings written with settings.set are also checked with settings::ValidateSetting (the Settings page's rules).
std::string Validate(const Def& def, const json::Value& value);

// The setter's arguments (JSON object text) for |value| (already validated).
std::string SetterArgs(const Def& def, const json::Value& value);

// The value at |path| in |root| ("a.b.c", "items[id=x].on"); null if absent.
const json::Value* Lookup(const json::Value& root, std::string_view path);
// The current value of a getter-backed |def| from its getter's reply (null value when absent).
json::Value ReadFromReply(const Def& def, const json::Value& reply);

// True if |value| lowers a protection for |def| (e.g. Shields "off").
bool IsWeaker(const Def& def, const json::Value& value);

// A value as a person reads it ("On", "Off", "dark", "15").
std::string Display(const json::Value& value);

// Entries matching a free-text query: every word (lower-cased, at least 2 characters; a few synonyms) must
// appear in the key, label, description or section title; best first (label hits rank higher). At most |limit|.
std::vector<const Def*> Search(std::string_view query, size_t limit);

}  // namespace veyra::agent::settings_catalog
