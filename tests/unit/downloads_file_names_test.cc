// Covers: DL-001 (target file names), DL-003 (Mark-of-the-Web contents)

#include "app/features/downloads/core/file_names.h"

#include <set>
#include <string>

#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::downloads {
namespace {

TEST(DownloadsFileNamesTest, SanitizeKeepsNormalNames) {
  EXPECT_EQ(SanitizeFileName("report.pdf"), "report.pdf");
  EXPECT_EQ(SanitizeFileName("Grüße – 日本.txt"), "Grüße – 日本.txt");
  EXPECT_EQ(SanitizeFileName(".bashrc"), ".bashrc");
}

TEST(DownloadsFileNamesTest, SanitizeRemovesPathsAndReservedCharacters) {
  EXPECT_EQ(SanitizeFileName("../../etc/passwd"), "passwd");
  EXPECT_EQ(SanitizeFileName("C:\\Windows\\evil.dll"), "evil.dll");
  EXPECT_EQ(SanitizeFileName("a<b>c:d\"e|f?g*h.txt"), "a_b_c_d_e_f_g_h.txt");
  EXPECT_EQ(SanitizeFileName("tab\there\nnew.txt"), "tabherenew.txt");
  EXPECT_EQ(SanitizeFileName("  name.txt. . "), "name.txt");
}

TEST(DownloadsFileNamesTest, SanitizeStripsBidiOverrides) {
  // "invoice\u202Efdp.exe" displays as "invoiceexe.pdf".
  EXPECT_EQ(SanitizeFileName("invoice\xE2\x80\xAE" "fdp.exe"), "invoicefdp.exe");
  EXPECT_EQ(SanitizeFileName("a\xE2\x81\xA6" "b\xE2\x80\x8F.txt"), "ab.txt");
}

TEST(DownloadsFileNamesTest, SanitizeFallsBackAndAvoidsDeviceNames) {
  EXPECT_EQ(SanitizeFileName(""), "download");
  EXPECT_EQ(SanitizeFileName("..."), "download");
  EXPECT_EQ(SanitizeFileName("dir/"), "download");
  EXPECT_EQ(SanitizeFileName("CON"), "_CON");
  EXPECT_EQ(SanitizeFileName("nul.txt"), "_nul.txt");
  EXPECT_EQ(SanitizeFileName("com1.tar.gz"), "_com1.tar.gz");
  EXPECT_EQ(SanitizeFileName("lpt9"), "_lpt9");
  EXPECT_EQ(SanitizeFileName("console.txt"), "console.txt");
  EXPECT_EQ(SanitizeFileName("com10.txt"), "com10.txt");
}

TEST(DownloadsFileNamesTest, SanitizeTruncatesKeepingExtensionAndUtf8) {
  const std::string longName = std::string(300, 'a') + ".pdf";
  const std::string out = SanitizeFileName(longName);
  EXPECT_EQ(out.size(), kMaxFileNameBytes);
  EXPECT_EQ(out.substr(out.size() - 4), ".pdf");

  std::string utf8;
  for (int i = 0; i < 150; ++i) utf8 += "\xC3\xA9";  // é, 2 bytes each.
  const std::string cut = SanitizeFileName(utf8 + ".txt");
  EXPECT_LE(cut.size(), kMaxFileNameBytes);
  EXPECT_EQ(cut.substr(cut.size() - 4), ".txt");
  EXPECT_EQ((cut.size() - 4) % 2, 0u);  // No split sequence.
}

TEST(DownloadsFileNamesTest, UniquePathAddsCounters) {
  std::set<std::string> taken;
  auto is_taken = [&](const std::string& p) { return taken.count(p) > 0; };
  EXPECT_EQ(UniquePath("C:/dl", "a.txt", is_taken), "C:/dl/a.txt");
  taken.insert("C:/dl/a.txt");
  EXPECT_EQ(UniquePath("C:/dl/", "a.txt", is_taken), "C:/dl/a (1).txt");
  taken.insert("C:/dl/a (1).txt");
  EXPECT_EQ(UniquePath("C:/dl", "a.txt", is_taken), "C:/dl/a (2).txt");

  taken.insert("D:\\x\\b.tar.gz");
  EXPECT_EQ(UniquePath("D:\\x\\", "b.tar.gz", is_taken), "D:\\x\\b (1).tar.gz");
  taken.insert("/d/README");
  EXPECT_EQ(UniquePath("/d", "README", is_taken), "/d/README (1)");
  taken.insert("/d/.bashrc");
  EXPECT_EQ(UniquePath("/d", ".bashrc", is_taken), "/d/.bashrc (1)");
}

TEST(DownloadsFileNamesTest, SanitizeUrlForMotw) {
  EXPECT_EQ(SanitizeUrlForMotw("https://example.com/a?b=c#frag"), "https://example.com/a?b=c");
  EXPECT_EQ(SanitizeUrlForMotw("HTTP://user:pass@Example.com:8080/x"), "http://Example.com:8080/x");
  EXPECT_EQ(SanitizeUrlForMotw("https://u@h.test"), "https://h.test");
  EXPECT_EQ(SanitizeUrlForMotw("https://h.test?q=a@b"), "https://h.test?q=a@b");
  EXPECT_EQ(SanitizeUrlForMotw("data:text/plain,hi"), "");
  EXPECT_EQ(SanitizeUrlForMotw("blob:https://h.test/uuid"), "");
  EXPECT_EQ(SanitizeUrlForMotw("file:///C:/x"), "");
  EXPECT_EQ(SanitizeUrlForMotw("https://h.test/a\r\nZoneId=0"), "");
  EXPECT_EQ(SanitizeUrlForMotw("https://"), "");
  EXPECT_EQ(SanitizeUrlForMotw(""), "");
}

TEST(DownloadsFileNamesTest, ZoneIdentifier) {
  EXPECT_EQ(BuildZoneIdentifier("https://cdn.test/f.zip", "https://site.test/page", false),
            "[ZoneTransfer]\r\nZoneId=3\r\nReferrerUrl=https://site.test/page\r\n"
            "HostUrl=https://cdn.test/f.zip\r\n");
  // No referrer, or a non-web referrer: HostUrl only.
  EXPECT_EQ(BuildZoneIdentifier("https://cdn.test/f.zip", "", false),
            "[ZoneTransfer]\r\nZoneId=3\r\nHostUrl=https://cdn.test/f.zip\r\n");
  EXPECT_EQ(BuildZoneIdentifier("https://cdn.test/f.zip", "veyra://newtab/", false),
            "[ZoneTransfer]\r\nZoneId=3\r\nHostUrl=https://cdn.test/f.zip\r\n");
  // data:/blob: downloads and private windows: no URLs on disk.
  EXPECT_EQ(BuildZoneIdentifier("data:text/plain,x", "https://site.test/", false),
            "[ZoneTransfer]\r\nZoneId=3\r\nHostUrl=about:internet\r\n");
  EXPECT_EQ(BuildZoneIdentifier("https://cdn.test/f.zip", "https://site.test/", true),
            "[ZoneTransfer]\r\nZoneId=3\r\nHostUrl=about:internet\r\n");
}

}  // namespace
}  // namespace veyra::downloads
