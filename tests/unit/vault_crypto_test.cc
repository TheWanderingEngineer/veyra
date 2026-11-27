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
#include <map>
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
  m.note_text = std::string(70000, 'a');
  const NodeAad aad{"acct", "BBBBBBBBBBBBBBBBBBBBBA", "", 1, false};
  auto z = SealNodeMeta(m, k, aad, true);
  ASSERT_TRUE(z);
  EXPECT_LT(z->size(), 1000u);  // zstd made it small.
  auto opened = OpenNodeMeta(*z, k, aad);
  ASSERT_TRUE(opened);
  EXPECT_EQ(opened->note_text, m.note_text);
  // Without compression the padded envelope would exceed 64 KiB.
  EXPECT_FALSE(SealNodeMeta(m, k, aad, false));
  m.note_text = std::string(60000, 'b');  // padded to 64 KiB: still fits (65,581-byte envelope)
  auto plain = SealNodeMeta(m, k, aad, false);
  ASSERT_TRUE(plain);
  EXPECT_LE(plain->size(), kMaxMetaEnvelope);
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

// vectors.json is a flat object of strings; chunk ciphertexts exceed the update JSON parser's 64 KiB string cap,
// so the test reads it with this minimal scanner (no nesting, \" and \\ escapes only).
const std::map<std::string, std::string>& V() {
  static const std::map<std::string, std::string> v = [] {
    std::map<std::string, std::string> out;
    std::ifstream f(VEYRA_VAULT_VECTORS, std::ios::binary);
    if (!f) return out;
    std::stringstream ss;
    ss << f.rdbuf();
    const std::string s = ss.str();
    auto read_string = [&s](size_t* i) {
      std::string r;
      ++*i;  // opening quote
      while (*i < s.size() && s[*i] != '"') {
        if (s[*i] == '\\' && *i + 1 < s.size()) ++*i;
        r += s[(*i)++];
      }
      ++*i;
      return r;
    };
    size_t i = s.find('{');
    while (i != std::string::npos && i < s.size()) {
      i = s.find('"', i);
      if (i == std::string::npos) break;
      const std::string key = read_string(&i);
      i = s.find(':', i);
      if (i == std::string::npos) break;
      i = s.find('"', i);
      if (i == std::string::npos) break;
      out[key] = read_string(&i);
    }
    return out;
  }();
  return v;
}

std::string S(const std::string& key) {
  auto it = V().find(key);
  EXPECT_NE(it, V().end()) << key;
  return it == V().end() ? std::string() : it->second;
}

Bytes H(const std::string& key) {
  const std::string hex = S(key);
  Bytes out;
  for (size_t i = 0; i + 1 < hex.size(); i += 2) {
    out.push_back(static_cast<uint8_t>(std::stoi(hex.substr(i, 2), nullptr, 16)));
  }
  return out;
}

uint64_t N(const std::string& key) { return std::stoull(S(key)); }

std::string Text(const std::string& key) {
  const Bytes b = H(key);
  return std::string(b.begin(), b.end());
}

Keyring VectorKeyring() {
  Keyring k;
  k.gens.push_back({1, H("vk_g1"), 0, 1});
  k.current_gen = 1;
  k.tag_key = H("tag_key");
  return k;
}

bool HaveVectors() { return V().size() > 100; }

#define NEED_VECTORS() \
  if (!HaveVectors()) GTEST_SKIP() << "no Go reference vectors (" << VEYRA_VAULT_VECTORS << ")"

}  // namespace

TEST(VaultVectors, FileLoaded) {
  NEED_VECTORS();
  EXPECT_EQ(S("account_id"), "CCCCCCCCCCCCCCCCCCCCCA");
}

TEST(VaultVectors, Kdf) {
  NEED_VECTORS();
  EXPECT_EQ(Hex(KeyringWrapKey(H("ark_e1"))), S("keyring_wrap_key_e1"));
  EXPECT_EQ(Hex(KeyringWrapKey(H("ark_e2"))), S("keyring_wrap_key_e2"));
  EXPECT_EQ(Hex(MetaKey(H("vk_g1"))), S("meta_key_g1"));
  EXPECT_EQ(Hex(StashKey(H("vk_g1"))), S("stash_key_g1"));
  EXPECT_EQ(Hex(PrefsKey(H("vk_g1"))), S("prefs_key_g1"));
}

