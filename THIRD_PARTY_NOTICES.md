# Third-party notices

Veyra includes or downloads the third-party components below (LIC-001, LIC-005). This file grows with every new
dependency (requirements 0.6 rule 4). Chromium/CEF, SQLite and the internal UI's npm packages are to be added here
by their owners; this first version covers what Shields (ADR-0005) brought in.

## Shields engine: adblock-rust and its Rust dependencies

Linked statically into `veyra.dll` (Windows) / the app and helper executables (macOS) from
`app/services/shields/rust/` (crate `veyra_shields`, a C ABI wrapper). Versions are pinned by
`app/services/shields/rust/Cargo.lock`; sources are on crates.io (`https://crates.io/crates/<name>/<version>`).

| Crate | Version | License | Notes |
|---|---|---|---|
| adblock (Brave's adblock-rust, https://github.com/brave/adblock-rust) | 0.13.6 | MPL-2.0 | Unmodified. MPL-2.0 source availability: the exact source is the crates.io package of this version. |
| addr | 0.15.6 | MIT OR Apache-2.0 | |
| aho-corasick | 1.1.5 | Unlicense OR MIT | |
| arrayvec | 0.7.8 | MIT OR Apache-2.0 | |
| base64 | 0.23.1 | MIT OR Apache-2.0 | |
| bitflags | 2.13.2 | MIT OR Apache-2.0 | |
| cssparser, selectors, dtoa-short | 0.35.0, 0.32.0, 0.3.5 | MPL-2.0 | Servo's CSS parser (adblock's `css-validation` feature, Shields v2). Unmodified; the exact source is the crates.io package of each version. |
| derive_more, new_debug_unreachable, phf, phf_shared, precomputed-hash | 2.1.1, 1.0.6, 0.11.3, 0.11.3, 0.1.1 | MIT | |
| dtoa, log, servo_arc, siphasher | 1.0.11, 0.4.35, 0.4.3, 1.0.4 | MIT OR Apache-2.0 | |
| either | 1.19.0 | MIT OR Apache-2.0 | |
| flatbuffers | 25.12.19 | Apache-2.0 | |
| icu_collections, icu_locale_core, icu_normalizer, icu_normalizer_data, icu_properties, icu_properties_data, icu_provider | 2.4.0 | Unicode-3.0 | ICU4X (Unicode data) |
| idna | 1.1.0 | MIT OR Apache-2.0 | |
| idna_adapter | 1.2.2 | Apache-2.0 OR MIT | |
| itertools | 0.14.0 | MIT OR Apache-2.0 | |
| itoa | 1.0.19 | MIT OR Apache-2.0 | |
| litemap | 0.8.3 | Unicode-3.0 | |
| memchr | 2.8.3 | Unlicense OR MIT | |
| percent-encoding | 2.3.2 | MIT OR Apache-2.0 | |
| potential_utf | 0.1.6 | Unicode-3.0 | |
| psl, psl-types | 2.1.260, 2.0.11 | MIT OR Apache-2.0 | Embeds the Public Suffix List (MPL-2.0, https://publicsuffix.org/) |
| regex, regex-automata, regex-syntax | 1.13.2, 0.4.19, 0.8.12 | MIT OR Apache-2.0 | |
| rustc-hash | 2.1.3 | Apache-2.0 OR MIT | |
| seahash | 4.1.0 | MIT | |
| serde, serde_core, serde_json | 1.0.229, 1.0.229, 1.0.154 | MIT OR Apache-2.0 | |
| smallvec | 1.16.6 | MIT OR Apache-2.0 | |
| stable_deref_trait | 1.2.1 | MIT OR Apache-2.0 | |
| thiserror | 1.0.69 | MIT OR Apache-2.0 | |
| tinystr, writeable, yoke, zerofrom, zerotrie, zerovec | 0.8.5, 0.6.4, 0.8.4, 0.1.8, 0.2.5, 0.11.9 | Unicode-3.0 | |
| utf_types, utf8_iter | 1.0.0, 1.1.0 | Apache-2.0 OR MIT | |
| zmij | 1.0.23 | MIT | |
| Rust standard library (rustc 1.100.0) | 1.100.0 | MIT OR Apache-2.0 | |

Build-time only (procedural macros, not shipped): displaydoc, proc-macro2, quote, serde_derive, syn 2 and 3,
synstructure, thiserror-impl, unicode-ident ((MIT OR Apache-2.0) AND Unicode-3.0), yoke-derive, zerofrom-derive,
zerovec-derive, rustc_version, semver, cssparser-macros (MPL-2.0), derive_more-impl, phf_codegen,
phf_generator, phf_macros, rand, rand_core (all MIT and/or Apache-2.0 unless noted).

Veyra's own scriptlet and redirect resources (`app/services/shields/rust/js/`) are written for Veyra; they
implement the uBlock Origin / AdGuard filter syntax but contain no code from those projects (GPL-3.0).

## Shields filter lists (LIC-005)

A snapshot of each list ships in `resources/shields/lists/` (date and SHA-256 in `resources/shields/snapshot.json`)
so the first launch works offline (SHLD-003); afterwards Veyra downloads updates from the sources below
(`docs/NETWORK_ENDPOINTS.md` R3). The lists are data, never code (SEC-008). Each list keeps its original header with
its own license and attribution; the files are unmodified copies.

| List | Authors | License | Source |
|---|---|---|---|
| EasyList | The EasyList authors (https://easylist.to/) | GPL-3.0-or-later, or CC BY-SA 3.0 (https://easylist.to/pages/licence.html) | https://easylist.to/easylist/easylist.txt |
| EasyPrivacy | The EasyList authors | GPL-3.0-or-later, or CC BY-SA 3.0 | https://easylist.to/easylist/easyprivacy.txt |
| EasyList Cookie List | The EasyList authors (Fanboy) | CC BY 3.0 (list header) | https://secure.fanboy.co.nz/fanboy-cookiemonster.txt |
| Fanboy's Annoyance List (Aggressive level only) | Fanboy / The EasyList authors | CC BY 3.0 (list header) | https://secure.fanboy.co.nz/fanboy-annoyance.txt |
| uBlock Origin filters, Privacy, Unbreak, Quick fixes | Raymond Hill and the uBlock Origin contributors (https://github.com/uBlockOrigin/uAssets) | GPL-3.0 | https://ublockorigin.github.io/uAssets/filters/{filters,privacy,unbreak,quick-fixes}.min.txt |
| Peter Lowe's Ad and tracking server list | Peter Lowe (https://pgl.yoyo.org/adservers/) | Free for non-commercial use; see https://pgl.yoyo.org/adservers/policy.php | https://pgl.yoyo.org/adservers/serverlist.php?hostformat=adblockplus&showintro=1&mimetype=plaintext |

GPL-3.0 and CC BY-SA lists are distributed as separate data files alongside the program (not linked into it);
their full license texts are at https://www.gnu.org/licenses/gpl-3.0.html and
https://creativecommons.org/licenses/by-sa/3.0/. Peter Lowe's list is used for personal, non-commercial use only;
review its policy before any commercial distribution.

The small redirect resources (empty script, empty text/CSS/JSON/HTML, transparent 1x1 GIF and small PNGs) are
Veyra's own trivial data (`app/services/shields/rust/src/lib.rs`), named after uBlock Origin's resource names.

## Auto-update: Monocypher and miniz

Linked statically into `veyra.dll`, the launcher/installer (`veyra.exe` in the install root, `veyra-setup-*.exe`) and
`veyra_release_tool` (ADR-0004, `cmake/UpdateDeps.cmake`). Each is downloaded once into the dependency cache from its
official release and verified by SHA-256 at configure time (`docs/NETWORK_ENDPOINTS.md` B12, B13). Unmodified.

| Component | Version | License | Source | SHA-256 of the release archive |
|---|---|---|---|---|
| Monocypher (Ed25519 signatures with SHA-512, RFC 8032; `src/monocypher.c` + `src/optional/monocypher-ed25519.c`) | 4.0.2 | BSD-2-Clause OR CC0-1.0 (Veyra uses it under BSD-2-Clause: Copyright (c) 2017-2023 Loup Vaillant, 2017-2019 Michael Savage, 2017-2023 Fabio Scotoni) | https://monocypher.org/download/monocypher-4.0.2.tar.gz (SHA-512 published at the same address + `.sha512`, checked) | `38d07179738c0c90677dba3ceb7a7b8496bcfea758ba1a53e803fed30ae0879c` |
| miniz (zip/deflate for update packages) | 3.0.2 | MIT (Copyright 2013-2014 RAD Game Tools and Valve Software, 2010-2014 Rich Geldreich and Tenacious Software LLC) | https://github.com/richgel999/miniz/releases/download/3.0.2/miniz-3.0.2.zip | `ada38db0b703a56d3dd6d57bf84a9c5d664921d870d8fea4db153979fb5332c5` |

The BSD-2-Clause and MIT texts require the copyright notice and license text in binary distributions: the
installer and the about page do not show them yet; the release pipeline must ship this file (docs/RELEASE.md).
SHA-256 for package hashes is Veyra's own code (`app/services/update/sha256.cc`, checked against the FIPS 180-4
test vectors).

## Sync client: libsodium and zstd

Linked statically into `veyra.dll` (Windows) / the app and helper executables (macOS) and the unit tests
(`cmake/FetchSodium.cmake`, `cmake/FetchZstd.cmake`). Downloaded once into the dependency cache from the official
release and verified by SHA-256 at configure time (`docs/NETWORK_ENDPOINTS.md` B14, B15), compiled from source.
Unmodified (Veyra only adds libsodium's pre-generated `builds/msvc/version.h` as `include/sodium/version.h`, as the
project's own Zig build does).

| Component | Version | License | Source | SHA-256 of the release archive |
|---|---|---|---|---|
| libsodium (XChaCha20-Poly1305, HKDF-SHA256, BLAKE2b, Argon2id, Ed25519, X25519 boxes; all of `src/libsodium`) | 1.0.22 | ISC (Copyright (c) 2013-2026 Frank Denis) | https://download.libsodium.org/libsodium/releases/libsodium-1.0.22.tar.gz (minisign signature checked with key `RWQf6LRCGA9i53mlYecO4IzT51TGPpvWucNSCh1CBM0QTaLn73Y7GFO3`) | `adbdd8f16149e81ac6078a03aca6fc03b592b89ef7b5ed83841c086191be3349` |
| zstd (`lib/common`, `lib/compress`, `lib/decompress`; no multithreading, legacy formats or dictionary builder) | 1.5.7 | BSD-3-Clause OR GPL-2.0-only (Veyra uses it under BSD-3-Clause: Copyright (c) Meta Platforms, Inc. and affiliates) | https://github.com/facebook/zstd/releases/download/v1.5.7/zstd-1.5.7.tar.gz (published `.sha256` checked) | `eb33e51f49a15e023950cd7825ca74a4a2b43db8354825ac24fc1b7ee09e6fa3` |

The ISC and BSD-3-Clause texts require the copyright notice and license text in binary distributions (shipped with
this file, docs/RELEASE.md).

## Password manager: Public Suffix List

Compiled into `veyra.dll` / the app and the unit tests for the password manager's same-site rule
(`app/features/passwords/core/public_suffix.h`, `cmake/PublicSuffixList.cmake`). Kept in the repository, not
downloaded; the configure step checks the file against the pinned SHA-256. Unmodified: it is the copy Chromium
158.0.8127.18 ships as `net/base/registry_controlled_domains/effective_tld_names.dat` (Mozilla's list with a two-line
Chromium comment), so the rules match the engine's own cookie handling.

| Component | Version | License | Source | SHA-256 of the file |
|---|---|---|---|---|
| Public Suffix List (`resources/publicsuffix/public_suffix_list.dat`, ICANN and private sections) | Chromium commit 6449d9f9 (2026-11-03), git blob 15a397c8 | MPL-2.0 (Mozilla Foundation and the list's contributors) | https://publicsuffix.org/list/public_suffix_list.dat, via Chromium | `d4d5c24befb4a21306ace7f28cb04d35121d90f300f8c56c442937f9d1b5e278` |

MPL-2.0 source availability: the file itself is in Veyra's source tree, unchanged. The unit tests
(`tests/unit/passwords_psl_test.cc`) carry the list project's `test_psl.txt` cases (also MPL-2.0).

## Sync server (server/veyra-sync, ADR-0003)

Go modules of the self-hosted sync server (runs on the mini PC; not part of the browser). Versions are pinned in
`server/veyra-sync/go.sum`; the image's base is Google's distroless `static-debian12` (a few Debian data
packages such as ca-certificates and tzdata, under their Debian licenses).

| Module | Version | License | Notes |
|---|---|---|---|
| modernc.org/sqlite (+ modernc.org/libc, mathutil, memory) | 1.63.0 (1.80.1, 1.7.1, 1.12.1) | BSD-3-Clause | SQLite transpiled to Go; SQLite itself is public domain |
| google.golang.org/protobuf | 1.36.12 | BSD-3-Clause | |
| golang.org/x/crypto, golang.org/x/sys | 0.59.0, 0.50.0 | BSD-3-Clause | XChaCha20-Poly1305, BLAKE2b, Argon2, NaCl box (reference client) |
| github.com/klauspost/compress | 1.20.5 | BSD-3-Clause | zstd, reference client only |
| github.com/remyoudompheng/bigfft, github.com/google/uuid | 2023-01-29, 1.6.0 | BSD-3-Clause | indirect (modernc) |
| github.com/dustin/go-humanize, github.com/mattn/go-isatty, github.com/ncruces/go-strftime | 1.1.0, 0.0.24, 1.1.0 | MIT | indirect (modernc) |

## UI typeface: Inter (design v2, docs/design/REDESIGN.md)

Bundled with the internal UI (`ui/src/assets/fonts/`, served from the page's own origin, never loaded from the
network). Two unmodified woff2 subsets of the variable font (weight and optical-size axes), taken from the npm
package `@fontsource-variable/inter` 5.3.0 (Google Fonts build v20 of Inter 4): `inter-latin.woff2` (Latin, 73 KB,
file `inter-latin-opsz-normal.woff2` of the package) and `inter-latin-ext.woff2` (Latin Extended, 133 KB,
`inter-latin-ext-opsz-normal.woff2`). The licence text is next to them (`ui/src/assets/fonts/OFL.txt`).

| Component | Version | License | Source |
|---|---|---|---|
| Inter (The Inter Project Authors, Rasmus Andersson) | 4.x (Google Fonts v20) | SIL Open Font License 1.1 | https://github.com/rsms/inter, https://www.npmjs.com/package/@fontsource-variable/inter |

## Reader view: Mozilla Readability.js (PG-006)

Vendored in `ui/src/vendor/readability/` and bundled into the reader page (`veyra://reader`) as a lazy chunk; it
runs only inside that page, on an inert copy of the article (never in a web page). Taken from the npm package
`@mozilla/readability` 0.6.0 (`https://registry.npmjs.org/@mozilla/readability/-/readability-0.6.0.tgz`, SHA-256
`6d3c3cc50dad51b543925deadc66d5b58cd2262d1d585f2ae0a44975627ad919`). `Readability.js` is unmodified (SHA-256 of the
original `34dcab3d0832d0019f02990eed6b6124e029e8c32b9f0c6f2550544ff8dff174`) except for one appended line,
`export default Readability;`, so it loads as an ES module. The licence text is next to it (`LICENSE.md`, SHA-256
`a5b1e8181751ce05b85b7bfaa832b785e87086250a5148e679d17ca9bdcfa958`); `Readability.d.ts` is Veyra's own type stub.

| Component | Version | License | Source |
|---|---|---|---|
| Readability.js (Mozilla Foundation, Arc90 Inc) | 0.6.0 | Apache-2.0 | https://github.com/mozilla/readability |

## Translation: bergamot-translator and Firefox Translations models (TRN-002, TRN-009)

The on-device translation engine. The JavaScript glue ships in the UI bundle (`ui/public/translate-engine/`); the
WebAssembly engine and the language files are not bundled: they are downloaded on demand from Veyra's update feed
(`<feed>/translation/`, `docs/NETWORK_ENDPOINTS.md` R7), where `tools/release/publish_translation_models.ps1` copies
Mozilla's files unmodified, and every file is pinned by size and SHA-256 in
`app/features/translate/core/model_catalog_entries.inc`.

| Component | Version | License | Source |
|---|---|---|---|
| bergamot-translator (WebAssembly engine `bergamot-translator-v0.6.0.wasm` + glue `bergamot-translator.js`, built by Mozilla from `mozilla/translations`) | 0.6.0 (Firefox translations-wasm record 3.0) | MPL-2.0 | Mozilla Remote Settings `translations-wasm`; https://github.com/mozilla/translations |
| Firefox Translations models, Arabic -> English and English -> Arabic (model, lexical shortlist, SentencePiece vocabulary) | 2.2 (base-memory) | MPL-2.0 | Mozilla Remote Settings `translations-models`; https://github.com/mozilla/translations |

MPL-2.0 is file-level copyleft: the files are distributed unmodified, and their source is at the addresses above.

## VPN engine: BoringTun, smoltcp and their Rust dependencies

Linked statically into the VPN engine `veyra-vpn` (Windows `veyra-vpn.exe` next to `veyra.exe`; macOS
`Veyra.app/Contents/MacOS/veyra-vpn`), built from `app/vpn_engine/` (docs/bridge/vpn_engine.md). Versions are pinned
by `app/vpn_engine/Cargo.lock`; sources are the crates.io packages of these versions, unmodified. Some crates apply
only to one platform (windows-sys on Windows, libc/nix on macOS) or only to the build (cc, proc-macro2, quote, syn,
serde_derive and other *-derive / *-macros crates, rustc_version, semver, shlex, find-msvc-tools, version_check).

| Crate | Version | License | Notes |
|---|---|---|---|
| boringtun (Cloudflare's WireGuard implementation, https://github.com/cloudflare/boringtun) | 0.7.1 | BSD-3-Clause | Copyright (c) 2019 Cloudflare, Inc. WireGuard is a registered trademark of Jason A. Donenfeld. |
| smoltcp (https://github.com/smoltcp-rs/smoltcp), managed | 0.14.0, 0.8.0 | 0BSD | Userspace TCP/IP stack. Copyright (C) smoltcp contributors. |
| ring (https://github.com/briansmith/ring) | 0.17.14 | Apache-2.0 AND ISC | ChaCha20-Poly1305 for WireGuard data packets; includes code derived from BoringSSL and OpenSSL under ISC-style terms (the crate's LICENSE, LICENSE-BoringSSL, LICENSE-other-bits). |
| untrusted | 0.9.0 | ISC | Copyright 2015-2016 Brian Smith. |
| x25519-dalek, curve25519-dalek | 2.0.1, 4.1.3 | BSD-3-Clause | Copyright (c) 2016-2021 isis agora lovecruft, Henry de Valence; (c) 2019-2021 DebugSteven. |
| subtle | 2.6.1 | BSD-3-Clause | Copyright (c) 2016-2024 Isis Agora Lovecruft, Henry de Valence. |
| ip_network, ip_network_table | 0.4.1, 0.2.0 | BSD-2-Clause | Copyright (c) 2017, 2018 Jakub Onderka. |
| ip_network_table-deps-treebitmap | 0.5.0 | MIT | |
| fiat-crypto | 0.2.9 | MIT OR Apache-2.0 OR BSD-1-Clause | |
| tokio, tokio-macros, mio, bytes | 1.54.2, 2.7.2, 1.2.6, 1.12.2 | MIT | |
| tracing, tracing-core, tracing-attributes | 0.1.44, 0.1.37, 0.1.32 | MIT | |
| generic-array, cfg_aliases, nix, redox_syscall, zmij | 0.14.7, 0.2.2, 0.31.4, 0.5.18, 1.0.23 | MIT | |
| chacha20, chacha20poly1305, poly1305, pin-project-lite, portable-atomic, zeroize, zeroize_derive | 0.9.1, 0.10.1, 0.8.0, 0.2.19, 1.15.0, 1.9.2, 1.5.0 | Apache-2.0 OR MIT | |
| byteorder, memchr | 1.5.1, 2.8.4 | Unlicense OR MIT | |
| unicode-ident | 1.0.27 | (MIT OR Apache-2.0) AND Unicode-3.0 | Build only. |
| wasi | 0.11.1 | Apache-2.0 WITH LLVM-exception OR Apache-2.0 OR MIT | Not used on Windows/macOS (lock file entry). |
| aead, base64, bitflags (1.3.2, 2.13.2), blake2, block-buffer, cc, cfg-if, cipher, cpufeatures, crypto-common, curve25519-dalek-derive, defmt, defmt-macros, defmt-parser, digest, find-msvc-tools, getrandom, hash32, heapless, hex, hmac, inout, itoa, libc, lock_api, opaque-debug, parking_lot, parking_lot_core, proc-macro2, quote, rand_core, rustc_version, scopeguard, semver, serde, serde_core, serde_derive, serde_json, shlex, smallvec, socket2, stable_deref_trait, syn (2, 3), thiserror, thiserror-impl, typenum, universal-hash, version_check, windows-link, windows-sys (0.52, 0.61), windows-targets and windows_* 0.52.6 | as in `Cargo.lock` | MIT OR Apache-2.0 | |
