package synccrypto

import (
	"crypto/ed25519"
	"encoding/hex"
	"testing"

	"google.golang.org/protobuf/proto"

	pb "github.com/TheWanderingEngineer/veyra/server/veyra-sync/syncpb"
)

// accountVectors adds the round-11 vectors (accounts with username and password, profiles, vault key,
// per-profile collections). Inputs reuse the base vectors: ark, the device keys, server_id, account_id,
// auth_challenge and the recovery key. Every "_doc_*" entry explains a group for the C++ test.
func accountVectors(t *testing.T, v map[string]string, ark, signPub, boxPub, challenge []byte, rec *RecoveryKeys) {
	h := hex.EncodeToString
	must := func(err error) {
		t.Helper()
		if err != nil {
			t.Fatal(err)
		}
	}
	serverID, accountID := v["server_id"], v["account_id"]

	v["_doc_conventions"] = "All byte values are lowercase hex unless the key says otherwise (record ids, usernames, " +
		"collection names, passwords as hex of their UTF-8 bytes). Fixed nonces are for vectors only; real clients use random nonces. " +
		"Ed25519 signatures are deterministic (RFC 8032), so every signature here must match byte for byte. " +
		"Protobuf bodies are Go deterministic serializations (fields in field-number order, no unknown fields); a C++ client should " +
		"parse and compare fields rather than rely on identical serializer output, but libprotobuf's SerializeToString gives the same bytes here."

	// Usernames (SYNC_PROTOCOL §2).
	v["_doc_username"] = "username = ASCII-lowercase(username_input), must match ^[a-z0-9][a-z0-9._-]{2,31}$; " +
		"username_invalid_* must be rejected."
	v["username_input"] = "Alice.Veyra-01"
	u, err := NormalizeUsername(v["username_input"])
	must(err)
	v["username"] = u
	v["username_invalid_1"] = "ab"
	v["username_invalid_2"] = "-alice"
	v["username_invalid_3"] = "alice veyra"
	v["username_invalid_4"] = "älice"
	for _, k := range []string{"username_invalid_1", "username_invalid_2", "username_invalid_3", "username_invalid_4"} {
		if _, err := NormalizeUsername(v[k]); err == nil {
			t.Fatalf("%s accepted", k)
		}
	}

	// Login derivation (§3.1): the password is NFC-normalized before Argon2id.
	v["_doc_login"] = "login_master = crypto_pwhash(32, login_password_nfc_utf8, login_salt, opslimit, memlimit, ALG_ARGON2ID13) " +
		"where login_password_nfc_utf8 = UTF-8 of NFC(login_password_utf8) (the input has a decomposed e + U+0301); " +
		"login_wrap_key = HKDF-SHA256(salt empty, ikm login_master, info \"veyra-sync/v1/login/wrap\", 32); " +
		"login_auth_seed = HKDF(login_master, \"veyra-sync/v1/login/auth\"), login_auth_pub = crypto_sign_seed_keypair(seed).pk; " +
		"login_wrapped_ark = login_wrap_nonce || crypto_aead_xchacha20poly1305_ietf_encrypt(ark, aad = login_wrap_aad, nonce, login_wrap_key), " +
		"login_wrap_aad = \"veyra-sync/v1/login-wrap\" || u32be(epoch 1)."
	pwIn := "Correct horse étude 42"
	pw, err := NormalizePassword(pwIn)
	must(err)
	loginSalt := seq(0x90, 16)
	lk, err := DeriveLogin(pwIn, loginSalt, LoginOpsLimit, LoginMemLimit)
	must(err)
	v["login_password_utf8"] = h([]byte(pwIn))
	v["login_password_nfc_utf8"] = h(pw)
	v["login_salt"] = h(loginSalt)
	v["login_opslimit"] = "3"
	v["login_memlimit"] = "268435456"
	v["login_master"] = h(lk.Master)
	v["login_wrap_key"] = h(lk.WrapKey)
	v["login_auth_seed"] = h(lk.AuthSeed)
	v["login_auth_pub"] = h(lk.AuthPub)
	wn := seq(0xb0, 24)
	loginWrapped, err := WrapKey(lk.WrapKey, ark, LoginWrapLabel, 1, wn)
	must(err)
	v["login_wrap_nonce"] = h(wn)
	v["login_wrap_aad"] = h(cat([]byte(LoginWrapLabel), u32(1)))
	v["login_wrapped_ark"] = h(loginWrapped)

	// Sign in (§7.5) and recovery by username (§7.3): the device keys and challenge of the base vectors.
	v["_doc_login_enroll"] = "login_enroll_message = \"veyra-sync/v1/login-enroll\" || lp(server_id) || lp(username) || lp(auth_challenge) || " +
		"lp(device_sign_pub) || lp(device_box_pub), lp(x) = u32be(len x) || x; login_enroll_signature = crypto_sign_detached(message, login auth key). " +
		"recovery_enroll_username_message is the same with label \"veyra-sync/v1/recovery-enroll-username\", signed by the recovery auth key."
	le := LoginEnrollMessage(serverID, u, challenge, signPub, boxPub)
	v["login_enroll_message"] = h(le)
	v["login_enroll_signature"] = h(ed25519.Sign(lk.AuthPriv, le))
	re := RecoveryEnrollUsernameMessage(serverID, u, challenge, signPub, boxPub)
	v["recovery_enroll_username_message"] = h(re)
	v["recovery_enroll_username_signature"] = h(ed25519.Sign(rec.AuthPriv, re))

	// Change password / reset password (§7.6).
	v["_doc_login_change"] = "New password login2_password_utf8 with salt login2_salt gives the new slot (login2_*). " +
		"login_change_message = \"veyra-sync/v1/login-change\" || lp(server_id) || lp(account_id) || lp(login2_auth_pub), signed by the OLD login auth key " +
		"(PutKeysRequest.login_change_sig); login_reset_message uses \"veyra-sync/v1/login-reset\" and is signed by the recovery auth key " +
		"(PutKeysRequest.recovery_change_sig)."
	pw2 := "another Passphrase 2026"
	salt2 := seq(0x70, 16)
	lk2, err := DeriveLogin(pw2, salt2, LoginOpsLimit, LoginMemLimit)
	must(err)
	v["login2_password_utf8"] = h([]byte(pw2))
	v["login2_salt"] = h(salt2)
	v["login2_master"] = h(lk2.Master)
	v["login2_wrap_key"] = h(lk2.WrapKey)
	v["login2_auth_pub"] = h(lk2.AuthPub)
	wn2 := seq(0xf0, 24)
	w2, err := WrapKey(lk2.WrapKey, ark, LoginWrapLabel, 1, wn2)
	must(err)
	v["login2_wrap_nonce"] = h(wn2)
	v["login2_wrapped_ark"] = h(w2)
	lc := LoginChangeMessage(serverID, accountID, lk2.AuthPub)
	v["login_change_message"] = h(lc)
	v["login_change_signature"] = h(ed25519.Sign(lk.AuthPriv, lc))
	lr := LoginResetMessage(serverID, accountID, lk2.AuthPub)
	v["login_reset_message"] = h(lr)
	v["login_reset_signature"] = h(ed25519.Sign(rec.AuthPriv, lr))

	// Delete account (§7.7).
	v["_doc_account_delete"] = "account_delete_message = \"veyra-sync/v1/account-delete\" || lp(server_id) || lp(account_id); " +
		"account_delete_signature by the login auth key (DeleteAccountRequest.signature), account_delete_recovery_signature by the recovery auth key."
	ad := AccountDeleteMessage(serverID, accountID)
	v["account_delete_message"] = h(ad)
	v["account_delete_signature"] = h(ed25519.Sign(lk.AuthPriv, ad))
	v["account_delete_recovery_signature"] = h(ed25519.Sign(rec.AuthPriv, ad))

	// Vault key (§3.1, §3.4).
	v["_doc_vault"] = "vault_wrap_key = HKDF(ark, \"veyra-sync/v1/vault-wrap\"); vault_wrapped = vault_wrap_nonce || " +
		"XChaCha20-Poly1305(vault_key, aad \"veyra-sync/v1/vault-wrap\" || u32be(1)) = KeyBundle.vault_wrap."
	vault := seq(0x18, 32)
	vwk := VaultWrapKey(ark)
	vn := seq(0x48, 24)
	vw, err := WrapKey(vwk, vault, VaultWrapLabel, 1, vn)
	must(err)
	v["vault_key"] = h(vault)
	v["vault_wrap_key"] = h(vwk)
	v["vault_wrap_nonce"] = h(vn)
	v["vault_wrapped"] = h(vw)

	// Key bundle of a registered account (§3.4, §7.0).
	v["_doc_key_bundle"] = "key_bundle_proto = deterministic serialization of KeyBundle{epoch 1, recovery {kdf 1, 3, 268435456, recovery_salt, " +
		"recovery_wrapped_ark, recovery_auth_pub}, key_check, vault_wrap = vault_wrapped, login {kdf 1, 3, 268435456, login_salt, login_wrapped_ark, login_auth_pub}}."
	kb := &pb.KeyBundle{
		Epoch:     1,
		Recovery:  &pb.RecoveryWrap{Kdf: KDFArgon2id13, Opslimit: RecoveryOpsLimit, Memlimit: RecoveryMemLimit, Salt: mustHex(v["recovery_salt"]), WrappedArk: mustHex(v["recovery_wrapped_ark"]), AuthPub: rec.AuthPub},
		KeyCheck:  KeyCheck(ark),
		VaultWrap: vw,
		Login:     &pb.RecoveryWrap{Kdf: KDFArgon2id13, Opslimit: LoginOpsLimit, Memlimit: LoginMemLimit, Salt: loginSalt, WrappedArk: loginWrapped, AuthPub: lk.AuthPub},
	}
	kbRaw, err := proto.MarshalOptions{Deterministic: true}.Marshal(kb)
	must(err)
	v["key_bundle_proto"] = h(kbRaw)

	// Per-profile wire collections (§4, §13).
	v["_doc_profile_collections"] = "Profile sync id profile_sync_id; wire names \"<type>_<sync id>\". Keys: HKDF(root, " +
		"\"veyra-sync/v1/collection/<wire name>/epoch/1/enc\" and \".../id\"), root = ark except passwords_* (root = vault_key). " +
		"record ids = b64url-nopad(BLAKE2b-128(key id key, natural id)): bookmarks_<sid> natural id = bookmarks bar root GUID, " +
		"passwords_<sid> natural id = password_entry_id, profiles natural id = profile_sync_id."
	sid := "k7q29xmd"
	v["profile_sync_id"] = sid
	bm := "bookmarks_" + sid
	bEnc, bID := CollectionKeys(ark, bm, 1)
	v["profile_bookmarks_collection"] = bm
	v["profile_bookmarks_enc_key"] = h(bEnc)
	v["profile_bookmarks_id_key"] = h(bID)
	v["profile_bookmarks_record_id"] = RecordID(bID, "00000000-0000-4000-8000-000000000001")
	hd := "history_deletes_" + sid
	_, hdID := CollectionKeys(ark, hd, 1)
	v["profile_history_deletes_collection"] = hd
	v["profile_history_deletes_id_key"] = h(hdID)
	pwc := "passwords_" + sid
	if !UsesVaultKey(pwc) || UsesVaultKey(bm) {
		t.Fatal("UsesVaultKey")
	}
	pEnc, pID := CollectionKeys(vault, pwc, 1)
	v["profile_passwords_collection"] = pwc
	v["profile_passwords_enc_key"] = h(pEnc)
	v["profile_passwords_id_key"] = h(pID)
	entryID := "00112233445566778899aabbccddeeff"
	v["password_entry_id"] = entryID
	v["profile_passwords_record_id"] = RecordID(pID, entryID)
	prEnc, prID := CollectionKeys(ark, "profiles", 1)
	v["profiles_enc_key"] = h(prEnc)
	v["profiles_id_key"] = h(prID)
	v["profiles_record_id"] = RecordID(prID, sid)

	// SyncProfile record (PlainRecord.profile = 17) and its envelope.
	v["_doc_profile_record"] = "profile_record_body = deterministic PlainRecord{schema 1, hlc profile_record_hlc, device_id, profile: SyncProfile{" +
		"sync_id, name/color/avatar/order LwwStrings with the same hlc and device_id, created_ms}}; profile_record_envelope = SealRecord(" +
		"profiles_enc_key, epoch 1, \"profiles\", profiles_record_id, version 1, body, compression 0, nonce profile_record_nonce) (§3.2)."
	hlc := uint64(1764158400000) << 16
	lww := func(s string) *pb.LwwString { return &pb.LwwString{Value: s, Hlc: hlc, DeviceId: v["device_id"]} }
	prof := &pb.PlainRecord{Schema: 1, Hlc: hlc, DeviceId: v["device_id"], Body: &pb.PlainRecord_Profile{Profile: &pb.SyncProfile{
		SyncId: sid, Name: lww("Work"), Color: lww("#4f7cff"), Avatar: lww("avatar-7"), Order: lww("1"), CreatedMs: 1764158400000,
	}}}
	profBody, err := proto.MarshalOptions{Deterministic: true}.Marshal(prof)
	must(err)
	pn := seq(0x58, 24)
	profEnv, err := SealRecord(prEnc, 1, "profiles", v["profiles_record_id"], 1, profBody, CompressionNone, pn)
	must(err)
	v["profile_record_hlc"] = itoa(int(hlc))
	v["profile_record_created_ms"] = "1764158400000"
	v["profile_record_body"] = h(profBody)
	v["profile_record_nonce"] = h(pn)
	v["profile_record_envelope"] = h(profEnv)

	// PasswordEntry record (entry_id = 6, created_ms = 7) in passwords_<sid>.
	v["_doc_password_record"] = "password_record_body = deterministic PlainRecord{schema 1, hlc profile_record_hlc, device_id, password: PasswordEntry{" +
		"origin \"https://example.org\", username \"alice\", password LwwString \"hunter2-not-really\", entry_id password_entry_id, created_ms}}; " +
		"password_record_envelope = SealRecord(profile_passwords_enc_key, 1, passwords_<sid>, profile_passwords_record_id, version 1, body, 0, password_record_nonce)."
	pe := &pb.PlainRecord{Schema: 1, Hlc: hlc, DeviceId: v["device_id"], Body: &pb.PlainRecord_Password{Password: &pb.PasswordEntry{
		Origin: "https://example.org", Username: "alice", Password: lww("hunter2-not-really"), EntryId: entryID, CreatedMs: 1764158400000,
	}}}
	peBody, err := proto.MarshalOptions{Deterministic: true}.Marshal(pe)
	must(err)
	pen := seq(0x68, 24)
	peEnv, err := SealRecord(pEnc, 1, pwc, v["profile_passwords_record_id"], 1, peBody, CompressionNone, pen)
	must(err)
	v["password_record_body"] = h(peBody)
	v["password_record_nonce"] = h(pen)
	v["password_record_envelope"] = h(peEnv)
}