TEST(VaultVectors, Keyring) {
  NEED_VECTORS();
  const std::string acct = S("account_id");
  struct Case {
    const char* env;
    const char* proto;
    const char* aad;
    const char* ark;
    const char* other_ark;
    uint32_t epoch;
    uint64_t version;
  } cases[] = {{"keyring_e1_v1", "keyring_g1_proto", "keyring_e1_v1_aad", "ark_e1", "ark_e2", 1, 1},
               {"keyring_e2_v7", "keyring_g2_proto", "keyring_e2_v7_aad", "ark_e2", "ark_e1", 2, 7}};
  for (const Case& c : cases) {
    EXPECT_EQ(Hex(KeyringAad(c.epoch, acct, c.version)), S(c.aad)) << c.env;
    auto k = OpenKeyring(H(c.env), H(c.ark), acct, c.version);
    ASSERT_TRUE(k) << c.env;
    EXPECT_EQ(Hex(pb::EncodeKeyring(*k)), S(c.proto)) << c.env;  // our codec writes Go's bytes
    EXPECT_EQ(KeyringEpoch(H(c.env)).value_or(0), c.epoch);
    EXPECT_EQ(Hex(SealKeyring(*k, H(c.ark), c.epoch, acct, c.version, H("keyring_nonce"))), S(c.env)) << c.env;
    EXPECT_FALSE(OpenKeyring(H(c.env), H(c.other_ark), acct, c.version));
    EXPECT_FALSE(OpenKeyring(H(c.env), H(c.ark), acct, c.version + 1));
    EXPECT_FALSE(OpenKeyring(H(c.env), H(c.ark), acct, c.version - 1));
    EXPECT_FALSE(OpenKeyring(H(c.env), H(c.ark), S("keyring_wrong_account_id"), c.version));
  }
  auto k2 = OpenKeyring(H("keyring_e2_v7"), H("ark_e2"), acct, 7);
  ASSERT_TRUE(k2);
  EXPECT_EQ(k2->current_gen, 2u);
  ASSERT_EQ(k2->gens.size(), 2u);
  EXPECT_EQ(Hex(k2->Find(1)->key), S("vk_g1"));
  EXPECT_EQ(Hex(k2->Find(2)->key), S("vk_g2"));
  EXPECT_EQ(k2->Find(2)->ark_epoch, 2u);
  EXPECT_EQ(Hex(k2->tag_key), S("tag_key"));
}

TEST(VaultVectors, NodeMetas) {
  NEED_VECTORS();
  const std::string acct = S("account_id");
  const Keyring k = VectorKeyring();
  for (const std::string c : {"folder", "file", "note", "link"}) {
    const std::string p = "node_meta_" + c;
    const std::string node_id = S(p + "_node_id"), parent = S(p + "_parent_id");
    const bool folder = S(p + "_folder") == "1";
    const NodeAad aad{acct, node_id, parent, N(p + "_version"), folder};
    EXPECT_EQ(Hex(NodeMetaAad(1, aad)), S(p + "_aad")) << c;
    auto m = OpenNodeMeta(H(p), k, aad);
    ASSERT_TRUE(m) << c;
    EXPECT_EQ(Hex(pb::EncodeNodeMeta(*m)), S(p + "_proto")) << c;
    EXPECT_EQ(H(p).size(), 1 + 4 + 24 + N(p + "_padded_size") + 16) << c;
    auto resealed = SealNodeMeta(*m, k, aad, false, H(p + "_nonce"));
    ASSERT_TRUE(resealed) << c;
    EXPECT_EQ(Hex(*resealed), S(p)) << c;
    EXPECT_EQ(m->kind == NodeKind::kFolder, folder) << c;
    EXPECT_TRUE(NameProblem(m->name).empty()) << c;
    EXPECT_FALSE(OpenNodeMeta(H(p), k, {acct, node_id, parent, N(p + "_version"), !folder})) << c;
    EXPECT_FALSE(OpenNodeMeta(H(p), k, {acct, node_id, parent, N(p + "_version") + 1, folder})) << c;
  }
  auto file = OpenNodeMeta(H("node_meta_file"), k,
                           {acct, S("node_meta_file_node_id"), S("node_meta_file_parent_id"),
                            N("node_meta_file_version"), false});
  ASSERT_TRUE(file);
  EXPECT_EQ(file->kind, NodeKind::kFile);
  EXPECT_FALSE(file->content.empty());
  EXPECT_EQ(file->content.file_key.size(), 32u);
  auto note = OpenNodeMeta(H("node_meta_note"), k,
                           {acct, S("node_meta_note_node_id"), S("node_meta_note_parent_id"),
                            N("node_meta_note_version"), false});
  ASSERT_TRUE(note);
  EXPECT_GE(H("node_meta_note_proto").size(), 512u);
  EXPECT_FALSE(note->note_text.empty());
}

