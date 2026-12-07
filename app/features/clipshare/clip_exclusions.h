// Clipboard changes the universal clipboard (SYNC-019) must never share, marked by the code that made them: Veyra's
// password manager calls ExcludeClipboardSequence with the sequence number its copy produced (Windows
// GetClipboardSequenceNumber, macOS changeCount), right after writing and before the change notification is handled.
// Sensitive copies also carry the OS "concealed" markers; this covers its other copies (usernames, notes) too.
// UI thread.

#pragma once

#include <algorithm>
#include <cstdint>
#include <deque>

namespace veyra::clipshare {

inline std::deque<uint64_t>& ExcludedClipboardSequences() {
  static std::deque<uint64_t> seqs;
  return seqs;
}

inline void ExcludeClipboardSequence(uint64_t seq) {
  if (!seq) return;
  auto& q = ExcludedClipboardSequences();
  q.push_back(seq);
  while (q.size() > 16) q.pop_front();
}

inline bool IsClipboardSequenceExcluded(uint64_t seq) {
  const auto& q = ExcludedClipboardSequences();
  return seq && std::find(q.begin(), q.end(), seq) != q.end();
}

}  // namespace veyra::clipshare
