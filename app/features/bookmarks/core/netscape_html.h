// Netscape bookmark file format (bookmarks.html), the import/export format
// every browser understands (BMK-004). CEF-free; unit tested in
// tests/unit/bookmarks_netscape_test.cc. No UI yet: the feature API has no
// file dialogs, so nothing calls this outside the tests.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "app/features/bookmarks/core/bookmark_store.h"

namespace veyra::bookmarks {

struct ImportedNode {
  bool folder = false;
  bool toolbar = false;  // PERSONAL_TOOLBAR_FOLDER="true" (the bookmarks bar).
  std::string title;
  std::string url;       // Bookmarks only.
  int64_t added_ms = 0;  // ADD_DATE (seconds in the file), 0 if missing.
  std::vector<ImportedNode> children;
};

struct ParseResult {
  std::vector<ImportedNode> roots;  // Top-level items of the file.
  int bookmarks = 0;
  int folders = 0;
  int skipped = 0;  // Not bookmarkable (javascript:, place:, ...) or over a limit.
};

// Tolerant parser (real files are not well-formed HTML). At most |max_nodes|
// nodes; folders nested deeper than kMaxDepth are flattened into the deepest
// allowed one. URLs failing IsBookmarkableUrl are skipped.
ParseResult ParseNetscapeHtml(std::string_view html, size_t max_nodes = 100000);

// Chrome-compatible export of the live tree (BookmarkStore::Tree()): the
// bookmarks bar as the toolbar folder, Other bookmarks' contents at the top
// level, Mobile bookmarks as a folder when not empty.
std::string ExportNetscapeHtml(const std::vector<TreeNode>& roots);

// Adds |nodes| (from ParseNetscapeHtml) at the end of |parent_id|. Stops at
// the first storage error. |added| counts created nodes.
Status ImportNodes(BookmarkStore& store, int64_t parent_id,
                   const std::vector<ImportedNode>& nodes, int* added = nullptr);

}  // namespace veyra::bookmarks