TEST(VaultVectors, StashAndPrefs) {
  NEED_VECTORS();
  const std::string acct = S("account_id");
  const Keyring k = VectorKeyring();
  for (const std::string c : {"text", "file"}) {
    const std::string p = "stash_meta_" + c;
    const std::string item_id = S(p + "_item_id");  // the AAD holds views: keep the string alive
    const StashAad aad{acct, item_id, N(p + "_version")};
    EXPECT_EQ(Hex(StashMetaAad(1, aad)), S(p + "_aad")) << c;
    auto m = OpenStashMeta(H(p), k, aad);
    ASSERT_TRUE(m) << c;
    EXPECT_EQ(Hex(pb::EncodeStashMeta(*m)), S(p + "_proto")) << c;
    auto resealed = SealStashMeta(*m, k, aad, false, H(p + "_nonce"));
    ASSERT_TRUE(resealed) << c;
    EXPECT_EQ(Hex(*resealed), S(p)) << c;
    EXPECT_FALSE(OpenStashMeta(H(p), k, {acct, S(p + "_item_id"), N(p + "_version") + 1})) << c;
  }
  auto text = OpenStashMeta(H("stash_meta_text"), k, {acct, S("stash_meta_text_item_id"), 1});
  ASSERT_TRUE(text);
  EXPECT_EQ(text->text, "remember the milk");
  const uint64_t pv = N("prefs_version");
  EXPECT_EQ(Hex(PrefsAad(1, acct, pv)), S("prefs_aad"));
  auto prefs = OpenPrefs(H("prefs"), k, acct, pv);
  ASSERT_TRUE(prefs);
  EXPECT_EQ(Hex(pb::EncodePrefs(*prefs)), S("prefs_proto"));
  auto resealed = SealPrefs(*prefs, k, acct, pv, false, H("prefs_nonce"));
  ASSERT_TRUE(resealed);
  EXPECT_EQ(Hex(*resealed), S("prefs"));
  EXPECT_FALSE(OpenPrefs(H("prefs"), k, acct, pv + 1));
}

