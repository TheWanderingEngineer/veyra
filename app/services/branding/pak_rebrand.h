// Puts Veyra's name into Chromium's locale packs (LIC-002, KNOWN_GAPS #12).
//
// CEF's locales/<lang>.pak files hold Chromium's UI strings ("About Chromium",
// "$1 - Chromium", "Chromium is using your camera"). Changing them at the
// source (chromium_strings.grd) changes every message fingerprint and breaks
// the translations, so Veyra rewrites the built packs instead: "Chromium"
// becomes "Veyra" in every string. Strings that credit the Chromium project or
// its authors are found once in en-US.pak; in English only their product name
// changes, other languages keep them as they are. CEF-free and platform-neutral.
#pragma once

#include <cstdint>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::branding {

// Data pack (".pak", version 5): resources in file order, aliases kept.
struct Pak {
  uint8_t encoding = 1;  // 0 binary, 1 UTF-8, 2 UTF-16
  struct Entry {
    uint16_t id = 0;
    std::string data;
  };
  struct Alias {
    uint16_t id = 0;
    uint16_t index = 0;  // into entries
  };
  std::vector<Entry> entries;
  std::vector<Alias> aliases;
};

// Parses a version 5 pack. Returns false on any malformed input.
bool ParsePak(std::string_view bytes, Pak& out);
std::string SerializePak(const Pak& pak);

// Ids of strings that credit Chromium ("The Chromium Authors", "the Chromium
// open source project", "Chromium Embedded Framework", "Chromium OS"),
// detected in the English pack.
std::set<uint16_t> ProtectedIds(const Pak& english);

// Replaces "Chromium" with "Veyra". Strings in |credits| change only in the
// English pack (|english|), and there only where "Chromium" names the product,
// not the project. Compressed (gzip/brotli) entries and UTF-16 packs are left
// alone. Returns the number of strings changed; running it again changes none.
int Rebrand(Pak& pak, const std::set<uint16_t>& credits, bool english);

}  // namespace veyra::branding
