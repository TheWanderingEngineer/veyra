// Reading list addresses (RL-001, RL-002): which pages can be saved, the item ID of a page (the same on every
// device, so two devices that save the same page get one item), and the site name shown for it. CEF-free; unit
// tested in tests/unit/readinglist_test.cc.

#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace veyra::readinglist {

// Longest URL the list keeps (longer pages cannot be saved).
inline constexpr size_t kMaxUrlBytes = 4096;

// http(s) URL with a host, at most kMaxUrlBytes, no spaces or control characters.
bool IsSaveableUrl(std::string_view url);

// The form two devices compare: lowercase scheme and host, the fragment removed (the same rule as synced history,
// SYNC_PROTOCOL 13). "" if |url| is not saveable.
std::string NormalizeUrl(std::string_view url);

// 32 lowercase hex characters: the first 16 bytes of SHA-256("readinglist:" + NormalizeUrl(url)). "" if |url| is
// not saveable.
std::string ItemIdForUrl(std::string_view url);

// 32 lowercase hex characters.
bool IsItemId(std::string_view id);

// Lowercase host of |url| without a leading "www.", "" if none.
std::string SiteOfUrl(std::string_view url);

// |text| cut to at most |max_bytes| bytes on a UTF-8 character boundary, whitespace runs collapsed to one space
// and trimmed. Control characters are dropped.
std::string CleanText(std::string_view text, size_t max_bytes);

}  // namespace veyra::readinglist
