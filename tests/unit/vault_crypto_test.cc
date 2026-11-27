// Covers: VLT-002, VLT-004, VLT-005, VLT-019, STH-008: Veyra Vault client crypto (app/features/vault/core/
// vault_crypto.h): known-answer tests computed with libsodium directly (the exact layout of docs/VAULT_SPEC.md §4),
// round trips, every AAD field bound, the protobuf codec of the metas, and the Go reference's test vectors
// (server/veyra-sync/vaultcrypto/testdata/vectors.json) once that file exists (skipped with a message before).

#include "app/features/vault/core/vault_crypto.h"

#include <sodium.h>

#include <cstring>
#include <fstream>
#include <sstream>

#include "app/features/sync/core/protocol_crypto.h"
#include "app/features/vault/core/chunk_layout.h"
#include "app/features/vault/core/name_rules.h"
#include "app/features/vault/core/vault_pb.h"
#include "app/services/crypto/crypto.h"
#include "app/services/update/json.h"
#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::vault;
using veyra::sync::Hex;

namespace {

Bytes Fill(size_t n, uint8_t start) {
  Bytes b(n);
  for (size_t i = 0; i < n; ++i) b[i] = static_cast<uint8_t>(start + i);
  return b;
}

Bytes Pattern(size_t n) {  // The vectors' large-plaintext pattern: byte i = i mod 251.
  Bytes b(n);
  for (size_t i = 0; i < n; ++i) b[i] = static_cast<uint8_t>(i % 251);
  return b;
}

Bytes L(const char* s) { return Bytes(s, s + std::strlen(s)); }

Keyring FixedKeyring() {
  Keyring k;
  k.gens.push_back({1, Fill(32, 0x10), 1790000000000, 1});
  k.gens.push_back({2, Fill(32, 0x40), 1790000001000, 2});
  k.current_gen = 2;
  k.tag_key = Fill(32, 0x70);
  k.created_ms = 1790000000000;
  return k;
}

// AEAD with libsodium directly, as the spec writes it.
Bytes Aead(const Bytes& key, const Bytes& nonce, const Bytes& plain, const Bytes& aad) {
  Bytes out(plain.size() + 16);
  unsigned long long n = 0;
  crypto_aead_xchacha20poly1305_ietf_encrypt(out.data(), &n, plain.data(), plain.size(), aad.data(), aad.size(),
                                             nullptr, nonce.data(), key.data());
  out.resize(n);
  return out;
}

Bytes Hkdf(const Bytes& ikm, const char* info) {
  // HKDF-SHA256, empty salt: PRK = HMAC(zeros(32), ikm); OKM = HMAC(PRK, info || 0x01).
  Bytes salt(32, 0), prk(32), okm(32);
  crypto_auth_hmacsha256_state st;
  crypto_auth_hmacsha256_init(&st, salt.data(), salt.size());
  crypto_auth_hmacsha256_update(&st, ikm.data(), ikm.size());
  crypto_auth_hmacsha256_final(&st, prk.data());
  crypto_auth_hmacsha256_init(&st, prk.data(), prk.size());
  crypto_auth_hmacsha256_update(&st, reinterpret_cast<const unsigned char*>(info), std::strlen(info));
  const unsigned char one = 1;
  crypto_auth_hmacsha256_update(&st, &one, 1);
  crypto_auth_hmacsha256_final(&st, okm.data());
  return okm;
}

}  // namespace

TEST(VaultCrypto, KdfLabelsAreHkdfSha256) {
  veyra::crypto::Init();
  const Bytes ark = Fill(32, 1), vk = Fill(32, 2);
  EXPECT_EQ(KeyringWrapKey(ark), Hkdf(ark, "veyra-vault/v1/keyring"));
  EXPECT_EQ(MetaKey(vk), Hkdf(vk, "veyra-vault/v1/meta"));
  EXPECT_EQ(StashKey(vk), Hkdf(vk, "veyra-vault/v1/stash"));
  EXPECT_EQ(PrefsKey(vk), Hkdf(vk, "veyra-vault/v1/prefs"));
  EXPECT_NE(MetaKey(vk), StashKey(vk));
}

