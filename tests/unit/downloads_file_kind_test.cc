// Covers: DL-008 (Smart Downloads: a download's category from its signature,
// file name and MIME type).

#include "app/features/downloads/core/file_kind.h"

#include <string>

#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::downloads {
namespace {

std::string Bytes(std::initializer_list<int> bytes, std::string_view rest = {}) {
  std::string s;
  for (int b : bytes) s.push_back(static_cast<char>(b));
  s.append(rest);
  return s;
}

TEST(DownloadsFileKindTest, Names) {
  EXPECT_EQ(KindName(Kind::kDocument), "documents");
  EXPECT_EQ(KindName(Kind::kImage), "images");
  EXPECT_EQ(KindName(Kind::kVideo), "video");
  EXPECT_EQ(KindName(Kind::kAudio), "audio");
  EXPECT_EQ(KindName(Kind::kArchive), "archives");
  EXPECT_EQ(KindName(Kind::kApp), "apps");
  EXPECT_EQ(KindName(Kind::kCode), "code");
  EXPECT_EQ(KindName(Kind::kOther), "other");
}

TEST(DownloadsFileKindTest, Extensions) {
  struct Case {
    const char* name;
    Kind kind;
  };
  for (const Case& c : std::initializer_list<Case>{
           {"report.PDF", Kind::kDocument}, {"letter.docx", Kind::kDocument},
           {"budget.xlsx", Kind::kDocument}, {"slides.pptx", Kind::kDocument},
           {"notes.txt", Kind::kDocument}, {"book.epub", Kind::kDocument},
           {"saved page.html", Kind::kDocument}, {"photo.JPG", Kind::kImage},
           {"shot.png", Kind::kImage}, {"logo.svg", Kind::kImage}, {"img.heic", Kind::kImage},
           {"clip.mp4", Kind::kVideo}, {"movie.mkv", Kind::kVideo}, {"talk.webm", Kind::kVideo},
           {"song.mp3", Kind::kAudio}, {"voice.m4a", Kind::kAudio}, {"track.flac", Kind::kAudio},
           {"files.zip", Kind::kArchive}, {"src.tar.gz", Kind::kArchive}, {"disk.iso", Kind::kArchive},
           {"setup.exe", Kind::kApp}, {"Veyra.dmg", Kind::kApp}, {"app.apk", Kind::kApp},
           {"pkg.msi", Kind::kApp}, {"tool.deb", Kind::kApp}, {"data.json", Kind::kCode},
           {"table.csv", Kind::kCode}, {"main.py", Kind::kCode}, {"index.ts", Kind::kCode},
           {"run.ps1", Kind::kCode}, {"db.sqlite", Kind::kCode},
           // Arabic and spaced names keep their extension.
           {"تقرير المشروع.pdf", Kind::kDocument}, {"صورة العائلة.jpeg", Kind::kImage}}) {
    ASSERT_TRUE(KindFromExtension(c.name).has_value()) << c.name;
    EXPECT_EQ(*KindFromExtension(c.name), c.kind) << c.name;
  }
  EXPECT_FALSE(KindFromExtension("download").has_value());
  EXPECT_FALSE(KindFromExtension("file.unknownext").has_value());
  EXPECT_FALSE(KindFromExtension(".bashrc").has_value());
}

TEST(DownloadsFileKindTest, Mimes) {
  EXPECT_EQ(KindFromMime("application/pdf"), Kind::kDocument);
  EXPECT_EQ(KindFromMime("IMAGE/PNG"), Kind::kImage);
  EXPECT_EQ(KindFromMime("video/mp4; codecs=avc1"), Kind::kVideo);
  EXPECT_EQ(KindFromMime("audio/ogg"), Kind::kAudio);
  EXPECT_EQ(KindFromMime("application/zip"), Kind::kArchive);
  EXPECT_EQ(KindFromMime("application/x-msdownload"), Kind::kApp);
  EXPECT_EQ(KindFromMime("application/vnd.android.package-archive"), Kind::kApp);
  EXPECT_EQ(KindFromMime("application/json"), Kind::kCode);
  EXPECT_EQ(KindFromMime("text/csv"), Kind::kCode);
  EXPECT_EQ(KindFromMime("text/plain; charset=utf-8"), Kind::kDocument);
  EXPECT_EQ(KindFromMime("application/vnd.openxmlformats-officedocument.wordprocessingml.document"),
            Kind::kDocument);
  EXPECT_FALSE(KindFromMime("application/octet-stream").has_value());
  EXPECT_FALSE(KindFromMime("").has_value());
  EXPECT_FALSE(KindFromMime("application/x-unknown-thing").has_value());
}

TEST(DownloadsFileKindTest, Signatures) {
  struct Case {
    std::string head;
    Kind kind;
    bool strong;
  };
  const Case cases[] = {
      {"%PDF-1.7\n", Kind::kDocument, true},
      {Bytes({0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 0, 0, 0, 13}), Kind::kImage, true},
      {Bytes({0xFF, 0xD8, 0xFF, 0xE0}, "JFIF"), Kind::kImage, true},
      {"GIF89a\x01\x00", Kind::kImage, true},
      {Bytes({'R', 'I', 'F', 'F', 0x10, 0, 0, 0}, "WEBPVP8 "), Kind::kImage, true},
      {Bytes({'R', 'I', 'F', 'F', 0x10, 0, 0, 0}, "WAVEfmt "), Kind::kAudio, true},
      {Bytes({'R', 'I', 'F', 'F', 0x10, 0, 0, 0}, "AVI LIST"), Kind::kVideo, true},
      {Bytes({0, 0, 0, 0x20}, "ftypisom\0\0\0\0"), Kind::kVideo, false},
      {Bytes({0, 0, 0, 0x1C}, "ftypheic"), Kind::kImage, true},
      {Bytes({0, 0, 0, 0x1C}, "ftypavif"), Kind::kImage, true},
      {Bytes({0, 0, 0, 0x20}, "ftypM4A "), Kind::kAudio, true},
      {Bytes({0, 0, 1, 0}, "ftypmp42"), Kind::kVideo, false},  // Box size 256: not an icon.
      {Bytes({0x1A, 0x45, 0xDF, 0xA3, 0x9F}), Kind::kVideo, false},
      {"OggS\x00\x02", Kind::kAudio, false},
      {"fLaC\x00\x00", Kind::kAudio, true},
      {"ID3\x04\x00", Kind::kAudio, true},
      {Bytes({0xFF, 0xFB, 0x90, 0x64}), Kind::kAudio, false},
      {Bytes({'M', 'Z', 0x90, 0}), Kind::kApp, true},
      {Bytes({0x7F, 'E', 'L', 'F', 2, 1}), Kind::kApp, true},
      {Bytes({0xCF, 0xFA, 0xED, 0xFE, 0x0C}), Kind::kApp, true},
      {"xar!\x00\x1C", Kind::kApp, true},
      {Bytes({'P', 'K', 3, 4, 20, 0}), Kind::kArchive, false},
      {Bytes({'R', 'a', 'r', '!', 0x1A, 0x07, 0x01, 0}), Kind::kArchive, true},
      {Bytes({'7', 'z', 0xBC, 0xAF, 0x27, 0x1C}), Kind::kArchive, true},
      {Bytes({0x1F, 0x8B, 0x08, 0}), Kind::kArchive, false},
      {Bytes({0xFD, '7', 'z', 'X', 'Z', 0}), Kind::kArchive, true},
      {Bytes({0x28, 0xB5, 0x2F, 0xFD}), Kind::kArchive, true},
      {Bytes({0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1}), Kind::kDocument, false},
      {std::string("SQLite format 3\0\x10\x00", 18), Kind::kCode, true},
      {"\xEF\xBB\xBF  <!DOCTYPE html><html>", Kind::kDocument, true},
      {"<HTML><head>", Kind::kDocument, true},
      {"#!/bin/sh\necho", Kind::kCode, false},
      {"<?xml version=\"1.0\"?>", Kind::kCode, false},
  };
  for (const Case& c : cases) {
    const auto sig = KindFromSignature(c.head);
    ASSERT_TRUE(sig.has_value()) << c.head;
    EXPECT_EQ(sig->kind, c.kind) << c.head;
    EXPECT_EQ(sig->strong, c.strong) << c.head;
  }
  EXPECT_FALSE(KindFromSignature("").has_value());
  EXPECT_FALSE(KindFromSignature("x").has_value());
  EXPECT_FALSE(KindFromSignature("Hello, plain text").has_value());
  EXPECT_FALSE(KindFromSignature("{\"json\": true}").has_value());
}

TEST(DownloadsFileKindTest, StrongSignatureBeatsTheName) {
  const std::string png = Bytes({0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A});
  // A served image with a script-like or missing name is still an image.
  EXPECT_EQ(DetectKind("avatar.php", "text/html", png), Kind::kImage);
  EXPECT_EQ(DetectKind("download", "application/octet-stream", "%PDF-1.4"), Kind::kDocument);
  EXPECT_EQ(DetectKind("invoice", "", Bytes({'M', 'Z'})), Kind::kApp);
  // A "PDF" that is really the site's HTML error page.
  EXPECT_EQ(DetectKind("file.pdf", "application/pdf", "<!doctype html><title>404"), Kind::kDocument);
  EXPECT_EQ(DetectKind("setup.zip", "", Bytes({'M', 'Z', 0x90, 0})), Kind::kApp);
}

TEST(DownloadsFileKindTest, ContainerSignatureLetsTheNameDecide) {
  const std::string zip = Bytes({'P', 'K', 3, 4, 20, 0});
  EXPECT_EQ(DetectKind("letter.docx", "", zip), Kind::kDocument);
  EXPECT_EQ(DetectKind("book.epub", "", zip), Kind::kDocument);
  EXPECT_EQ(DetectKind("app.apk", "", zip), Kind::kApp);
  EXPECT_EQ(DetectKind("tool.jar", "", zip), Kind::kApp);
  EXPECT_EQ(DetectKind("photos.zip", "", zip), Kind::kArchive);
  EXPECT_EQ(DetectKind("noname", "", zip), Kind::kArchive);
  const std::string ole = Bytes({0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1});
  EXPECT_EQ(DetectKind("old.doc", "", ole), Kind::kDocument);
  EXPECT_EQ(DetectKind("installer.msi", "", ole), Kind::kApp);
  const std::string mp4 = Bytes({0, 0, 0, 0x20}, "ftypisom");
  EXPECT_EQ(DetectKind("voice.m4a", "", mp4), Kind::kAudio);
  EXPECT_EQ(DetectKind("clip", "", mp4), Kind::kVideo);
  EXPECT_EQ(DetectKind("drawing.svgz", "", Bytes({0x1F, 0x8B, 8})), Kind::kImage);
  EXPECT_EQ(DetectKind("song.ogg", "", "OggS"), Kind::kAudio);
  EXPECT_EQ(DetectKind("film.ogv", "", "OggS"), Kind::kVideo);
}

TEST(DownloadsFileKindTest, FallbacksWithoutSignature) {
  // Unfinished downloads have no head: name, then MIME type.
  EXPECT_EQ(DetectKind("movie.mkv", "application/octet-stream"), Kind::kVideo);
  EXPECT_EQ(DetectKind("download", "image/webp"), Kind::kImage);
  EXPECT_EQ(DetectKind("download", "application/octet-stream"), Kind::kOther);
  EXPECT_EQ(DetectKind("", ""), Kind::kOther);
  EXPECT_EQ(DetectKind("README", "", "Plain words only"), Kind::kOther);
  EXPECT_EQ(DetectKind("data.bin", "application/json", "{\"a\":1}"), Kind::kCode);
}

}  // namespace
}  // namespace veyra::downloads
