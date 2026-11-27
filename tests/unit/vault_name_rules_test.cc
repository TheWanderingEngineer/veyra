// Covers: VLT-003, VLT-006, VLT-009: names in Veyra Vault (docs/VAULT_SPEC.md §3.1-§3.3): validation, repair of OS
// names, folding, "keep both" and conflict names (vectors group 7), tags, categories, MIME guesses, the viewer's
// allow-list.

#include "app/features/vault/core/name_rules.h"

#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::vault;

TEST(VaultNameRules, Problems) {
  EXPECT_EQ(NameProblem("report.pdf"), "");
  EXPECT_EQ(NameProblem(".bashrc"), "");
  EXPECT_EQ(NameProblem("caf\xC3\xA9"), "");
  EXPECT_NE(NameProblem(""), "");
  EXPECT_NE(NameProblem("a/b"), "");
  EXPECT_NE(NameProblem("a\\b"), "");
  for (const char* bad : {"a:b", "a*b", "a?b", "a\"b", "a<b", "a>b", "a|b"}) EXPECT_NE(NameProblem(bad), "") << bad;
  EXPECT_NE(NameProblem("."), "");
  EXPECT_NE(NameProblem(".."), "");
  EXPECT_NE(NameProblem(" a"), "");
  EXPECT_NE(NameProblem("a "), "");
  EXPECT_NE(NameProblem("a."), "");
  EXPECT_NE(NameProblem("a\tb"), "");
  EXPECT_NE(NameProblem(std::string("a\x7f")), "");
  EXPECT_NE(NameProblem("\xFF"), "");
  for (const char* r : {"CON", "con.txt", "Nul", "COM1", "lpt9.tar.gz", "aux"}) EXPECT_NE(NameProblem(r), "") << r;
  EXPECT_EQ(NameProblem("COM0"), "");
  EXPECT_EQ(NameProblem("console"), "");
  EXPECT_EQ(NameProblem(std::string(255, 'a')), "");
  EXPECT_NE(NameProblem(std::string(256, 'a')), "");
}

TEST(VaultNameRules, Repair) {
  EXPECT_EQ(RepairName("a/b:c?.txt"), "a_b_c_.txt");
  EXPECT_EQ(RepairName("  name.  "), "name");
  EXPECT_EQ(RepairName(""), "Untitled");
  EXPECT_EQ(RepairName("..", "Pasted"), "Pasted");
  EXPECT_EQ(RepairName("CON"), "CON_");
  EXPECT_EQ(RepairName("con.txt"), "con_.txt");
  EXPECT_EQ(RepairName("a\x01" "b"), "a_b");
  EXPECT_EQ(RepairName("\xFF" "x"), "_x");
  // Cut at 255 bytes on a character boundary ("é" is 2 bytes).
  std::string long_name;
  for (int i = 0; i < 200; ++i) long_name += "\xC3\xA9";
  const std::string cut = RepairName(long_name);
  EXPECT_LE(cut.size(), 255u);
  EXPECT_EQ(cut.size() % 2, 0u);
  EXPECT_EQ(NameProblem(cut), "");
  // NFD becomes NFC.
  EXPECT_EQ(RepairName("cafe\xCC\x81"), "caf\xC3\xA9");
}

TEST(VaultNameRules, Fold) {
  EXPECT_EQ(*Fold("Report.PDF"), "report.pdf");
  EXPECT_EQ(*Fold("cafe\xCC\x81"), "caf\xC3\xA9");
  EXPECT_EQ(*Fold("\xC3\x84"), "\xC3\x84");  // Only ASCII is folded.
  EXPECT_FALSE(Fold("\xC3"));
}

TEST(VaultNameRules, KeepBothNames) {
  EXPECT_EQ(NumberedName("a.txt", 2), "a (2).txt");
  EXPECT_EQ(NumberedName(".bashrc", 2), ".bashrc (2)");
  EXPECT_EQ(NumberedName("archive.tar.gz", 2), "archive.tar (2).gz");
  EXPECT_EQ(NumberedName("noext", 2), "noext (2)");
  EXPECT_EQ(NumberedName("x.toolongextension1", 3), "x.toolongextension1 (3)");
  EXPECT_EQ(NumberedName("a.", 2), "a (2)");  // A trailing dot is not a valid name ending.
  EXPECT_LE(NumberedName(std::string(255, 'b') + ".txt", 99).size(), 255u);
  auto parts = SplitName("archive.tar.gz");
  EXPECT_EQ(parts.stem, "archive.tar");
  EXPECT_EQ(parts.ext, ".gz");
  EXPECT_EQ(Extension("Photo.JPG"), "jpg");
  EXPECT_EQ(Extension(".bashrc"), "");
}

