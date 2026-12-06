// Veyra Translation (requirements section 21): the languages Veyra knows by name, and on-device language
// detection of a piece of text (TRN-001). CEF-free, unit tested (tests/unit/translate_lang_test.cc).
//
// Detection is local and small on purpose (no model download, no network, no Google): the script of the text
// decides first (Arabic script, Hebrew, Cyrillic, Greek, CJK, Hangul, Devanagari, Thai, ...); inside the Arabic
// script, letters only Persian or Urdu use tell those apart from Arabic; inside the Latin script a stop-word vote
// picks English, French, Spanish, German, Italian, Portuguese, Dutch, Turkish, Indonesian, Polish or Swedish. The
// page's own lang attribute is a hint that wins only when the text does not clearly say otherwise (sites often
// leave lang="en" on pages in another language). The result says how sure it is: callers act on "reliable" only.
//
// Covers: TRN-001 (local language detection), TRN-011 (which languages are right-to-left)

#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace veyra::translate {

struct Language {
  std::string_view code;    // BCP-47 primary subtag: "ar", "en", ...
  std::string_view name;    // English name: "Arabic"
  std::string_view native;  // Its own name: "العربية"
  bool rtl = false;         // Written right to left (TRN-011).
};

// Every language Veyra can name (settings lists, the page chip), sorted by English name.
const std::vector<Language>& KnownLanguages();
// The entry of |code| (any case, region ignored: "en-GB" -> en); null if unknown.
const Language* FindLanguage(std::string_view code);
// "en" for "en-GB", "EN", " en_us "; "" if it is not a plausible language tag.
std::string NormalizeLanguageCode(std::string_view tag);
bool IsRtlLanguage(std::string_view code);
// "Arabic" for "ar"; the code itself if unknown.
std::string LanguageName(std::string_view code);

struct Detection {
  std::string code;        // "" when nothing could be said (too little text, digits only, ...)
  std::string script;      // dominant script: "Latn", "Arab", "Hebr", "Cyrl", "Hani", "Jpan", ... ("" if none)
  double confidence = 0;   // 0..1
  bool reliable = false;   // confident enough to offer or auto-translate
};

// Detects the language of |text| (UTF-8; any length, only the first ~16 KB are read). |hint| is the document's
// or element's lang attribute ("" if none).
Detection DetectLanguage(std::string_view text, std::string_view hint = {});

}  // namespace veyra::translate
