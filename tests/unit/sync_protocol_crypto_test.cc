// Covers: SYNC-013, SYNC-020..SYNC-030: the C++ protocol crypto (app/features/sync/core/protocol_crypto.h)
// reproduces every value of the Go reference's test vectors
// (server/veyra-sync/synccrypto/testdata/vectors.json), plus envelope, padding, zstd and pairing
// round trips, the API codec and the account rules.

#include "app/features/sync/core/protocol_crypto.h"

#include <fstream>
#include <map>
#include <sstream>
#include <string>

#include "app/features/sync/core/account_rules.h"
#include "app/features/sync/core/api.h"
#include "app/features/sync/core/hlc.h"
#include "app/features/sync/core/sse.h"
#include "app/services/crypto/crypto.h"
#include "app/services/update/json.h"
#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::sync;

namespace {

const std::map<std::string, std::string>& V() {
  static const std::map<std::string, std::string> v = [] {
    std::map<std::string, std::string> out;
    std::ifstream f(VEYRA_SYNC_VECTORS, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    auto doc = veyra::update::json::Parse(ss.str());
    if (doc && doc->is_object()) {
      for (const auto& [k, val] : doc->object) out[k] = val.string;
    }
    return out;
  }();
  return v;
}

std::string S(const char* key) {
  auto it = V().find(key);
  EXPECT_NE(it, V().end()) << key;
  return it == V().end() ? std::string() : it->second;
}

Bytes H(const char* key) {
  const std::string hex = S(key);
  Bytes out;
  for (size_t i = 0; i + 1 < hex.size(); i += 2) {
    out.push_back(static_cast<uint8_t>(std::stoi(hex.substr(i, 2), nullptr, 16)));
  }
  return out;
}

uint64_t N(const char* key) { return std::stoull(S(key)); }

}  // namespace

TEST(SyncProtocolCrypto, VectorsFileLoaded) { ASSERT_GT(V().size(), 40u); }

TEST(SyncProtocolCrypto, CollectionKeysRecordIdKeyCheckCert) {
  const Bytes ark = H("ark");
  const CollectionKeys k = DeriveCollectionKeys(ark, "bookmarks", 1);
  EXPECT_EQ(Hex(k.enc), S("bookmarks_epoch1_enc_key"));
  EXPECT_EQ(Hex(k.id), S("bookmarks_epoch1_id_key"));
  EXPECT_EQ(RecordId(k.id, S("record_id_natural")), S("record_id"));
  EXPECT_EQ(Hex(KeyCheck(ark)), S("key_check"));
  EXPECT_EQ(Hex(DeviceCert(ark, H("device_sign_pub"), H("device_box_pub"))), S("device_cert"));
  EXPECT_TRUE(VerifyDeviceCert(ark, H("device_sign_pub"), H("device_box_pub"), H("device_cert")));
  EXPECT_FALSE(VerifyDeviceCert(ark, H("device_box_pub"), H("device_sign_pub"), H("device_cert")));
}

TEST(SyncProtocolCrypto, Buckets) {
  for (const char* n : {"0", "62", "63", "64", "127", "1000", "65535", "65536", "200000"}) {
    EXPECT_EQ(BucketSize(std::stoull(n)), N((std::string("bucket_") + n).c_str())) << n;
  }
}

TEST(SyncProtocolCrypto, RecordEnvelopeVector) {
  const CollectionKeys k = DeriveCollectionKeys(H("ark"), "bookmarks", 1);
  const uint64_t version = N("record_version");
  EXPECT_EQ(Hex(RecordAad(1, "bookmarks", S("record_id"), version)), S("record_aad"));
  const Bytes env = SealRecord(k.enc, 1, "bookmarks", S("record_id"), version, H("record_body"),
                               H("record_nonce"));
  EXPECT_EQ(Hex(env), S("record_envelope"));
  EXPECT_EQ(env.size() - kEnvelopeOverhead, N("record_padded_size"));
  auto body = OpenRecord(k.enc, "bookmarks", S("record_id"), version, H("record_envelope"));
  ASSERT_TRUE(body.has_value());
  EXPECT_EQ(Hex(*body), S("record_body"));
  // Bound to version, collection and record ID.
  EXPECT_FALSE(OpenRecord(k.enc, "bookmarks", S("record_id"), version + 1, env));
  EXPECT_FALSE(OpenRecord(k.enc, "history", S("record_id"), version, env));
  EXPECT_FALSE(OpenRecord(k.enc, "bookmarks", "x", version, env));
  EXPECT_EQ(EnvelopeEpoch(env), 1u);
}

TEST(SyncProtocolCrypto, PaddingAndRandomNonceRoundTrip) {
  const Bytes key(32, 7);
  for (size_t n : {0u, 1u, 62u, 63u, 64u, 5000u, 70000u}) {
    Bytes body(n, 0x80);  // 0x80 bytes in the body must survive unpadding.
    const Bytes env = SealRecord(key, 3, "c", "r", 9, body);
    EXPECT_EQ(env.size() - kEnvelopeOverhead, BucketSize(n + 1));
    EXPECT_EQ(OpenRecord(key, "c", "r", 9, env), body);
  }
  EXPECT_FALSE(Unpad(Bytes{1, 2, 3}));
  EXPECT_FALSE(Unpad(Bytes{}));
  EXPECT_EQ(Unpad(Bytes{1, 0x80, 0, 0}), (Bytes{1}));
}

TEST(SyncProtocolCrypto, ZstdRecordsDecompress) {
  // A zstd frame of 600 bytes "abc..." (raw block frame built by hand: magic, header, raw block).
  Bytes plain(600);
  for (size_t i = 0; i < plain.size(); ++i) plain[i] = static_cast<uint8_t>('a' + i % 26);
  Bytes frame = {0x28, 0xb5, 0x2f, 0xfd};  // magic
  frame.push_back(0x20);                   // FHD: single segment, FCS 1 byte... (FCS_flag 0, SS=1)
  // With Single_Segment set and FCS_Field_Size flag 0, the content size is 1 byte: 600 does not fit,
  // so use FCS flag 1 (2 bytes, value - 256).
  frame.back() = 0x60;  // FCS_flag 1, single segment
  const uint16_t fcs = static_cast<uint16_t>(600 - 256);
  frame.push_back(static_cast<uint8_t>(fcs & 0xff));
  frame.push_back(static_cast<uint8_t>(fcs >> 8));
  // Block header: last block, raw (type 0), size 600: (600 << 3) | (0 << 1) | 1.
  const uint32_t bh = (600u << 3) | 1u;
  frame.push_back(static_cast<uint8_t>(bh & 0xff));
  frame.push_back(static_cast<uint8_t>((bh >> 8) & 0xff));
  frame.push_back(static_cast<uint8_t>((bh >> 16) & 0xff));
  frame.insert(frame.end(), plain.begin(), plain.end());
  EXPECT_EQ(ZstdDecompress(frame, 1 << 20), plain);
  EXPECT_FALSE(ZstdDecompress(frame, 100));  // Over the output bound.
  Bytes truncated(frame.begin(), frame.end() - 10);
  EXPECT_FALSE(ZstdDecompress(truncated, 1 << 20));
  // Inside an envelope with compression byte 1 (as the Go client writes for bodies >= 512 bytes).
  const Bytes key(32, 9);
  Bytes inner = {kCompressionZstd};
  inner.insert(inner.end(), frame.begin(), frame.end());
  // SealRecord always writes compression 0, so build this envelope by hand:
  // format || epoch || (nonce || XChaCha20-Poly1305(padded inner, AAD)).
  Bytes env = {kFormatV1, 0, 0, 0, 1};
  Append(env, veyra::crypto::AeadEncrypt(key, Pad(inner), RecordAad(1, "c", "r", 4)));
  EXPECT_EQ(OpenRecord(key, "c", "r", 4, env), plain);
  inner[0] = 2;  // Unknown compression.
  Bytes env2 = {kFormatV1, 0, 0, 0, 1};
  Append(env2, veyra::crypto::AeadEncrypt(key, Pad(inner), RecordAad(1, "c", "r", 4)));
  EXPECT_FALSE(OpenRecord(key, "c", "r", 4, env2));
}

// Covers: SYNC-013 (3.2): this client compresses bodies of 512 bytes or more when that is smaller.
TEST(SyncProtocolCrypto, UploadsCompressLargeBodiesOnly) {
  const Bytes key(32, 7);
  Bytes repetitive(3000, 'x');
  bool compressed = false;
  Bytes env = SealRecordCompressed(key, 3, "history_k7q29xmd", "rid", 2, repetitive, &compressed);
  EXPECT_TRUE(compressed);
  EXPECT_LT(env.size(), SealRecord(key, 3, "history_k7q29xmd", "rid", 2, repetitive).size());
  EXPECT_EQ(OpenRecord(key, "history_k7q29xmd", "rid", 2, env), repetitive);
  // Below the threshold: as is.
  Bytes small(511, 'x');
  env = SealRecordCompressed(key, 3, "c", "r", 1, small, &compressed);
  EXPECT_FALSE(compressed);
  EXPECT_EQ(OpenRecord(key, "c", "r", 1, env), small);
  // Incompressible (random) data of 2 KB: zstd would be larger, so compression 0.
  const Bytes noise = veyra::crypto::RandomBytes(2048);
  env = SealRecordCompressed(key, 3, "c", "r", 1, noise, &compressed);
  EXPECT_FALSE(compressed);
  EXPECT_EQ(OpenRecord(key, "c", "r", 1, env), noise);
  // The compressor's frames decompress with the bounded decoder.
  auto frame = ZstdCompress(repetitive);
  ASSERT_TRUE(frame);
  EXPECT_EQ(ZstdDecompress(*frame, 1 << 20), repetitive);
}

TEST(SyncProtocolCrypto, KeyWrapVectorAndRecovery) {
  EXPECT_EQ(EncodeRecoveryKey(H("recovery_raw")), S("recovery_key"));
  auto norm = NormalizeRecoveryKey("m2gt 58x4-mpka-fa59-nant-sbde-nyrb-3cnk");
  ASSERT_TRUE(norm.has_value());
  EXPECT_EQ(*norm, "M2GT58X4MPKAFA59NANTSBDENYRB3CNK");
  EXPECT_EQ(NormalizeRecoveryKey("OIL0" + std::string(28, 'A')), "0110" + std::string(28, 'A'));
  EXPECT_FALSE(NormalizeRecoveryKey("short"));
  EXPECT_FALSE(NormalizeRecoveryKey(std::string(32, 'U')));  // U is not Crockford.

  // Argon2id at the vectors' real limits (256 MiB, ~1 s).
  auto rk = DeriveRecovery(S("recovery_key"), H("recovery_salt"), N("recovery_opslimit"),
                           N("recovery_memlimit"));
  ASSERT_TRUE(rk.has_value());
  EXPECT_EQ(Hex(rk->master), S("recovery_master"));
  EXPECT_EQ(Hex(rk->wrap_key), S("recovery_wrap_key"));
  EXPECT_EQ(Hex(rk->auth.pub), S("recovery_auth_pub"));
  const Bytes wrapped = H("recovery_wrapped_ark");
  const Bytes nonce(wrapped.begin(), wrapped.begin() + 24);
  EXPECT_EQ(Hex(WrapKey(rk->wrap_key, H("ark"), kRecoveryWrapLabel, 1, nonce)),
            S("recovery_wrapped_ark"));
  EXPECT_EQ(UnwrapKey(rk->wrap_key, H("recovery_wrapped_ark"), kRecoveryWrapLabel, 1), H("ark"));
  EXPECT_FALSE(UnwrapKey(rk->wrap_key, H("recovery_wrapped_ark"), kVaultWrapLabel, 1));
}

TEST(SyncProtocolCrypto, SignaturesMatchVectors) {
  const SignKeyPair dev = SignKeyPairFromSeed(H("device_sign_seed"));
  EXPECT_EQ(Hex(dev.pub), S("device_sign_pub"));
  const Bytes msg = AuthMessage(S("server_id"), S("device_id"), H("auth_challenge"));
  EXPECT_EQ(Hex(msg), S("auth_message"));
  EXPECT_EQ(Hex(Sign(dev.sk, msg)), S("auth_signature"));  // Ed25519 is deterministic.
  EXPECT_TRUE(Verify(dev.pub, msg, H("auth_signature")));
  EXPECT_FALSE(Verify(dev.pub, AuthMessage(S("server_id"), "x", H("auth_challenge")),
                      H("auth_signature")));

  const Bytes rmsg = RecoveryEnrollMessage(S("server_id"), S("account_id"), H("auth_challenge"),
                                           H("device_sign_pub"), H("device_box_pub"));
  EXPECT_EQ(Hex(rmsg), S("recovery_enroll_message"));
  EXPECT_TRUE(Verify(H("recovery_auth_pub"), rmsg, H("recovery_enroll_signature")));
}

TEST(SyncProtocolCrypto, PairingVectors) {
  EXPECT_EQ(Hex(BoxPublicFromSecret(H("device_box_priv"))), S("device_box_pub"));
  EXPECT_EQ(Hex(BoxPublicFromSecret(H("pairing_initiator_priv"))), S("pairing_initiator_pub"));
  EXPECT_EQ(Hex(PairingCommit(H("device_box_pub"), H("device_sign_pub"), H("pairing_joiner_nonce"))),
            S("pairing_commit"));
  EXPECT_EQ(PairingSas(S("server_id"), S("pairing_id"), H("pairing_initiator_pub"), H("device_box_pub"),
                       H("device_sign_pub"), H("pairing_initiator_nonce"), H("pairing_joiner_nonce")),
            S("pairing_sas"));
  const Bytes sealed = SealPairingPayload(H("pairing_payload"), H("device_box_pub"),
                                          H("pairing_initiator_priv"), H("pairing_box_nonce"));
  EXPECT_EQ(Hex(sealed), S("pairing_sealed"));
  EXPECT_EQ(OpenPairingPayload(H("pairing_sealed"), H("pairing_initiator_pub"), H("device_box_priv")),
            H("pairing_payload"));
  EXPECT_FALSE(OpenPairingPayload(H("pairing_sealed"), H("device_box_pub"), H("device_box_priv")));
  // crypto_box_seal is randomized: the vector must open with the device key.
  EXPECT_EQ(OpenSealed(H("sealed_to_device"), H("device_box_pub"), H("device_box_priv")), H("ark"));
  const BoxKeyPair k = GenerateBoxKeyPair();
  EXPECT_EQ(OpenSealed(SealToDevice(H("ark"), k.pub), k.pub, k.sk), H("ark"));
}

TEST(SyncProtocolCrypto, LoginKeysAndMessages) {
  const Bytes salt(16, 0x11);
  auto a = DeriveLogin("correct horse battery", salt, 2, 1 << 20);
  auto b = DeriveLogin("correct horse battery", salt, 2, 1 << 20);
  auto c = DeriveLogin("correct horse batterz", salt, 2, 1 << 20);
  ASSERT_TRUE(a && b && c);
  EXPECT_EQ(a->auth.pub, b->auth.pub);
  EXPECT_NE(a->auth.pub, c->auth.pub);
  EXPECT_NE(a->wrap_key, a->master);
  // Different info strings than the recovery slot.
  auto r = DeriveRecovery(S("recovery_key"), salt, 2, 1 << 20);
  auto l = DeriveLogin(*NormalizeRecoveryKey(S("recovery_key")), salt, 2, 1 << 20);
  ASSERT_TRUE(r && l);
  EXPECT_EQ(r->master, l->master);
  EXPECT_NE(r->wrap_key, l->wrap_key);
  EXPECT_FALSE(DeriveLogin("x", Bytes(15, 0), 2, 1 << 20));  // Salt must be 16 bytes.

  const Bytes m = LoginEnrollMessage("S", "alice", Bytes{1}, Bytes{2}, Bytes{3});
  Bytes want = ToBytes("veyra-sync/v1/login-enroll");
  for (const Bytes& part : {Lp(ToBytes("S")), Lp(ToBytes("alice")), Lp(Bytes{1}), Lp(Bytes{2}), Lp(Bytes{3})}) {
    Append(want, part);
  }
  EXPECT_EQ(m, want);
  EXPECT_EQ(Hex(LoginChangeMessage("S", "A", Bytes{9}, false)).substr(0, 10), Hex(ToBytes("veyra")));
  const Bytes reset_msg = LoginChangeMessage("S", "A", Bytes{9}, true);
  const std::string reset(reset_msg.begin(), reset_msg.begin() + 25);
  EXPECT_EQ(reset, "veyra-sync/v1/login-reset");
  const Bytes del = AccountDeleteMessage("S", "A");
  EXPECT_EQ(std::string(del.begin(), del.begin() + 28), "veyra-sync/v1/account-delete");
  EXPECT_EQ(del.size(), 28u + 5 + 5);
}

TEST(SyncProtocolCrypto, Base64AndNfc) {
  EXPECT_EQ(B64u(Bytes{0xfb, 0xff}), "-_8");
  EXPECT_EQ(FromB64u("-_8"), (Bytes{0xfb, 0xff}));
  EXPECT_EQ(B64(Bytes{0xfb, 0xff}), "+/8=");
  EXPECT_FALSE(FromB64u("***"));
  EXPECT_EQ(NormalizeNfc("plain ascii"), "plain ascii");
  // "e" + COMBINING ACUTE ACCENT -> "é" (U+00E9).
  EXPECT_EQ(NormalizeNfc("caf\x65\xcc\x81"), "caf\xc3\xa9");
  EXPECT_EQ(NormalizeNfc("caf\xc3\xa9"), "caf\xc3\xa9");
}

TEST(SyncApiCodec, RoundTripsAndUnknownFields) {
  api::BatchResponse br;
  api::WriteResult w;
  w.op_id = {1, 2};
  w.status = api::WriteResult::kConflict;
  w.has_current = true;
  w.current.record_id = "rid";
  w.current.version = 300;
  w.current.deleted = true;
  w.current.payload = Bytes(200, 7);
  br.results.push_back(w);
  br.seq = 1ull << 40;
  Bytes enc = br.Encode();
  enc.insert(enc.end(), {0xa0, 0x06, 0x05});  // Unknown field 100 (varint 5) is skipped.
  api::BatchResponse back;
  ASSERT_TRUE(back.Decode(enc));
  ASSERT_EQ(back.results.size(), 1u);
  EXPECT_EQ(back.seq, 1ull << 40);
  EXPECT_EQ(back.results[0].status, api::WriteResult::kConflict);
  EXPECT_EQ(back.results[0].current.version, 300u);
  EXPECT_TRUE(back.results[0].current.deleted);
  EXPECT_EQ(back.results[0].current.payload.size(), 200u);
  api::BatchResponse bad;
  EXPECT_FALSE(bad.Decode(Bytes{0x0a, 0x10, 0x01}));  // Length past the end.

  api::KeyBundle kb;
  kb.epoch = 2;
  kb.has_login = true;
  kb.login.salt = Bytes(16, 1);
  kb.login.opslimit = 3;
  api::KeyBundle kb2;
  ASSERT_TRUE(kb2.Decode(kb.Encode()));
  EXPECT_TRUE(kb2.has_login);
  EXPECT_FALSE(kb2.has_recovery);
  EXPECT_EQ(kb2.login.opslimit, 3u);

  // ServerInfo with packed protocol_versions = [1, 2].
  const Bytes info = {0x0a, 0x01, 'S', 0x12, 0x02, 0x01, 0x02, 0x2a, 0x04, 'o', 'p', 'e', 'n'};
  api::ServerInfo si;
  ASSERT_TRUE(si.Decode(info));
  EXPECT_EQ(si.server_id, "S");
  EXPECT_EQ(si.protocol_versions, (std::vector<uint32_t>{1, 2}));
  EXPECT_EQ(si.registration, "open");
}

TEST(SyncAccountRules, UsernamesAndPasswords) {
  EXPECT_EQ(NormalizeUsername("Alice.B"), "alice.b");
  EXPECT_EQ(NormalizeUsername("ab"), "");
  EXPECT_EQ(NormalizeUsername("_abc"), "");
  EXPECT_EQ(NormalizeUsername("a b c"), "");
  EXPECT_EQ(NormalizeUsername(std::string(33, 'a')), "");
  EXPECT_FALSE(CheckPassword("short1!", "").ok);
  EXPECT_FALSE(CheckPassword("password123", "").ok);
  EXPECT_FALSE(CheckPassword("Password123!", "").ok);
  EXPECT_FALSE(CheckPassword("1234567890", "").ok);
  EXPECT_FALSE(CheckPassword("aaaaaaaaaaaa", "").ok);
  EXPECT_FALSE(CheckPassword("my-alice-pass-99", "alice").ok);
  EXPECT_TRUE(CheckPassword("violet tram 42 sings", "alice").ok);
  EXPECT_TRUE(CheckPassword("Gx7#mq2!Lp9z", "").ok);
}

TEST(SyncHlc, MonotonicAndObserve) {
  int64_t now = 1000;
  Hlc h([&] { return now; });
  const uint64_t a = h.Tick();
  EXPECT_EQ(a, 1000ull << 16);
  EXPECT_EQ(h.Tick(), (1000ull << 16) | 1);
  now = 999;  // Clock went back: still increasing.
  EXPECT_GT(h.Tick(), (1000ull << 16) | 1);
  EXPECT_TRUE(h.Observe((5000ull << 16) | 7));
  EXPECT_EQ(h.last(), (5000ull << 16) | 8);
  EXPECT_GT(h.Tick(), (5000ull << 16) | 8);
  // More than 24 h ahead: ignored for the clock.
  EXPECT_FALSE(h.Observe(static_cast<uint64_t>(now + 25ll * 3600 * 1000) << 16));
  EXPECT_LT(h.last() >> 16, 6000u);
  EXPECT_TRUE(Hlc::Newer(5, "a", 4, "z"));
  EXPECT_TRUE(Hlc::Newer(5, "b", 5, "a"));
}

TEST(SyncSse, ParsesEventsAcrossChunks) {
  SseParser p;
  bool ping = false;
  auto ev = p.Feed("event: hello\ndata: {\"collections\":{\"bookm", &ping);
  EXPECT_TRUE(ev.empty());
  ev = p.Feed("arks\":812,\"tabs\":40}}\n\n: ping\n\nevent: change\r\ndata: {\"collection\":\"x\",\"seq\":9}\r\n\r\n", &ping);
  ASSERT_EQ(ev.size(), 2u);
  EXPECT_TRUE(ping);
  EXPECT_EQ(ev[0].name, "hello");
  std::map<std::string, uint64_t> heads;
  ASSERT_TRUE(ParseHelloEvent(ev[0].data, &heads));
  EXPECT_EQ(heads["bookmarks"], 812u);
  EXPECT_EQ(heads["tabs"], 40u);
  std::string coll;
  uint64_t seq = 0;
  ASSERT_TRUE(ParseChangeEvent(ev[1].data, &coll, &seq));
  EXPECT_EQ(coll, "x");
  EXPECT_EQ(seq, 9u);
  std::string id, state;
  EXPECT_TRUE(ParsePairingEvent("{\"pairing_id\":\"P\",\"state\":\"JOINED\"}", &id, &state));
  EXPECT_EQ(state, "JOINED");
  heads.clear();
  EXPECT_TRUE(ParseHelloEvent("{\"collections\":null}", &heads));
  EXPECT_TRUE(heads.empty());
}

// Round-11 account vectors (server 0.2.0): login keys, signed messages, vault wrap, key bundle,
// per-profile collections, profile and password record envelopes.
TEST(SyncProtocolCrypto, AccountVectors) {
  EXPECT_EQ(NormalizeUsername(S("username_input")), S("username"));
  for (const char* k : {"username_invalid_1", "username_invalid_2", "username_invalid_3", "username_invalid_4"}) {
    EXPECT_EQ(NormalizeUsername(S(k)), "") << k;
  }
  // NFC of the password, then Argon2id at the real limits.
  const Bytes pw_raw = H("login_password_utf8");
  auto nfc = NormalizeNfc(std::string(pw_raw.begin(), pw_raw.end()));
  ASSERT_TRUE(nfc.has_value());
  EXPECT_EQ(Hex(ToBytes(*nfc)), S("login_password_nfc_utf8"));
  auto login = DeriveLogin(*nfc, H("login_salt"), N("login_opslimit"), N("login_memlimit"));
  ASSERT_TRUE(login.has_value());
  EXPECT_EQ(Hex(login->master), S("login_master"));
  EXPECT_EQ(Hex(login->wrap_key), S("login_wrap_key"));
  EXPECT_EQ(Hex(login->auth.pub), S("login_auth_pub"));
  EXPECT_EQ(Hex(WrapKey(login->wrap_key, H("ark"), kLoginWrapLabel, 1, H("login_wrap_nonce"))),
            S("login_wrapped_ark"));
  const Bytes enroll = LoginEnrollMessage(S("server_id"), S("username"), H("auth_challenge"),
                                          H("device_sign_pub"), H("device_box_pub"));
  EXPECT_EQ(Hex(enroll), S("login_enroll_message"));
  EXPECT_EQ(Hex(Sign(login->auth.sk, enroll)), S("login_enroll_signature"));
  // New password slot, change and reset messages.
  const Bytes pw2 = H("login2_password_utf8");
  auto login2 = DeriveLogin(std::string(pw2.begin(), pw2.end()), H("login2_salt"), 3, 268435456);
  ASSERT_TRUE(login2.has_value());
  EXPECT_EQ(Hex(login2->master), S("login2_master"));
  EXPECT_EQ(Hex(login2->wrap_key), S("login2_wrap_key"));
  EXPECT_EQ(Hex(login2->auth.pub), S("login2_auth_pub"));
  EXPECT_EQ(Hex(WrapKey(login2->wrap_key, H("ark"), kLoginWrapLabel, 1, H("login2_wrap_nonce"))),
            S("login2_wrapped_ark"));
  const Bytes change = LoginChangeMessage(S("server_id"), S("account_id"), login2->auth.pub, false);
  EXPECT_EQ(Hex(change), S("login_change_message"));
  EXPECT_EQ(Hex(Sign(login->auth.sk, change)), S("login_change_signature"));
  const Bytes reset = LoginChangeMessage(S("server_id"), S("account_id"), login2->auth.pub, true);
  EXPECT_EQ(Hex(reset), S("login_reset_message"));
  EXPECT_TRUE(Verify(H("recovery_auth_pub"), reset, H("login_reset_signature")));
  const Bytes del = AccountDeleteMessage(S("server_id"), S("account_id"));
  EXPECT_EQ(Hex(del), S("account_delete_message"));
  EXPECT_EQ(Hex(Sign(login->auth.sk, del)), S("account_delete_signature"));
  EXPECT_TRUE(Verify(H("recovery_auth_pub"), del, H("account_delete_recovery_signature")));
  const Bytes rbu = RecoveryEnrollUsernameMessage(S("server_id"), S("username"), H("auth_challenge"),
                                                  H("device_sign_pub"), H("device_box_pub"));
  EXPECT_EQ(Hex(rbu), S("recovery_enroll_username_message"));
  EXPECT_TRUE(Verify(H("recovery_auth_pub"), rbu, H("recovery_enroll_username_signature")));
  // Vault wrap.
  EXPECT_EQ(Hex(VaultWrapKey(H("ark"))), S("vault_wrap_key"));
  EXPECT_EQ(Hex(WrapKey(VaultWrapKey(H("ark")), H("vault_key"), kVaultWrapLabel, 1, H("vault_wrap_nonce"))),
            S("vault_wrapped"));
  // The whole key bundle, protobuf-encoded like the Go reference (deterministic).
  api::KeyBundle b;
  b.epoch = 1;
  b.has_recovery = true;
  b.recovery = {1, 3, 268435456, H("recovery_salt"), H("recovery_wrapped_ark"), H("recovery_auth_pub")};
  b.key_check = H("key_check");
  b.vault_wrap = H("vault_wrapped");
  b.has_login = true;
  b.login = {1, 3, 268435456, H("login_salt"), H("login_wrapped_ark"), H("login_auth_pub")};
  EXPECT_EQ(Hex(b.Encode()), S("key_bundle_proto"));
  api::KeyBundle back;
  ASSERT_TRUE(back.Decode(H("key_bundle_proto")));
  EXPECT_EQ(back.login.auth_pub, H("login_auth_pub"));
}

TEST(SyncProtocolCrypto, ProfileCollectionVectors) {
  const std::string sid = S("profile_sync_id");
  EXPECT_EQ(S("profile_bookmarks_collection"), "bookmarks_" + sid);
  const CollectionKeys bk = DeriveCollectionKeys(H("ark"), S("profile_bookmarks_collection"), 1);
  EXPECT_EQ(Hex(bk.enc), S("profile_bookmarks_enc_key"));
  EXPECT_EQ(Hex(bk.id), S("profile_bookmarks_id_key"));
  EXPECT_EQ(RecordId(bk.id, S("record_id_natural")), S("profile_bookmarks_record_id"));
  const CollectionKeys hd = DeriveCollectionKeys(H("ark"), S("profile_history_deletes_collection"), 1);
  EXPECT_EQ(Hex(hd.id), S("profile_history_deletes_id_key"));
  // Passwords use the vault key.
  const CollectionKeys pk = DeriveCollectionKeys(H("vault_key"), S("profile_passwords_collection"), 1);
  EXPECT_EQ(Hex(pk.enc), S("profile_passwords_enc_key"));
  EXPECT_EQ(Hex(pk.id), S("profile_passwords_id_key"));
  EXPECT_EQ(RecordId(pk.id, S("password_entry_id")), S("profile_passwords_record_id"));
  EXPECT_EQ(Hex(SealRecord(pk.enc, 1, S("profile_passwords_collection"), S("profile_passwords_record_id"), 1,
                           H("password_record_body"), H("password_record_nonce"))),
            S("password_record_envelope"));
  const CollectionKeys pr = DeriveCollectionKeys(H("ark"), "profiles", 1);
  EXPECT_EQ(Hex(pr.enc), S("profiles_enc_key"));
  EXPECT_EQ(Hex(pr.id), S("profiles_id_key"));
  EXPECT_EQ(RecordId(pr.id, sid), S("profiles_record_id"));
  EXPECT_EQ(Hex(SealRecord(pr.enc, 1, "profiles", S("profiles_record_id"), 1, H("profile_record_body"),
                           H("profile_record_nonce"))),
            S("profile_record_envelope"));
  api::PlainRecordHeader h;
  ASSERT_TRUE(h.Decode(H("profile_record_body")));
  EXPECT_EQ(h.hlc, N("profile_record_hlc"));
  EXPECT_FALSE(h.deleted);
}
