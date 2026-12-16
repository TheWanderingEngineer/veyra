// Writing imported data into Veyra (IMP-001, IMP-003): non-destructive (nothing existing is changed or removed),
// without duplicates, with counts for the report and what an undo needs. Runs on the owning feature's database thread
// (bookmarks / history), on a store / database the caller hands in.
// No CEF; unit tested in tests/unit/import_apply_test.cc.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "app/features/bookmarks/core/bookmark_store.h"
#include "app/features/bookmarks/core/netscape_html.h"
#include "app/features/import/core/chromium_import.h"
#include "app/services/db/database.h"

namespace veyra::importer {

enum class BookmarkMode {
  // Everything in one new folder "Imported from <Browser>" at the end of "Other bookmarks" (a second import of the
  // same browser fills the same folder): the source's bookmarks bar items first, then "Other bookmarks" and
  // "Mobile bookmarks" as subfolders.
  kFolder,
  // Into Veyra's own roots: the bar into the Bookmarks bar, the rest into Other bookmarks; folders with the same name
  // in the same place are merged.
  kMerge,
};

struct BookmarkImportResult {
  bool ok = false;
  int added = 0;       // Bookmarks created.
  int folders = 0;     // Folders created.
  int duplicates = 0;  // Bookmarks skipped: Veyra already has a bookmark with that address.
  int failed = 0;      // Storage refused (a limit).
  // The created nodes whose parent existed before (top of each created subtree): removing them (to Recently
  // deleted) undoes the import.
  std::vector<int64_t> undo_ids;
};

// |folder_title| is the import folder's name in kFolder mode ("Imported from Chrome").
BookmarkImportResult ApplyBookmarks(bookmarks::BookmarkStore& store, const ParsedBookmarks& parsed, BookmarkMode mode,
                                    const std::string& folder_title);

struct HistoryImportResult {
  bool ok = false;
  int added = 0;       // Visits added.
  int pages = 0;       // Distinct addresses among them.
  int duplicates = 0;  // Visits Veyra already had (same address and time: an earlier import).
  int skipped = 0;     // Excluded sites ("Never record") or older than the history retention.
};

// Adds |visits| to a migrated history database (history.db, HistoryStore's schema) in one transaction: each visit
// once (same address and same millisecond = already there), titles filled in where Veyra has none, excluded hosts
// and visits older than the retention period left out, frecency refreshed. |now_ms| for the retention cut-off.
HistoryImportResult ApplyHistory(db::Database& db, const std::vector<ChromiumVisit>& visits, int64_t now_ms);

}  // namespace veyra::importer
