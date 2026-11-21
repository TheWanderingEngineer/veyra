// Covers: BMK-004 (Netscape bookmark file import/export, core only)

#include "app/features/bookmarks/core/netscape_html.h"

#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::bookmarks;
using veyra::db::Database;

namespace {

// Shape of a file exported by Chrome / Firefox (uppercase/lowercase tags,
// unclosed <DT>/<p>, entities, comments, a bookmarklet and a place: URL).
constexpr char kSample[] = R"html(<!DOCTYPE NETSCAPE-Bookmark-file-1>
<!-- This is an automatically generated file. <DL> inside a comment is ignored -->
<META HTTP-EQUIV="Content-Type" CONTENT="text/html; charset=UTF-8">
<TITLE>Bookmarks</TITLE>
<H1>Bookmarks</H1>
<DL><p>
    <DT><H3 ADD_DATE="1700000000" LAST_MODIFIED="1700000001" PERSONAL_TOOLBAR_FOLDER="true">Bookmarks bar</H3>
    <DL><p>
        <DT><A HREF="https://example.com/?a=1&amp;b=2" ADD_DATE="1700000002" ICON="data:image/png;base64,xx">Example &amp; Co &#8211; caf&#xE9;</A>
        <DT><A HREF="javascript:alert(1)">Bookmarklet</A>
        <DT><h3>Nested</h3>
        <dl><p>
            <dt><a href='http://nested.test/'>Nested link</a>
        </dl><p>
    </DL><p>
    <DT><A HREF="place:sort=8&maxResults=10">Most visited</A>
    <DT><A HREF="file:///C:/notes.txt">  Notes
    </A>
    <DT><H3>Empty folder</H3>
    <DL><p>
    </DL><p>
</DL><p>
)html";

}  // namespace

TEST(BookmarksNetscape, ParsesRealWorldShape) {
  ParseResult r = ParseNetscapeHtml(kSample);
  EXPECT_EQ(r.bookmarks, 3);
  EXPECT_EQ(r.folders, 3);
  EXPECT_EQ(r.skipped, 2);  // javascript: and place:
  ASSERT_EQ(r.roots.size(), 3u);
  const ImportedNode& bar = r.roots[0];
  EXPECT_TRUE(bar.folder);
  EXPECT_TRUE(bar.toolbar);
  EXPECT_EQ(bar.title, "Bookmarks bar");
  EXPECT_EQ(bar.added_ms, 1700000000000);
  ASSERT_EQ(bar.children.size(), 2u);
  EXPECT_EQ(bar.children[0].url, "https://example.com/?a=1&b=2");
  EXPECT_EQ(bar.children[0].title, "Example & Co \xE2\x80\x93 caf\xC3\xA9");
  EXPECT_EQ(bar.children[0].added_ms, 1700000002000);
  ASSERT_EQ(bar.children[1].children.size(), 1u);
  EXPECT_EQ(bar.children[1].children[0].url, "http://nested.test/");
  EXPECT_EQ(r.roots[1].title, "Notes");
  EXPECT_EQ(r.roots[1].url, "file:///C:/notes.txt");
  EXPECT_TRUE(r.roots[2].folder);
  EXPECT_TRUE(r.roots[2].children.empty());
}

TEST(BookmarksNetscape, SurvivesMalformedInputAndLimits) {
  EXPECT_TRUE(ParseNetscapeHtml("").roots.empty());
  EXPECT_TRUE(ParseNetscapeHtml("<DL><DT><A HREF=").roots.empty());
  EXPECT_EQ(ParseNetscapeHtml("</DL></DL><A HREF=\"https://a.test/\">a").roots.size(), 1u);
  // Node limit.
  std::string many = "<DL>";
  for (int i = 0; i < 50; ++i) many += "<DT><A HREF=\"https://x.test/" + std::to_string(i) + "\">x</A>";
  ParseResult r = ParseNetscapeHtml(many, 10);
  EXPECT_EQ(r.bookmarks, 10);
  EXPECT_EQ(r.skipped, 40);
  // Very deep nesting is flattened, never deeper than the store allows.
  std::string deep = "<DL>";
  for (int i = 0; i < 200; ++i) deep += "<DT><H3>d</H3><DL>";
  deep += "<DT><A HREF=\"https://deep.test/\">deep</A>";
  r = ParseNetscapeHtml(deep);
  int depth = 0;
  const ImportedNode* n = &r.roots[0];
  while (!n->children.empty() && n->children[0].folder) {
    n = &n->children[0];
    ++depth;
  }
  EXPECT_LT(depth, kMaxDepth - 2);
  EXPECT_EQ(r.bookmarks, 1);
}

TEST(BookmarksNetscape, ExportImportRoundTrip) {
  auto db = Database::Open(":memory:");
  ASSERT_TRUE(db);
  ASSERT_TRUE(db->Migrate(BookmarkStore::Migrations()));
  BookmarkStore store(*db);
  int64_t folder = 0, id = 0;
  ASSERT_EQ(store.AddFolder(kBookmarksBarId, -1, "Dev <tools>", &folder), Status::kOk);
  ASSERT_EQ(store.AddBookmark(folder, -1, "Quote \"q\" & amp", "https://q.test/?x=1&y=2", &id), Status::kOk);
  ASSERT_EQ(store.AddBookmark(kOtherBookmarksId, -1, "Other one", "https://other.test/", &id), Status::kOk);
  const std::string html = ExportNetscapeHtml(store.Tree());
  EXPECT_NE(html.find("PERSONAL_TOOLBAR_FOLDER=\"true\""), std::string::npos);
  EXPECT_NE(html.find("HREF=\"https://q.test/?x=1&amp;y=2\""), std::string::npos);
  EXPECT_EQ(html.find("Mobile bookmarks"), std::string::npos);  // Empty: left out.

  ParseResult r = ParseNetscapeHtml(html);
  ASSERT_EQ(r.roots.size(), 2u);  // Bar folder + Other's bookmark at top level.
  EXPECT_TRUE(r.roots[0].toolbar);
  ASSERT_EQ(r.roots[0].children.size(), 1u);
  EXPECT_EQ(r.roots[0].children[0].title, "Dev <tools>");
  EXPECT_EQ(r.roots[0].children[0].children[0].title, "Quote \"q\" & amp");
  EXPECT_EQ(r.roots[0].children[0].children[0].url, "https://q.test/?x=1&y=2");

  // Import into a new folder of a second store: same shape.
  auto db2 = Database::Open(":memory:");
  ASSERT_TRUE(db2->Migrate(BookmarkStore::Migrations()));
  BookmarkStore store2(*db2);
  int64_t imported = 0;
  ASSERT_EQ(store2.AddFolder(kOtherBookmarksId, -1, "Imported", &imported), Status::kOk);
  int added = 0;
  ASSERT_EQ(ImportNodes(store2, imported, r.roots, &added), Status::kOk);
  EXPECT_EQ(added, 4);  // Bar folder, Dev folder, 2 bookmarks.
  EXPECT_EQ(store2.FindByUrl("https://q.test/?x=1&y=2").size(), 1u);
  EXPECT_EQ(store2.Children(imported).size(), 2u);
}
