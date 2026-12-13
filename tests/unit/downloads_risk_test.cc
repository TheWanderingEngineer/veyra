// Covers: DL-010 (risky downloads held before saving; security audit 2026-12-12 S7):
// app/features/downloads/core/download_risk.h and download_gesture.h.

#include "app/features/downloads/core/download_gesture.h"
#include "app/features/downloads/core/download_risk.h"

#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::downloads {
namespace {

constexpr RiskPlatform kWin = RiskPlatform::kWindows;
constexpr RiskPlatform kMac = RiskPlatform::kMac;

RiskInput In(std::string name, std::string url, Gesture gesture = Gesture::kYes, RiskPlatform platform = kWin,
             std::string page = "https://example.com/page") {
  RiskInput in;
  in.file_name = std::move(name);
  in.url = std::move(url);
  in.page_url = std::move(page);
  in.gesture = gesture;
  in.platform = platform;
  return in;
}

TEST(DownloadsRiskTest, TypesPerPlatform) {
  for (const char* n : {"setup.exe", "A.MSI", "run.bat", "x.cmd", "s.ps1", "v.vbs", "w.js", "h.hta", "i.scr",
                        "c.cpl", "m.msix", "j.jar", "a.application", "r.reg", "d.iso", "d.vhdx", "evil.exe. ."}) {
    EXPECT_EQ(ClassifyRiskType(n, kWin), RiskType::kProgram) << n;
  }
  for (const char* n : {"i.pkg", "x.command", "a.dmg", "j.jar", "t.terminal", "f.fileloc"}) {
    EXPECT_EQ(ClassifyRiskType(n, kMac), RiskType::kProgram) << n;
  }
  // A Windows program is only a file on the Mac, and the other way round.
  EXPECT_EQ(ClassifyRiskType("setup.exe", kMac), RiskType::kNone);
  EXPECT_EQ(ClassifyRiskType("run.command", kWin), RiskType::kNone);
  EXPECT_EQ(ClassifyRiskType("a.dmg", kWin), RiskType::kNone);
  // Folder-view credential leaks: everywhere.
  for (RiskPlatform p : {kWin, kMac}) {
    for (const char* n : {"x.library-ms", "x.searchConnector-ms", "x.search-ms", "x.settingcontent-ms",
                          "x.website", "X.LIBRARY-MS"}) {
      EXPECT_EQ(ClassifyRiskType(n, p), RiskType::kAlwaysHold) << n;
    }
  }
  // Chromium renames these on Windows; held should one keep its name. Harmless on the Mac.
  for (const char* n : {"x.url", "x.lnk", "x.scf", "x.local"}) {
    EXPECT_EQ(ClassifyRiskType(n, kWin), RiskType::kAlwaysHold) << n;
    EXPECT_EQ(ClassifyRiskType(n, kMac), RiskType::kNone) << n;
  }
  // Ordinary files never.
  for (RiskPlatform p : {kWin, kMac}) {
    for (const char* n : {"a.zip", "a.pdf", "a.docx", "a.png", "a.mp4", "a.txt", "a.7z", "a.dll", "noext",
                          "x.download", ".exe"}) {
      EXPECT_EQ(ClassifyRiskType(n, p), RiskType::kNone) << n;
    }
  }
}

TEST(DownloadsRiskTest, DecoyNames) {
  for (const char* n : {"invoice.pdf.exe", "photo.JPG.scr", "report.docx.js", "Scan.pdf .exe", "a.txt.bat",
                        "invoice                                   .exe", "inv\xC2\xA0\xC2\xA0\xC2\xA0.exe",
                        "x\xE3\x85\xA4\xE3\x85\xA4\xE3\x85\xA4y.exe",  // U+3164 Hangul filler
                        "invoice\xE2\x80\xAE" "fdp.exe"}) {                // U+202E right-to-left override
    EXPECT_TRUE(HasDecoyName(n)) << n;
  }
  for (const char* n : {"setup.exe", "node-v20.1.0-x64.msi", "Firefox Setup 128.0.exe", "app.x64.exe",
                        "My  App.exe", "VLC media player.exe", "python-3.12.4-amd64.exe",
                        ".pdf.exe"}) {
    EXPECT_FALSE(HasDecoyName(n)) << n;
  }
}

TEST(DownloadsRiskTest, InsecureRemoteUrls) {
  EXPECT_TRUE(IsInsecureRemoteUrl("http://example.com/setup.exe"));
  EXPECT_TRUE(IsInsecureRemoteUrl("HTTP://Example.COM:8080/x"));
  EXPECT_TRUE(IsInsecureRemoteUrl("http://8.8.8.8/x"));
  EXPECT_TRUE(IsInsecureRemoteUrl("http://user@evil.example/x"));
  for (const char* u : {"https://example.com/x", "http://127.0.0.1:8080/x", "http://localhost/x",
                        "http://app.localhost/x", "http://192.168.1.10/x", "http://10.0.0.2/x", "http://172.20.1.1/x",
                        "http://169.254.1.1/x", "http://100.74.232.97:8787/x", "http://nas/x", "http://nas.local/x",
                        "http://[::1]:80/x", "http://[fd00::1]/x", "ftp://example.com/x", "data:,x", "blob:x", ""}) {
    EXPECT_FALSE(IsInsecureRemoteUrl(u)) << u;
  }
  // Public addresses next to the private ranges.
  EXPECT_TRUE(IsInsecureRemoteUrl("http://172.32.0.1/x"));
  EXPECT_TRUE(IsInsecureRemoteUrl("http://100.128.0.1/x"));
  EXPECT_TRUE(IsInsecureRemoteUrl("http://192.169.0.1/x"));
}

TEST(DownloadsRiskTest, WebOrigin) {
  EXPECT_EQ(WebOrigin("https://Example.com/a?b#c"), "https://example.com");
  EXPECT_EQ(WebOrigin("https://example.com:443/a"), "https://example.com");
  EXPECT_EQ(WebOrigin("http://example.com:8080/a"), "http://example.com:8080");
  EXPECT_EQ(WebOrigin("blob:https://example.com/1234-5678"), "https://example.com");
  EXPECT_EQ(WebOrigin("http://[::1]:9000/x"), "http://[::1]:9000");
  EXPECT_EQ(WebOrigin("data:text/plain,x"), "");
  EXPECT_EQ(WebOrigin("veyra://downloads/"), "");
}

// The decision table: {type, https, gesture, origin} -> reason.
TEST(DownloadsRiskTest, DecisionTable) {
  const std::string https = "https://example.com/f/";
  // An installer clicked on an https site: saved, never asked. Also when the gesture is unknown.
  EXPECT_EQ(AssessDownload(In("setup.exe", https + "setup.exe")), RiskReason::kNone);
  EXPECT_EQ(AssessDownload(In("setup.exe", https + "setup.exe", Gesture::kUnknown)), RiskReason::kNone);
  // Ordinary files: never, whatever the delivery.
  for (const char* n : {"a.zip", "a.pdf", "a.docx", "a.png", "a.mp4", "a.dmg"}) {
    EXPECT_EQ(AssessDownload(In(n, "http://example.com/x", Gesture::kNo)), RiskReason::kNone) << n;
    EXPECT_EQ(AssessDownload(In(n, "data:application/octet-stream,x", Gesture::kNo)), RiskReason::kNone) << n;
  }
  EXPECT_EQ(AssessDownload(In("a.zip", "http://e.com/a.zip", Gesture::kNo, kMac)), RiskReason::kNone);
  // A program the page started without any user action.
  EXPECT_EQ(AssessDownload(In("setup.exe", https + "setup.exe", Gesture::kNo)), RiskReason::kNoGesture);
  EXPECT_EQ(AssessDownload(In("a.dmg", https + "a.dmg", Gesture::kNo, kMac)), RiskReason::kNoGesture);
  EXPECT_EQ(AssessDownload(In("a.dmg", https + "a.dmg", Gesture::kYes, kMac)), RiskReason::kNone);
  // Folder-view files: always, even after a click.
  EXPECT_EQ(AssessDownload(In("x.library-ms", https + "x")), RiskReason::kShellFile);
  EXPECT_EQ(AssessDownload(In("x.searchConnector-ms", https + "x", Gesture::kYes, kMac)), RiskReason::kShellFile);
  // Decoys, plain http from the internet, data: URLs: always for programs.
  EXPECT_EQ(AssessDownload(In("invoice.pdf.exe", https + "x")), RiskReason::kDisguisedName);
  RiskInput rtlo = In("invoicefdp.exe", https + "x");
  rtlo.raw_name = "invoice\xE2\x80\xAE" "fdp.exe";
  EXPECT_EQ(AssessDownload(rtlo), RiskReason::kDisguisedName);
  EXPECT_EQ(AssessDownload(In("setup.exe", "http://example.com/setup.exe")), RiskReason::kInsecure);
  EXPECT_EQ(AssessDownload(In("setup.exe", "http://192.168.1.2/setup.exe")), RiskReason::kNone);
  EXPECT_EQ(AssessDownload(In("setup.exe", "data:application/x-msdownload;base64,TVo=")), RiskReason::kDataUrl);
  // blob: from the page's own site is the page's file (gesture decides); from another site it is not.
  EXPECT_EQ(AssessDownload(In("setup.exe", "blob:https://example.com/1-2")), RiskReason::kNone);
  EXPECT_EQ(AssessDownload(In("setup.exe", "blob:https://example.com/1-2", Gesture::kNo)), RiskReason::kNoGesture);
  EXPECT_EQ(AssessDownload(In("setup.exe", "blob:https://ads.example.net/1-2")), RiskReason::kForeignBlob);
  EXPECT_EQ(AssessDownload(In("setup.exe", "blob:https://ads.example.net/1-2", Gesture::kYes, kWin, "")),
            RiskReason::kNone);  // No page known: not foreign.
  // http that redirected to https: the bytes came over https.
  RiskInput upgraded = In("setup.exe", https + "setup.exe");
  upgraded.original_url = "http://example.com/setup.exe";
  EXPECT_EQ(AssessDownload(upgraded), RiskReason::kNone);
  // NeedsGesture only when the gesture is the last question.
  EXPECT_TRUE(NeedsGesture(In("setup.exe", https + "setup.exe")));
  EXPECT_FALSE(NeedsGesture(In("setup.exe", "http://example.com/setup.exe")));
  EXPECT_FALSE(NeedsGesture(In("x.library-ms", https + "x")));
  EXPECT_FALSE(NeedsGesture(In("a.zip", https + "a.zip")));
  EXPECT_FALSE(NeedsGesture(In("setup.exe", https + "setup.exe", Gesture::kYes, kMac)));
  EXPECT_EQ(RiskReasonName(RiskReason::kNoGesture), "no-gesture");
  EXPECT_EQ(RiskReasonName(RiskReason::kShellFile), "shell-file");
  EXPECT_EQ(RiskReasonName(RiskReason::kNone), "");
}

TEST(DownloadsGestureTest, BrowserInitiatedTransitions) {
  EXPECT_FALSE(IsBrowserInitiatedTransition(0));             // TT_LINK
  EXPECT_FALSE(IsBrowserInitiatedTransition(0x40000000));    // TT_LINK | client redirect (script, meta refresh)
  EXPECT_FALSE(IsBrowserInitiatedTransition(7));             // TT_FORM_SUBMIT
  EXPECT_FALSE(IsBrowserInitiatedTransition(3));             // TT_AUTO_SUBFRAME
  EXPECT_TRUE(IsBrowserInitiatedTransition(1));              // TT_EXPLICIT (address bar, LoadURL)
  EXPECT_TRUE(IsBrowserInitiatedTransition(2));              // TT_AUTO_BOOKMARK
  EXPECT_TRUE(IsBrowserInitiatedTransition(5));              // TT_GENERATED (address-bar search)
  EXPECT_TRUE(IsBrowserInitiatedTransition(0x08000001));     // TT_EXPLICIT | from API
  // A page can reload itself, open windows or go back by script: only with the gesture bit.
  EXPECT_FALSE(IsBrowserInitiatedTransition(8));             // TT_RELOAD
  EXPECT_FALSE(IsBrowserInitiatedTransition(6));             // TT_AUTO_TOPLEVEL
  EXPECT_FALSE(IsBrowserInitiatedTransition(0x01000000));    // TT_LINK | back/forward
}

TEST(DownloadsGestureTest, Lookup) {
  using A = GestureTracker::Answer;
  GestureTracker t;
  const std::string page = "https://site.example/page";
  const std::string file = "https://cdn.example/setup.exe";
  // Not started by a page (no CanDownload): the user's (Save as, Retry).
  EXPECT_EQ(t.Lookup(1, file, file, 1000), A::kUser);

  // A page the user opened long ago starts it by script: ask the page.
  t.NoteNavigation(1, true, page, /*user=*/true, false, 1000);
  t.NoteNavigation(1, true, file, /*user=*/false, false, 100'000);
  t.NoteWebDownload(file, 100'010);
  EXPECT_EQ(t.Lookup(1, file, file, 100'020), A::kAskPage);
  // ... the same page opened by the user a few seconds before ("download starts in 5 s"): the user's.
  t.NoteNavigation(1, true, page, /*user=*/true, false, 95'000);
  EXPECT_EQ(t.Lookup(1, file, file, 100'020), A::kUser);

  // A click on the link (gesture on the download's navigation), with a redirect to the file.
  GestureTracker c;
  c.NoteNavigation(2, true, page, false, false, 0);
  c.NoteNavigation(2, true, "https://site.example/get?id=1", true, false, 200'000);
  c.NoteNavigation(2, true, file, true, /*is_redirect=*/true, 200'050);
  c.NoteWebDownload(file, 200'100);
  EXPECT_EQ(c.Lookup(2, "https://site.example/get?id=1", file, 200'200), A::kUser);
  // Other tabs know nothing of it.
  EXPECT_EQ(c.Lookup(3, "https://site.example/get?id=1", file, 200'200), A::kAskPage);

  // A page reached by a script redirect (no gesture) that starts a download: ask the page, even though the
  // page before it was opened by the user.
  GestureTracker d;
  d.NoteNavigation(4, true, "https://search.example/", true, false, 0);
  d.NoteNavigation(4, true, "https://landing.example/", false, false, 1000);
  d.NoteNavigation(4, true, "https://landing.example/payload.exe", false, false, 2000);
  d.NoteWebDownload("https://landing.example/payload.exe", 2100);
  EXPECT_EQ(d.Lookup(4, "https://landing.example/payload.exe", "https://landing.example/payload.exe", 2200),
            A::kAskPage);
  // A blob: download (no navigation) from that page: ask the page too.
  d.NoteWebDownload("blob:https://landing.example/1-2", 3000);
  EXPECT_EQ(d.Lookup(4, "blob:https://landing.example/1-2", "blob:https://landing.example/1-2", 3100), A::kAskPage);
  // The CanDownload note expires: after the window it counts as the user's (fail open, never a false alarm).
  EXPECT_EQ(d.Lookup(4, "blob:https://landing.example/1-2", "blob:https://landing.example/1-2", 3000 + 61'000),
            A::kUser);
  d.Forget(4);
  d.NoteWebDownload("https://landing.example/payload.exe", 70'000);
  EXPECT_EQ(d.Lookup(4, "https://landing.example/payload.exe", "https://landing.example/payload.exe", 70'100),
            A::kAskPage);

  // Fragments do not matter; memory stays bounded.
  GestureTracker e;
  e.NoteNavigation(5, true, "https://a.example/f.exe#x", true, false, 0);
  e.NoteWebDownload("https://a.example/f.exe", 10);
  EXPECT_EQ(e.Lookup(5, "https://a.example/f.exe", "https://a.example/f.exe", 20), A::kUser);
  for (int i = 0; i < 1000; ++i) {
    e.NoteNavigation(5, true, "https://a.example/" + std::to_string(i), false, false, 100 + i);
    e.NoteWebDownload("https://a.example/" + std::to_string(i), 100 + i);
  }
  EXPECT_LE(e.SizeForTest(), 16u + 64u);
}

}  // namespace
}  // namespace veyra::downloads
