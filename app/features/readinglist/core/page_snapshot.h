// A web page as the reading list and reader view keep it (PG-006, RL-001, RL-003): the browser takes the tab's
// current DOM as markup (CefFrame::GetSource: serialized natively by the renderer; no page script runs and the
// page cannot see it), and this file, without a DOM, decides from that markup
//  - whether the page looks like an article (the reader button shows): Mozilla Readability's own test
//    (isProbablyReaderable, Readability-readerable.js 0.6.0: paragraphs, <pre> and <article> blocks and <div>s with
//    line breaks of at least 140 characters, sqrt(length - 140) summed until the score passes 20; hidden nodes,
//    nodes whose class or id look like ads, comments or navigation, and paragraphs in list items left out);
//  - what to show for it before the reader extracted it (title, site, excerpt, lead image, language, direction and
//    an estimated reading time from the article-like text);
//  - the offline copy: the markup without scripts, styles, inline SVG, frames, plugins, templates and comments,
//    at most kMaxSnapshotBytes. Readability (in the veyra://reader page) extracts the article from it.
// The tokenizer is deliberately small: it understands tags, attributes, comments, raw-text elements and character
// references, which is all a browser-serialized document uses. CEF-free; unit tested in
// tests/unit/readinglist_test.cc.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace veyra::readinglist {

// Largest offline copy kept per item (after stripping); larger pages keep their first kMaxSnapshotBytes.
inline constexpr size_t kMaxSnapshotBytes = 2 * 1024 * 1024;
// Pages whose markup is larger than this are not examined at all (not readerable, no offline copy).
inline constexpr size_t kMaxSourceBytes = 12 * 1024 * 1024;

struct PageMeta {
  std::string title;       // og:title, twitter:title, else <title>
  std::string site;        // og:site_name, else ""
  std::string excerpt;     // og:description, description, twitter:description, else the first long paragraph
  std::string lead_image;  // og:image / twitter:image resolved against the page URL; https only
  std::string lang;        // <html lang>
  std::string dir;         // <html dir> ("rtl" / "ltr") or "" (the reader decides from the text)
  // Article-like text (paragraphs, list items, quotes, code, headings outside navigation, headers, footers,
  // asides and forms), in characters.
  size_t text_chars = 0;
  // Readability's readerable score (the sum above) and its verdict.
  double score = 0;
  bool readerable = false;
};

// Examines |html| (the page's serialized DOM) of the page at |page_url|.
PageMeta AnalyzePage(std::string_view html, std::string_view page_url);

// The offline copy of |html|: see above. "" if |html| is larger than kMaxSourceBytes.
std::string StripForSnapshot(std::string_view html);

// Estimated reading time in whole minutes (at least 1) for |chars| characters of text in language |lang|, from
// the characters-per-minute figures of Trauzettel-Klosinski & Dietz (2012) that Firefox's reader view uses
// (English 987, Arabic 612, ...; unknown languages: English).
uint32_t EstimateMinutes(size_t chars, std::string_view lang);

}  // namespace veyra::readinglist
