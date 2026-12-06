// Text helpers of Veyra Translation that need no CEF (unit tested in tests/unit/translate_core_test.cc):
//
//  - Contextual selection (TRN-006): the selected words are sent to the local engine inside their whole sentence,
//    wrapped in <b>...</b>, in Bergamot's HTML mode. The engine moves the tag with the words' translation (word
//    alignment), so the answer says both what the sentence means and which of its words translate the selection:
//    "They sat on the river <b>bank</b>." -> "جلسوا على <b>ضفة</b> النهر.".
//  - The session cache of page translations (TRN-005): (engine, languages, source segment) -> translation, bounded
//    by size, least recently used first out. Memory only: nothing about pages is written to disk.
//
// Covers: TRN-005 (session cache), TRN-006 (contextual selection)

#pragma once

#include <cstddef>
#include <list>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace veyra::translate {

// &, <, > (and quotes) as entities.
std::string EscapeHtml(std::string_view text);
// The entities Bergamot and pages use (&amp; &lt; &gt; &quot; &#39; &apos; &nbsp; &#N; &#xN;) decoded; tags kept.
std::string DecodeEntities(std::string_view html);

// "<before><b><selected></b><after>", escaped.
std::string MarkSelection(std::string_view before, std::string_view selected, std::string_view after);

struct MarkedPart {
  std::string text;
  bool mark = false;
};
// The engine's answer for a marked sentence as plain text pieces: marked ones were inside <b>...</b>. Every other
// tag is dropped, entities are decoded, neighbouring pieces of the same kind are merged.
std::vector<MarkedPart> ParseMarked(std::string_view html);
// The marked text only ("" if the engine dropped the tag), whitespace trimmed, pieces joined with a space.
std::string MarkedText(const std::vector<MarkedPart>& parts);
std::string PlainText(const std::vector<MarkedPart>& parts);
// The selection's meaning in its sentence: the marked words, narrowed to the translation of the selection alone
// when that appears in them as whole words (word alignment often marks a neighbour too: "bread from" -> "bread").
std::string ContextMeaning(std::string_view marked, std::string_view alone);

// A word or a short phrase (shown as "word -> meaning" over the sentence) rather than a sentence to translate as
// a whole: at most 6 words / 64 bytes and no sentence punctuation inside.
bool IsShortSelection(std::string_view selected);

// Trims ASCII and Unicode spaces (NBSP, ideographic space) at both ends.
std::string TrimSpace(std::string_view s);

class TranslationCache {
 public:
  explicit TranslationCache(size_t max_bytes = 8 * 1024 * 1024) : max_bytes_(max_bytes) {}
  std::optional<std::string> Get(std::string_view scope, std::string_view source);
  void Put(std::string_view scope, std::string_view source, std::string translation);
  void Clear();
  size_t bytes() const { return bytes_; }
  size_t size() const { return map_.size(); }

  // "local|en|ar" etc.
  static std::string Scope(std::string_view engine, std::string_view from, std::string_view to);

 private:
  struct Entry {
    std::string key;
    std::string value;
  };
  void Evict();
  const size_t max_bytes_;
  size_t bytes_ = 0;
  std::list<Entry> order_;  // most recent first
  std::unordered_map<std::string, std::list<Entry>::iterator> map_;
};

}  // namespace veyra::translate
