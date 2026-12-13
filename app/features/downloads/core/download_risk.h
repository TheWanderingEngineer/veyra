// Risky downloads that are held before they are saved (DL-010, security
// audit 2026-12-12 S7). CEF-free; unit tested in
// tests/unit/downloads_risk_test.cc.
//
// Veyra's CefDownloadHandler takes every download over from Chromium, which
// skips Chromium's own "dangerous file" hold (no danger type, no Safe
// Browsing). Mark-of-the-Web / com.apple.quarantine still come from Chromium
// (SmartScreen, Defender, Gatekeeper and XProtect check the file when it is
// opened). This decides the few cases where Veyra asks first, chosen so that
// an ordinary download (an installer, a zip, a PDF clicked on a site) never
// asks:
//   - files Windows Explorer reads just by showing the folder, or that are
//     never a legitimate web download (credential leaks such as
//     CVE-2025-24054): always held;
//   - programs and scripts for this computer (RiskType::kProgram) when
//     something about the download is off: a decoy name ("invoice.pdf.exe",
//     a run of blanks before the extension), a plain-http source on the
//     internet, a data: URL, a blob: URL made by another site than the page,
//     or no user action behind it (a drive-by: the page started it without
//     any click, on a page the user did not open or touch).
// Everything else is saved as before.

#pragma once

#include <string>
#include <string_view>

namespace veyra::downloads {

// The rules differ a little between the platforms (a .command file is a
// program on the Mac, harmless on Windows).
enum class RiskPlatform { kWindows, kMac };
RiskPlatform CurrentRiskPlatform();

enum class RiskType {
  kNone,
  kProgram,     // Runs code on this platform when opened (or mounts as a disk with programs).
  kAlwaysHold,  // Harmful just by sitting in a folder (Explorer reads it), never needed from the web.
};
RiskType ClassifyRiskType(std::string_view file_name, RiskPlatform platform);

// Was a user action behind the download? kUnknown never causes a hold.
enum class Gesture { kYes, kNo, kUnknown };

enum class RiskReason {
  kNone,
  kShellFile,      // kAlwaysHold type.
  kDisguisedName,  // A program named to look like a document.
  kInsecure,       // A program over plain http from the internet.
  kDataUrl,        // A program from a data: URL.
  kForeignBlob,    // A program from a blob: URL of another site than the page.
  kNoGesture,      // A program the page started without any user action.
};
std::string_view RiskReasonName(RiskReason reason);

struct RiskInput {
  std::string file_name;     // The name it would be saved under (sanitized).
  std::string raw_name;      // The name the site sent, before sanitizing ("" = file_name).
  std::string url;           // Final download URL.
  std::string original_url;  // First URL of the redirect chain ("" = same as url).
  std::string page_url;      // The page it came from ("" = unknown).
  Gesture gesture = Gesture::kUnknown;
  RiskPlatform platform = RiskPlatform::kWindows;
};

// The reason to hold the download, or kNone. Never kNoGesture for a gesture
// of kYes or kUnknown.
RiskReason AssessDownload(const RiskInput& input);

// True when AssessDownload's answer depends on the gesture: a program with no
// other reason to hold it. Callers only look the gesture up then.
bool NeedsGesture(const RiskInput& input);

// "invoice.pdf.exe", "photo.jpg   .scr": a program whose name hides behind a
// document or media extension, or whose real extension is pushed out of
// sight by a run of blanks. Only meaningful for programs.
bool HasDecoyName(std::string_view file_name);

// http: to a host on the internet (not loopback, a private, link-local or
// CGNAT/Tailscale address, or a .local / .localhost / single-label name).
bool IsInsecureRemoteUrl(std::string_view url);

// "scheme://host[:port]" of a web URL (lowercase scheme and host), of the URL
// inside a blob: URL, else "".
std::string WebOrigin(std::string_view url);

}  // namespace veyra::downloads