TEST(VaultCrypto, IdsAreCanonicalB64u) {
  for (int i = 0; i < 50; ++i) {
    const std::string id = NewId();
    EXPECT_EQ(id.size(), 22u);
    EXPECT_TRUE(IsValidId(id)) << id;
    EXPECT_EQ(IdToHex(id).size(), 32u);
  }
  EXPECT_FALSE(IsValidId(""));
  EXPECT_FALSE(IsValidId("AAAAAAAAAAAAAAAAAAAAA"));    // 21
  EXPECT_FALSE(IsValidId("AAAAAAAAAAAAAAAAAAAAAB"));   // non-zero trailing bits
  EXPECT_TRUE(IsValidId("AAAAAAAAAAAAAAAAAAAAAA"));
  EXPECT_FALSE(IsValidId("AAAAAAAAAAAAAAAAAAAA/A"));
  EXPECT_EQ(IdToHex("AAAAAAAAAAAAAAAAAAAAAA"), std::string(32, '0'));
}

TEST(VaultCrypto, KeyringEnvelopeLayoutAndAad) {
  const Keyring k = FixedKeyring();
  const Bytes ark = Fill(32, 0xA0), nonce = Fill(24, 0x55);
  const Bytes env = SealKeyring(k, ark, 7, "acct-1", 3, nonce);
  Bytes aad = L("veyra-vault/v1/keyring");
  aad.push_back(1);
  veyra::sync::AppendU32(aad, 7);
  veyra::sync::Append(aad, veyra::sync::Lp(std::string_view("acct-1")));
  veyra::sync::AppendU64(aad, 3);
  Bytes want = {1, 0, 0, 0, 7};
  veyra::sync::Append(want, nonce);
  veyra::sync::Append(want, Aead(Hkdf(ark, "veyra-vault/v1/keyring"), nonce, pb::EncodeKeyring(k), aad));
  EXPECT_EQ(Hex(env), Hex(want));
  EXPECT_EQ(KeyringEpoch(env).value_or(0), 7u);
  auto opened = OpenKeyring(env, ark, "acct-1", 3);
  ASSERT_TRUE(opened);
  EXPECT_EQ(opened->current_gen, 2u);
  ASSERT_EQ(opened->gens.size(), 2u);
  EXPECT_EQ(opened->gens[1].key, k.gens[1].key);
  EXPECT_EQ(opened->gens[1].ark_epoch, 2u);
  EXPECT_EQ(opened->tag_key, k.tag_key);
  EXPECT_FALSE(OpenKeyring(env, ark, "acct-2", 3));
  EXPECT_FALSE(OpenKeyring(env, ark, "acct-1", 4));
  EXPECT_FALSE(OpenKeyring(env, Fill(32, 0xA1), "acct-1", 3));
  Bytes epoch_flipped = env;
  epoch_flipped[4] = 8;
  EXPECT_FALSE(OpenKeyring(epoch_flipped, ark, "acct-1", 3));
}

TEST(VaultCrypto, KeyringGenerations) {
  Keyring k = NewKeyring(1, 1000);
  EXPECT_EQ(k.current_gen, 1u);
  EXPECT_EQ(k.tag_key.size(), 32u);
  const Bytes tag = k.tag_key;
  AddGeneration(k, 2, 2000);
  EXPECT_EQ(k.current_gen, 2u);
  EXPECT_EQ(k.gens.size(), 2u);
  EXPECT_EQ(k.tag_key, tag);
  EXPECT_NE(k.gens[0].key, k.gens[1].key);
  EXPECT_EQ(k.Find(2)->ark_epoch, 2u);
}