TEST(VaultNameRules, ConflictName) {
  // 2026-11-27 14:05 UTC = 1795788300000 ms; +60 minutes offset.
  const std::string n = ConflictName("notes.txt", "Veyra on Dont-pry", 1795788300000, 60);
  EXPECT_EQ(n, "notes (conflict from Veyra on Dont-pry 2026-11-27 15-05).txt");
  EXPECT_EQ(NameProblem(n), "");
  const std::string long_device(60, 'd');
  const std::string c = ConflictName("x", long_device, 0, 0);
  EXPECT_EQ(c, "x (conflict from " + std::string(40, 'd') + " 1970-01-01 00-00)");
  EXPECT_EQ(NameProblem(ConflictName("a.txt", "PC: home/work", 0, 0)), "");
}

TEST(VaultNameRules, TitleFromText) {
  EXPECT_EQ(TitleFromText("\n\n  Shopping list  \nmilk"), "Shopping list");
  EXPECT_EQ(TitleFromText(""), "Note");
  EXPECT_EQ(TitleFromText("   \n\t\n"), "Note");
  EXPECT_EQ(TitleFromText(std::string(100, 'x')).size(), 60u);
  EXPECT_EQ(TitleFromText("a/b"), "a_b");
}

TEST(VaultNameRules, Tags) {
  const auto t = NormalizeTags({" Work ", "work", "", "Fotos", "cafe\xCC\x81", std::string(70, 't'), "a\x01"});
  ASSERT_EQ(t.size(), 4u);
  EXPECT_EQ(t[0], "Work");
  EXPECT_EQ(t[1], "Fotos");
  EXPECT_EQ(t[2], "caf\xC3\xA9");
  EXPECT_EQ(t[3].size(), 64u);
  std::vector<std::string> many;
  for (int i = 0; i < 40; ++i) many.push_back("t" + std::to_string(i));
  EXPECT_EQ(NormalizeTags(many).size(), 32u);
}

TEST(VaultNameRules, CategoriesAndMime) {
  EXPECT_EQ(CategoryFor(NodeKind::kFolder, "", "x"), "folder");
  EXPECT_EQ(CategoryFor(NodeKind::kNote, "", "x"), "note");
  EXPECT_EQ(CategoryFor(NodeKind::kLink, "", "x"), "link");
  EXPECT_EQ(CategoryFor(NodeKind::kFile, "image/png", "a.png"), "image");
  EXPECT_EQ(CategoryFor(NodeKind::kFile, "", "a.MP4"), "video");
  EXPECT_EQ(CategoryFor(NodeKind::kFile, "audio/mpeg", "a"), "audio");
  EXPECT_EQ(CategoryFor(NodeKind::kFile, "application/pdf", "a.pdf"), "document");
  EXPECT_EQ(CategoryFor(NodeKind::kFile, "", "a.tar.gz"), "archive");
  EXPECT_EQ(CategoryFor(NodeKind::kFile, "", "main.cc"), "code");
  EXPECT_EQ(CategoryFor(NodeKind::kFile, "", "blob.bin"), "other");
  EXPECT_EQ(GuessMime("a.jpg"), "image/jpeg");
  EXPECT_EQ(GuessMime("x"), "application/octet-stream");
  const uint8_t png[] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
  EXPECT_EQ(GuessMime("noext", png, sizeof png), "image/png");
  const uint8_t pdf[] = {'%', 'P', 'D', 'F', '-', '1'};
  EXPECT_EQ(GuessMime("a.bin", pdf, sizeof pdf), "application/pdf");
}

TEST(VaultNameRules, ViewerAllowList) {
  std::string type;
  EXPECT_TRUE(ViewableInTab("image/png", &type));
  EXPECT_EQ(type, "image/png");
  EXPECT_TRUE(ViewableInTab("video/mp4", &type));
  EXPECT_TRUE(ViewableInTab("application/pdf", &type));
  EXPECT_TRUE(ViewableInTab("text/html", &type));
  EXPECT_EQ(type, "text/plain;charset=utf-8");  // Never rendered as HTML.
  EXPECT_TRUE(ViewableInTab("text/x-python", &type));
  EXPECT_EQ(type, "text/plain;charset=utf-8");
  EXPECT_TRUE(ViewableInTab("Image/SVG+XML; charset=x", &type));
  EXPECT_EQ(type, "image/svg+xml");
  EXPECT_FALSE(ViewableInTab("application/zip", &type));
  EXPECT_FALSE(ViewableInTab("application/octet-stream", &type));
  EXPECT_FALSE(ViewableInTab("application/x-msdownload", &type));
}
