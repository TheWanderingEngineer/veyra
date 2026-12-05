// The live backgrounds of this build (live_catalog.h), in the order the Customize panel shows them.
//
// One brace-initialized LiveBackground per clip:
//   {"<id>", "<Name>", "<category>", "<file>.webm", <bytes>, "<sha256>",
//    "<poster>.webp", <poster bytes>, "<poster sha256>", <width>, <height>, "<dark|light>"},
// tools/design/encode_background.ps1 prints the exact line for a clip it encoded. Use a new file name (e.g. a "-v2"
// suffix) whenever a clip's bytes change: devices that already downloaded the old file then fetch the new one, and
// the old file is cleaned from their cache once it is no longer listed here. Publish the files to the feed first
// (tools/release/publish_backgrounds.ps1), then ship the build that lists them.
//
// Empty until the real clips are chosen: the Live section of the Customize panel appears once this lists a clip.
// Example (not a real file):
//   {"rainy-window", "Rainy window", "rain", "rainy-window-v1.webm", 18874368,
//    "0000000000000000000000000000000000000000000000000000000000000000", "rainy-window-v1.webp", 142336,
//    "0000000000000000000000000000000000000000000000000000000000000000", 2560, 1440, "dark"},
