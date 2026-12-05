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
// Sources and credits: Settings → About Veyra (ui/src/pages/settings/AboutSection.svelte, same order). Encoded
// with tools/design/encode_background.ps1 from the Pixabay / Pexels originals; one entry per line (publish_backgrounds.ps1
// reads them line by line).
{"pixel-storm-cabin", "Pixel cabin in a storm", "pixel", "pixel-storm-cabin-v1.webm", 10514777, "35726e515d92855be334226fc7d1e6963b63e3ebd085fb5802f6232a58cc248d", "pixel-storm-cabin-v1.webp", 77662, "0db8efef7e1c44c1e14338e34ef64557d4b57f4b5f5a86a35d1e07f49a12bfdd", 2560, 1440, "dark"},
{"pixel-snow-cabin", "Pixel snowy cabin", "pixel", "pixel-snow-cabin-v1.webm", 4590468, "ecc2bc2583c225796a3fdff3377d78aecf426781b40a732a4f28ca98020bf775", "pixel-snow-cabin-v1.webp", 60244, "223797d0c3597c1f935d1f699110a4d47da3764be9c326123516a0103e153fd6", 2560, 1440, "dark"},
{"rainy-window-cat", "Cat at a rainy window", "anime", "rainy-window-cat-v1.webm", 3171411, "da4107d984a6b15a63d2682ba2e0057c6e5ab700cc6b11db567a649384d7fefb", "rainy-window-cat-v1.webp", 45008, "ee5853b6a6c41db11602e468697ae27f4dcf6f08bf89112426cdbc0819d43670", 2560, 1440, "dark"},
{"rain-on-glass", "Rain on glass", "rain", "rain-on-glass-v1.webm", 16433608, "4dc86bbdfaa95bb9d267e8618d9e0fa16d0fc46f2e96f2c191aacd3803c5f912", "rain-on-glass-v1.webp", 182022, "03188e4a69305c20ec615fd75c32da8049dc2efd25df299d95bf7a520a7678eb", 2560, 1440, "dark"},
{"fireplace", "Fireplace", "cozy", "fireplace-v1.webm", 6176498, "cb12d4212e05128dd891c4164633eab41df72c7734ad06579fc3e25542188383", "fireplace-v1.webp", 61608, "fbf32e3b6b69b42994931c7314a36fd4f04bd715c1f325a9b5b30e119a20155b", 2560, 1440, "dark"},
{"northern-lights", "Northern lights", "nature", "northern-lights-v1.webm", 3593899, "b484721c6408e2ee1cb846843baee69ea8cb8b80572e438938cfc077c954d300", "northern-lights-v1.webp", 31636, "1697956a490b7c63cc5128a1ac41a752f84ec48e2f88f8cff55e39e23c8eda5a", 2560, 1440, "dark"},
{"night-train", "Night train", "anime", "night-train-v1.webm", 6140274, "5d787015e06641b8468aa0c0e950c091a80607e095d219608d8f5c81b274de24", "night-train-v1.webp", 71124, "c07dc38f030fe1e77c4a307c93e13bb6a4d48d7b5c6b439ac8b4cc938d201c0c", 2560, 1440, "dark"},
{"fuji-street", "Street under Mt. Fuji", "anime", "fuji-street-v1.webm", 8615148, "58914321b30a6cb00353c6c8c5b554a4773141042dd45e2f4e650ed4e8b5550d", "fuji-street-v1.webp", 208026, "e3fbaaf7c6e34b069c85dcb0b0ef43a4ff7d6aca1f22c8fbce7acea469b09d87", 2560, 1440, "dark"},
{"snowy-pines", "Snowfall in the pines", "nature", "snowy-pines-v1.webm", 22552760, "03ee16b8a812c6728d054f1a0467ddca190e432a2e9d723ee4f46f68d06653ec", "snowy-pines-v1.webp", 507848, "96a5f76f206454bb92cb7a04113ff6ac3e8928de03488f0dc3d2c6dd4d4b71ea", 2560, 1440, "dark"},
{"mountain-fog", "Mountain fog", "nature", "mountain-fog-v1.webm", 2490470, "7469c7284f6961d271bbf2431db0febc2f8b03549cc483c9e56f59e08e65f7bb", "mountain-fog-v1.webp", 54958, "6baaff7b199a91a311a1c6181f1d2cd67941f320f584ec08d3a982142ce88cc9", 2560, 1440, "dark"},
{"pixel-waterfall", "Pixel waterfall village", "pixel", "pixel-waterfall-v1.webm", 748593, "33ef8bbaaa87a51e8896bf1dd8ef5d305773af0118ca087753490f7ad9e36426", "pixel-waterfall-v1.webp", 35346, "51a4f3457e2c0620b89d2b1a92e4d2c4a8410c01f98b5cca172823f5a6f67f00", 2560, 1440, "dark"},
{"rainy-porch", "Rainy porch fireplace", "cozy", "rainy-porch-v1.webm", 2961420, "29b593c089c01e856ce8da8bc743617da7abed5550740e3238c372cada3750b1", "rainy-porch-v1.webp", 88208, "66d61b2856fbd49bcf41c5ddbb73fd77503af18f881450efa1ff85984f04629c", 1920, 1080, "dark"},
{"garden-rain", "Rain on a garden window", "rain", "garden-rain-v1.webm", 2391135, "877b46d2db9598bdcb2790d059c277d726f1f29c7bafe18bbd88eaac177e46d2", "garden-rain-v1.webp", 63996, "220856cce4a90300480b10078e52b49ec337cadccb0337ac77eea537dd6eefa6", 2560, 1440, "dark"},
{"moonlit-lake", "Moonlit lake", "nature", "moonlit-lake-v1.webm", 8029435, "860ee773ad13711a5af48020a1ac15ca76481847c7402df002914326980e6157", "moonlit-lake-v1.webp", 232710, "a15d6c711557b08ef2542e290fde0c6c8b1d49d888a6a0382228373fb9760dac", 1920, 1080, "dark"},
