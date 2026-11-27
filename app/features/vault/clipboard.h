// The OS clipboard for Veyra Vault and Stash (VAULT_SPEC §11.6): paste reads file lists, images and text in the
// browser process (pages never read the clipboard themselves); copy writes text, URLs and images.
// Windows: app/platform/win/clipboard_win.cc (CF_HDROP, "PNG", CF_DIBV5 / CF_DIB, CF_UNICODETEXT).
// macOS: app/platform/mac/clipboard_mac.mm (stub in v1: text only; see the file).
// UI thread. Covers: VLT-005, STH-003

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace veyra::vault::clipboard {

struct Contents {
  std::vector<std::string> files;  // UTF-8 paths (file lists copied in Explorer / Finder)
  std::vector<uint8_t> png;        // an image, as PNG
  std::string text;                // UTF-8
};

// What the clipboard holds now (files first, then an image, then text).
Contents Read();
bool WriteText(const std::string& utf8);
// |png| is a PNG image; on Windows a CF_DIB copy is added for apps that do not read PNG.
bool WriteImage(const std::vector<uint8_t>& png);

}  // namespace veyra::vault::clipboard
