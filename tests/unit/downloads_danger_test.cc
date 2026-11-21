// Covers: DL-004 (dangerous file types)

#include "app/features/downloads/core/danger.h"

#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::downloads {
namespace {

TEST(DownloadsDangerTest, FileExtension) {
  EXPECT_EQ(FileExtension("Setup.EXE"), "exe");
  EXPECT_EQ(FileExtension("archive.tar.gz"), "gz");
  EXPECT_EQ(FileExtension("C:\\dir.v2\\readme"), "");
  EXPECT_EQ(FileExtension("dir.v2/readme"), "");
  EXPECT_EQ(FileExtension(".bashrc"), "");
  EXPECT_EQ(FileExtension("noext"), "");
  EXPECT_EQ(FileExtension(""), "");
  // Windows drops trailing dots and spaces when it opens the file.
  EXPECT_EQ(FileExtension("evil.exe."), "exe");
  EXPECT_EQ(FileExtension("evil.exe . ."), "exe");
}

TEST(DownloadsDangerTest, ExecutablesScriptsAndInstallersAreDangerous) {
  for (const char* name : {"setup.exe", "a.MSI", "run.bat", "x.cmd", "s.ps1", "v.vbs", "w.js",
                           "h.hta", "l.lnk", "r.reg", "j.jar", "i.scr", "c.cpl", "m.msix",
                           "p.pkg", "Tool.app", "x.sh", "d.deb", "a.AppImage", "macro.docm",
                           "sheet.xlsm", "s.py", "x.url", "evil.exe.", "x.settingcontent-ms"}) {
    EXPECT_EQ(ClassifyDanger(name), Danger::kDangerous) << name;
  }
}

TEST(DownloadsDangerTest, ArchivesAndDiskImagesWarn) {
  for (const char* name : {"a.zip", "a.7z", "a.rar", "a.tar.gz", "a.tgz", "a.iso", "a.vhdx",
                           "a.dmg", "a.cab", "A.ZIP"}) {
    EXPECT_EQ(ClassifyDanger(name), Danger::kArchive) << name;
  }
}

TEST(DownloadsDangerTest, DocumentsAndMediaAreSafe) {
  for (const char* name : {"report.pdf", "photo.jpg", "notes.txt", "page.html", "song.mp3",
                           "data.csv", "letter.docx", "README", ".bashrc", "exe", "zip"}) {
    EXPECT_EQ(ClassifyDanger(name), Danger::kSafe) << name;
  }
}

TEST(DownloadsDangerTest, MimeTypeCanRaiseButNotLower) {
  EXPECT_EQ(ClassifyDanger("photo.jpg", "application/x-msdownload"), Danger::kDangerous);
  EXPECT_EQ(ClassifyDanger("download", "application/x-msdos-program"), Danger::kDangerous);
  EXPECT_EQ(ClassifyDanger("file", "Application/ZIP; charset=binary"), Danger::kArchive);
  EXPECT_EQ(ClassifyDanger("setup.exe", "image/png"), Danger::kDangerous);
  EXPECT_EQ(ClassifyDanger("a.zip", "application/x-msdownload"), Danger::kDangerous);
  EXPECT_EQ(ClassifyDanger("notes.txt", "text/plain"), Danger::kSafe);
  EXPECT_EQ(ClassifyDanger("notes.txt", ""), Danger::kSafe);
  EXPECT_EQ(ClassifyDanger("blob", "application/octet-stream"), Danger::kSafe);
}

}  // namespace
}  // namespace veyra::downloads