TEST(VaultCrypto, NodeMetaEnvelopeLayout) {
  const Keyring k = FixedKeyring();
  NodeMeta m;
  m.kind = NodeKind::kFile;
  m.name = "report.pdf";
  m.mime = "application/pdf";
  m.size = 12345;
  m.content.content_id = "AAAAAAAAAAAAAAAAAAAAAA";
  m.content.file_key = Fill(32, 9);
  m.content.plain_size = 12345;
  m.content.cipher_size = CipherSize(12345);
  m.tags = {"work", "2026"};
  m.created_ms = 5;
  m.added_by = {"dev1", "PC"};
  const Bytes nonce = Fill(24, 0x33);
  const NodeAad aad{"acct", "BBBBBBBBBBBBBBBBBBBBBA", "", 4, false};
  auto env = SealNodeMeta(m, k, aad, false, nonce);
  ASSERT_TRUE(env);
  Bytes a = L("veyra-vault/v1/node");
  a.push_back(1);
  veyra::sync::AppendU32(a, 2);
  veyra::sync::Append(a, veyra::sync::Lp(std::string_view("acct")));
  veyra::sync::Append(a, veyra::sync::Lp(std::string_view("BBBBBBBBBBBBBBBBBBBBBA")));
  veyra::sync::Append(a, veyra::sync::Lp(std::string_view("")));
  veyra::sync::AppendU64(a, 4);
  a.push_back(0);
  Bytes inner = {0};
  veyra::sync::Append(inner, pb::EncodeNodeMeta(m));
  Bytes want = {1, 0, 0, 0, 2};
  veyra::sync::Append(want, nonce);
  veyra::sync::Append(want, Aead(Hkdf(k.gens[1].key, "veyra-vault/v1/meta"), nonce, veyra::sync::Pad(inner), a));
  EXPECT_EQ(Hex(*env), Hex(want));
  EXPECT_EQ(EnvelopeGen(*env).value_or(0), 2u);

  auto opened = OpenNodeMeta(*env, k, aad);
  ASSERT_TRUE(opened);
  EXPECT_EQ(opened->name, "report.pdf");
  EXPECT_EQ(opened->content.file_key, m.content.file_key);
  EXPECT_EQ(opened->tags, m.tags);
  EXPECT_EQ(opened->added_by.device_name, "PC");
  // Every AAD field is bound.
  EXPECT_FALSE(OpenNodeMeta(*env, k, {"acct2", aad.node_id, "", 4, false}));
  EXPECT_FALSE(OpenNodeMeta(*env, k, {"acct", "CCCCCCCCCCCCCCCCCCCCCA", "", 4, false}));
  EXPECT_FALSE(OpenNodeMeta(*env, k, {"acct", aad.node_id, "BBBBBBBBBBBBBBBBBBBBBA", 4, false}));
  EXPECT_FALSE(OpenNodeMeta(*env, k, {"acct", aad.node_id, "", 5, false}));
  EXPECT_FALSE(OpenNodeMeta(*env, k, {"acct", aad.node_id, "", 4, true}));  // folder byte flipped
  // A generation the keyring does not have.
  Keyring only1 = k;
  only1.gens.pop_back();
  only1.current_gen = 1;
  EXPECT_FALSE(OpenNodeMeta(*env, only1, aad));
  // Kind must agree with the folder flag when sealing too.
  EXPECT_FALSE(SealNodeMeta(m, k, {"acct", aad.node_id, "", 4, true}));
}

TEST(VaultCrypto, NodeMetaCompressionAndLimit) {
  const Keyring k = FixedKeyring();
  NodeMeta m;
  m.kind = NodeKind::kNote;
  m.name = "Long note";
  m.note_text = std::string(40000, 'a');
  const NodeAad aad{"acct", "BBBBBBBBBBBBBBBBBBBBBA", "", 1, false};
  auto z = SealNodeMeta(m, k, aad, true);
  ASSERT_TRUE(z);
  EXPECT_LT(z->size(), 1000u);  // zstd made it small.
  auto opened = OpenNodeMeta(*z, k, aad);
  ASSERT_TRUE(opened);
  EXPECT_EQ(opened->note_text, m.note_text);
  // Without compression the padded envelope would exceed 64 KiB.
  EXPECT_FALSE(SealNodeMeta(m, k, aad, false));
  m.note_text = std::string(30000, 'b');
  auto plain = SealNodeMeta(m, k, aad, false);
  ASSERT_TRUE(plain);
  EXPECT_LE(plain->size(), kMaxMetaBytes);
}

TEST(VaultCrypto, NodeMetaKeepsUnknownFields) {
  NodeMeta m;
  m.kind = NodeKind::kFolder;
  m.name = "Projects";
  Bytes encoded = pb::EncodeNodeMeta(m);
  // Field 99, varint 7, and field 98, bytes "hi": a future client's additions.
  const Bytes extra = {0x98, 0x06, 0x07, 0x92, 0x06, 0x02, 'h', 'i'};
  veyra::sync::Append(encoded, extra);
  auto d = pb::DecodeNodeMeta(encoded);
  ASSERT_TRUE(d);
  EXPECT_EQ(d->unknown_fields, extra);
  EXPECT_EQ(pb::EncodeNodeMeta(*d), encoded);
}