TEST(VaultVectors, Chunks) {
  NEED_VECTORS();
  const Bytes fk = H("chunk_file_key");
  const std::string cid = S("chunk_content_id");
  EXPECT_EQ(IdToHex(cid), S("chunk_content_id_hex"));
  const std::string sizes = S("chunk_sizes");
  std::vector<uint64_t> list;
  for (size_t i = 0; i < sizes.size();) {
    const size_t comma = sizes.find(',', i);
    list.push_back(std::stoull(sizes.substr(i, comma == std::string::npos ? std::string::npos : comma - i)));
    if (comma == std::string::npos) break;
    i = comma + 1;
  }
  ASSERT_EQ(list.size(), 11u);
  for (uint64_t size : list) {
    const std::string p = "chunk_" + std::to_string(size);
    EXPECT_EQ(ChunkCount(size), N(p + "_n")) << size;
    EXPECT_EQ(LastPlainSize(size), N(p + "_r")) << size;
    EXPECT_EQ(LastPaddedSize(size), N(p + "_p")) << size;
    EXPECT_EQ(CipherSize(size), N(p + "_cipher_size")) << size;
    const Bytes plain = Pattern(static_cast<size_t>(size));
    const uint32_t n = ChunkCount(size);
    std::vector<Bytes> shas;
    Bytes first, last;
    for (uint32_t i = 0; i < n; ++i) {
      Bytes nonce(24);
      for (uint32_t b = 0; b < 24; ++b) nonce[b] = static_cast<uint8_t>(0x40 + i + b);
      const uint64_t off = static_cast<uint64_t>(i) * kChunkSize;
      const Bytes ct = SealChunkWithNonceForTesting(fk, {cid, i, n, size}, plain.data() + off,
                                                    static_cast<size_t>(ChunkPlainSize(size, i)), nonce);
      auto back = OpenChunk(fk, {cid, i, n, size}, ct.data(), ct.size());
      ASSERT_TRUE(back) << size << " " << i;
      EXPECT_TRUE(std::equal(back->begin(), back->end(), plain.begin() + static_cast<std::ptrdiff_t>(off)));
      shas.push_back(Sha256(ct.data(), ct.size()));
      if (i == 0) first = ct;
      if (i + 1 == n) last = ct;
    }
    if (V().count(p + "_first")) EXPECT_EQ(Hex(first), S(p + "_first")) << size;
    if (V().count(p + "_first_sha256")) EXPECT_EQ(Hex(shas.front()), S(p + "_first_sha256")) << size;
    if (V().count(p + "_last")) EXPECT_EQ(Hex(last), S(p + "_last")) << size;
    if (V().count(p + "_last_sha256")) EXPECT_EQ(Hex(shas.back()), S(p + "_last_sha256")) << size;
    Bytes joined;
    for (const Bytes& h : shas) joined.insert(joined.end(), h.begin(), h.end());
    EXPECT_EQ(Hex(joined), S(p + "_sha256s")) << size;
    EXPECT_EQ(Hex(ManifestHash(n, CipherSize(size), shas)), S(p + "_manifest")) << size;
    ContentHasher h;
    h.Update(plain.data(), plain.size());
    EXPECT_EQ(Hex(h.Finish()), S(p + "_content_hash")) << size;
  }
}

TEST(VaultVectors, NameTagsAndFold) {
  NEED_VECTORS();
  const Bytes tag_key = H("tag_key");
  for (const std::string c : {"ascii_lower", "ascii_mixed", "in_parent", "lower_a_umlaut", "nfc_e", "nfd_e", "root",
                              "upper_a_umlaut"}) {
    const std::string p = "name_tag_" + c;
    const std::string name = Text(p + "_name");
    EXPECT_EQ(NameTag(tag_key, S(p + "_parent"), name).value_or(""), S(p)) << c;
    if (V().count("fold_" + c)) {
      const std::string folded = Fold(name).value_or("");
      EXPECT_EQ(Hex(Bytes(folded.begin(), folded.end())), S("fold_" + c)) << c;
    }
  }
  EXPECT_EQ(S("name_tag_ascii_mixed"), S("name_tag_ascii_lower"));
  EXPECT_EQ(S("name_tag_nfd_e"), S("name_tag_nfc_e"));
  EXPECT_NE(S("name_tag_upper_a_umlaut"), S("name_tag_lower_a_umlaut"));
  EXPECT_NE(S("name_tag_root"), S("name_tag_in_parent"));
}

TEST(VaultVectors, KeepBothAndConflictNames) {
  NEED_VECTORS();
  for (int i = 0; V().count("keep_both_" + std::to_string(i) + "_in"); ++i) {
    const std::string p = "keep_both_" + std::to_string(i);
    EXPECT_EQ(NumberedName(S(p + "_in"), 2), S(p + "_out")) << i;
  }
  // 2026-11-27 14:05 local time (UTC offset 0 here).
  EXPECT_EQ(ConflictName(S("conflict_name_in"), S("conflict_device"), 1795788300000, 0), S("conflict_name_out"));
}
