// Shorter tab titles (TAB-018, setting "Shorter tab titles", tabs.shortTitles,
// on by default): on-device rules that turn a page title into a short,
// meaningful one for the tab list. No network, no AI, no state: the same
// title and address always give the same result. CEF-free (unit tested in
// tests/unit/smart_title_test.cc with real-world titles); the window code
// applies it to the titles it sends to the sidebar (the hover card and the
// tooltip keep the full title; a name the user gave a tab always wins).
//
// The rules, in order:
//  1. Whitespace runs become one space; unread counters at either end go
//     ("(236) Home", "Inbox (3)", "[2] Chat"); decorative emoji and symbols
//     at either end go, runs of them inside become one, "!!!" becomes "!".
//  2. Search result pages of known engines show the query itself (from the
//     address: "medium - Brave Search" -> "medium") and are marked |search|.
//  3. The title is split at separators with spaces around them (" - ",
//     " | ", " · ", " — ", " – ", " • ", " :: ", " » ", " : "). A segment
//     at either end that names the site goes ("- YouTube", "| Medium",
//     "— Wikipedia", "· GitHub", "- Google Docs", Arabic site names of a
//     small table): the site's name is read from the address (stackoverflow.com
//     -> "Stack Overflow") or a list of well-known names. E-mail addresses
//     and "by <author>" bylines go too. A site's home page shows the site's
//     name ("Reddit - Dive into anything" -> "Reddit").
//  4. A title longer than kSmartTitleMax characters keeps its leading
//     segments while they fit, then drops a trailing "(...)" / "[...]", then
//     is cut at a word boundary (no dangling "the", "of", "-"), with "…".
// Nothing is changed when the rules would leave less than two characters, or
// when the title is an address itself. Right-to-left titles (Arabic) follow
// the same rules (words are separated by spaces there too).
//
// Covers: TAB-018

#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace veyra::tabs {

// Characters (code points) of a short title, "…" included.
inline constexpr size_t kSmartTitleMax = 40;

struct SmartTitle {
  std::string text;     // What the tab list shows.
  bool search = false;  // A search results page: |text| is the query.
  bool changed = false; // |text| differs from the page title.
};

SmartTitle ShortenTitle(std::string_view title, std::string_view url);

}  // namespace veyra::tabs