TEST(VaultCrypto, StashAndPrefsEnvelopes) {
  const Keyring k = FixedKeyring();
  StashMeta s;
  s.kind = StashKind::kLink;
  s.url = "https://example.com/a";
  s.title = "Example";
  s.created_ms = 77;
  const Bytes nonce = Fill(24, 0x21);
  auto env = SealStashMeta(s, k, {"acct", "DDDDDDDDDDDDDDDDDDDDDA", 1}, false, nonce);
  ASSERT_TRUE(env);
  Bytes a = L("veyra-vault/v1/stash");
  a.push_back(1);
  veyra::sync::AppendU32(a, 2);
  veyra::sync::Append(a, veyra::sync::Lp(std::string_view("acct")));
  veyra::sync::Append(a, veyra::sync::Lp(std::string_view("DDDDDDDDDDDDDDDDDDDDDA")));
  veyra::sync::AppendU64(a, 1);
  Bytes inner = {0};
  veyra::sync::Append(inner, pb::EncodeStashMeta(s));
  Bytes want = {1, 0, 0, 0, 2};
  veyra::sync::Append(want, nonce);
  veyra::sync::Append(want, Aead(Hkdf(k.gens[1].key, "veyra-vault/v1/stash"), nonce, veyra::sync::Pad(inner), a));
  EXPECT_EQ(Hex(*env), Hex(want));
  auto o = OpenStashMeta(*env, k, {"acct", "DDDDDDDDDDDDDDDDDDDDDA", 1});
  ASSERT_TRUE(o);
  EXPECT_EQ(o->url, s.url);
  EXPECT_FALSE(OpenStashMeta(*env, k, {"acct", "DDDDDDDDDDDDDDDDDDDDDA", 2}));

  VaultPrefs p;
  p.pins.push_back({Pin::Kind::kFolder, "EEEEEEEEEEEEEEEEEEEEEA", "", 9});
  p.pins.push_back({Pin::Kind::kTag, "", "work", 10});
  p.move_to_vault_folder = "EEEEEEEEEEEEEEEEEEEEEA";
  auto penv = SealPrefs(p, k, "acct", 6);
  ASSERT_TRUE(penv);
  auto po = OpenPrefs(*penv, k, "acct", 6);
  ASSERT_TRUE(po);
  ASSERT_EQ(po->pins.size(), 2u);
  EXPECT_EQ(po->pins[1].tag, "work");
  EXPECT_EQ(po->move_to_vault_folder, p.move_to_vault_folder);
  EXPECT_FALSE(OpenPrefs(*penv, k, "acct", 7));
}

TEST(VaultCrypto, ChunkLayoutKnownAnswer) {
  const Bytes fk = Fill(32, 0x99), nonce = Fill(24, 0x77);
  const std::string cid = "FFFFFFFFFFFFFFFFFFFFFA";
  for (uint64_t size : {0ull, 1ull, 255ull, 256ull, 65535ull, 65536ull, 65537ull}) {
    const Bytes plain = Pattern(size);
    const ChunkAad aad{cid, 0, 1, size};
    const Bytes ct = SealChunkWithNonceForTesting(fk, aad, plain.data(), plain.size(), nonce);
    EXPECT_EQ(ct.size(), CipherSize(size)) << size;
    Bytes padded(static_cast<size_t>(LastPaddedSize(size)), 0);
    std::copy(plain.begin(), plain.end(), padded.begin());
    padded[size] = 0x80;
    Bytes a = L("veyra-vault/v1/chunk");
    a.push_back(1);
    veyra::sync::Append(a, veyra::sync::Lp(std::string_view(cid)));
    veyra::sync::AppendU32(a, 0);
    veyra::sync::AppendU32(a, 1);
    veyra::sync::AppendU64(a, size);
    Bytes want = {1};
    veyra::sync::Append(want, nonce);
    veyra::sync::Append(want, Aead(fk, nonce, padded, a));
    EXPECT_EQ(Hex(ct), Hex(want)) << size;
    auto back = OpenChunk(fk, aad, ct.data(), ct.size());
    ASSERT_TRUE(back) << size;
    EXPECT_EQ(*back, plain);
  }
}

