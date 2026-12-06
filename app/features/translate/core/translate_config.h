// Settings of Veyra Translation (TRN-003): the quick-translate bubble, page translation, engines. Stored as one
// JSON document in the profile's prefs ("translate.config", device-local: not synced) and edited from Settings ->
// Translation through translate.getConfig / translate.setConfig (docs/bridge/translate.md). CEF-free, unit tested
// (tests/unit/translate_config_test.cc): every value read from prefs or the page is validated here, unknown or
// invalid values fall back to the defaults.
//
// API keys are NOT part of this: they live in the OS keystore only (translate_feature.cc), never in prefs, sync
// or logs.
//
// Covers: TRN-002 (engine order), TRN-003 (configurations; Arabic is the default target), TRN-006 (bubble
// behaviour), TRN-010 (private windows: local engine only, not configurable)

#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::translate {

inline constexpr char kConfigPref[] = "translate.config";

struct Config {
  // ---- quick translate selection (TRN-006)
  // "auto": the bubble opens by itself after the selection settles; "button": a small button appears next to the
  // selection, the bubble opens on click; "modifier": only while the modifier key is held when the selection ends;
  // "off": only from the context menu and the shortcut.
  std::string sel_mode = "auto";
  int sel_delay_ms = 250;            // "auto": how long the selection must stay still (0..1500)
  std::string sel_modifier = "alt";  // "alt" | "ctrl" | "shift" (Option / Control / Shift on the Mac)
  std::string sel_from = "en";       // selections in this language ...
  std::string sel_to = "ar";         // ... translate into this one
  bool sel_both = true;              // and selections in |sel_to| translate into |sel_from|
  bool sel_speak = true;             // the pronounce button (OS speech synthesis)
  // ---- page translation (TRN-001, TRN-003)
  std::string page_target = "ar";
  bool page_offer = true;                 // the address-bar chip offers translation of other languages
  std::vector<std::string> always;        // languages translated automatically
  std::vector<std::string> never;         // languages never offered
  std::vector<std::string> never_sites;   // hosts never offered or translated (subdomains included)
  // ---- engines (TRN-002)
  std::vector<std::string> order = {"local", "ai"};  // tried in this order; the next one is the fallback
  bool ai_enabled = false;
  std::string ai_provider = "anthropic";             // "anthropic" | "openai" (any OpenAI-compatible endpoint)
  std::string anthropic_model = "claude-sonnet-5-5"; // or "claude-haiku-5-5" (faster), any claude-* id
  std::string openai_base;                           // e.g. "http://localhost:11434/v1" (Ollama)
  std::string openai_model;
};

inline constexpr std::string_view kSelectionModes[] = {"auto", "button", "modifier", "off"};
inline constexpr std::string_view kModifiers[] = {"alt", "ctrl", "shift"};
inline constexpr std::string_view kEngines[] = {"local", "ai"};
inline constexpr std::string_view kProviders[] = {"anthropic", "openai"};
inline constexpr size_t kMaxListEntries = 200;

// The stored document ("" or invalid: defaults). Never fails.
Config ParseConfig(std::string_view json);
std::string ConfigToJson(const Config& config);
// Applies a patch from the settings page ({"selection": {"mode": "button"}, "page": {...}, "engines": {...}}):
// only the listed fields change. Returns the error of the first invalid value (and leaves |config| unchanged).
std::optional<std::string> ApplyConfigPatch(Config& config, std::string_view patch_json);

// "example.com" for "https://www.Example.com:8443/x", "example.com", "*.example.com"; "" if not a host.
std::string NormalizeSite(std::string_view input);
// |host| is |site| or one of its subdomains.
bool SiteMatches(std::string_view host, std::string_view site);
bool IsNeverSite(const Config& config, std::string_view host);

// A base URL for an OpenAI-compatible endpoint: https://..., or http:// to this computer or a private network
// (Ollama, llama.cpp, LM Studio). No credentials, query or fragment; <= 300 characters. Normalized without a
// trailing "/". nullopt if not allowed.
std::optional<std::string> NormalizeAiBaseUrl(std::string_view url);
// The endpoint is on this computer (nothing leaves the device).
bool IsLoopbackUrl(std::string_view url);
bool IsValidModelId(std::string_view id);

// Which engines may run for a request: the configured order, without "ai" when AI is off, not configured or the
// window is private (TRN-010). Never empty: "local" is always last.
std::vector<std::string> EnginesFor(const Config& config, bool is_private, bool ai_configured);

}  // namespace veyra::translate