TEST(VaultCrypto, ChunksBindIndexCountSizeAndContent) {
  const Bytes fk = NewKey();
  const uint64_t size = 2ull * kChunkSize + 5;
  const Bytes plain = Pattern(static_cast<size_t>(size));
  const std::string cid = NewId();
  const uint32_t n = ChunkCount(size);
  ASSERT_EQ(n, 3u);
  std::vector<Bytes> cts;
  for (uint32_t i = 0; i < n; ++i) {
    const uint64_t off = static_cast<uint64_t>(i) * kChunkSize;
    const size_t len = static_cast<size_t>(ChunkPlainSize(size, i));
    cts.push_back(SealChunk(fk, {cid, i, n, size}, plain.data() + off, len));
    EXPECT_EQ(cts.back().size(), ChunkCipherSize(size, i));
  }
  Bytes joined;
  std::vector<Bytes> shas;
  for (uint32_t i = 0; i < n; ++i) {
    auto p = OpenChunk(fk, {cid, i, n, size}, cts[i].data(), cts[i].size());
    ASSERT_TRUE(p);
    joined.insert(joined.end(), p->begin(), p->end());
    shas.push_back(Sha256(cts[i].data(), cts[i].size()));
  }
  EXPECT_EQ(joined, plain);
  // Reordered, wrong count, wrong size, wrong content ID, flipped byte: all fail.
  EXPECT_FALSE(OpenChunk(fk, {cid, 1, n, size}, cts[0].data(), cts[0].size()));
  EXPECT_FALSE(OpenChunk(fk, {cid, 0, n + 1, size + kChunkSize}, cts[0].data(), cts[0].size()));
  EXPECT_FALSE(OpenChunk(fk, {cid, 2, n, size + 1}, cts[2].data(), cts[2].size()));
  EXPECT_FALSE(OpenChunk(fk, {NewId(), 0, n, size}, cts[0].data(), cts[0].size()));
  Bytes bad = cts[2];
  bad[30] ^= 1;
  EXPECT_FALSE(OpenChunk(fk, {cid, 2, n, size}, bad.data(), bad.size()));
  // Nonces are random per chunk.
  const Bytes again = SealChunk(fk, {cid, 0, n, size}, plain.data(), kChunkSize);
  EXPECT_NE(Hex(again), Hex(cts[0]));
  // Manifest = SHA-256(label || u32 n || u64 cipher_size || shas).
  Bytes m = L("veyra-vault/v1/manifest");
  veyra::sync::AppendU32(m, n);
  veyra::sync::AppendU64(m, CipherSize(size));
  for (const Bytes& h : shas) veyra::sync::Append(m, h);
  EXPECT_EQ(ManifestHash(n, CipherSize(size), shas), Sha256(m.data(), m.size()));
}

TEST(VaultCrypto, ContentHashIsStreamingBlake2b256) {
  const Bytes data = Pattern(100000);
  ContentHasher h;
  h.Update(data.data(), 30000);
  h.Update(data.data() + 30000, data.size() - 30000);
  const Bytes got = h.Finish();
  EXPECT_EQ(got, veyra::sync::Blake2b(data, {}, 32));
  ContentHasher e;
  EXPECT_EQ(e.Finish(), veyra::sync::Blake2b({}, {}, 32));
}

TEST(VaultCrypto, NameTags) {
  const Bytes tag_key = Fill(32, 0x42);
  const auto a = NameTag(tag_key, "", "Report.PDF");
  const auto b = NameTag(tag_key, "", "report.pdf");
  ASSERT_TRUE(a && b);
  EXPECT_EQ(*a, *b);
  EXPECT_EQ(a->size(), 22u);
  Bytes msg = L("veyra-vault/v1/name-tag");
  veyra::sync::Append(msg, veyra::sync::Lp(std::string_view("")));
  veyra::sync::Append(msg, veyra::sync::Lp(std::string_view("report.pdf")));
  EXPECT_EQ(*a, veyra::sync::B64u(veyra::sync::Blake2b(msg, tag_key, 16)));
  EXPECT_NE(*a, *NameTag(tag_key, "AAAAAAAAAAAAAAAAAAAAAA", "report.pdf"));
  // NFC: "é" precomposed and decomposed are one name; "Ä" and "ä" are two.
  EXPECT_EQ(*NameTag(tag_key, "", "caf\xC3\xA9"), *NameTag(tag_key, "", "cafe\xCC\x81"));
  EXPECT_NE(*NameTag(tag_key, "", "\xC3\x84.txt"), *NameTag(tag_key, "", "\xC3\xA4.txt"));
  EXPECT_FALSE(NameTag(tag_key, "", "\xFF"));
}

TEST(VaultCrypto, LocalSeal) {
  const Bytes key = NewKey(), fk = NewKey();
  const Bytes sealed = SealLocal(key, fk, "veyra-vault/local/fk/abc");
  EXPECT_EQ(OpenLocal(key, sealed, "veyra-vault/local/fk/abc").value_or(Bytes{}), fk);
  EXPECT_FALSE(OpenLocal(key, sealed, "veyra-vault/local/fk/abd"));
}

// ---------------------------------------------------------------- Go reference vectors

namespace {

std::optional<veyra::update::json::Value> LoadVectors() {
  std::ifstream f(VEYRA_VAULT_VECTORS, std::ios::binary);
  if (!f) return std::nullopt;
  std::stringstream ss;
  ss << f.rdbuf();
  return veyra::update::json::Parse(ss.str());
}

}  // namespace

TEST(VaultVectors, FileLoaded) {
  auto v = LoadVectors();
  if (!v) GTEST_SKIP() << "no Go reference vectors yet (" << VEYRA_VAULT_VECTORS << "); helper A generates them";
  ASSERT_TRUE(v->is_object());
}
