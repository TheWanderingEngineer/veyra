package synccrypto

import (
	"bytes"
	"crypto/ed25519"
	"encoding/hex"
	"encoding/json"
	"flag"
	"os"
	"path/filepath"
	"testing"

	"golang.org/x/crypto/curve25519"
)

// Run `go test ./synccrypto -run TestVectors -update` to regenerate testdata/vectors.json after an
// intentional protocol change (which must also bump the protocol version).
var update = flag.Bool("update", false, "rewrite testdata/vectors.json")

func seq(start byte, n int) []byte {
	b := make([]byte, n)
	for i := range b {
		b[i] = start + byte(i)
	}
	return b
}

func x25519Pub(priv []byte) []byte {
	p, err := curve25519.X25519(priv, curve25519.Basepoint)
	if err != nil {
		panic(err)
	}
	return p
}

func arr32(b []byte) *[32]byte { var a [32]byte; copy(a[:], b); return &a }

// vectors computes every test vector from fixed inputs. Field names are what the C++ test reads.
func vectors(t *testing.T) map[string]string {
	h := hex.EncodeToString
	v := map[string]string{}
	ark := seq(0x00, 32)
	v["ark"] = h(ark)

	// KDF and record IDs.
	enc, id := CollectionKeys(ark, "bookmarks", 1)
	v["bookmarks_epoch1_enc_key"] = h(enc)
	v["bookmarks_epoch1_id_key"] = h(id)
	v["kdf_info_example"] = "veyra-sync/v1/collection/bookmarks/epoch/1/enc"
	v["record_id_natural"] = "00000000-0000-4000-8000-000000000001"
	v["record_id"] = RecordID(id, v["record_id_natural"])
	v["key_check"] = h(KeyCheck(ark))

	// Record envelope, no compression.
	body := []byte("\x08\x01\x18\x80\x80\x80\x80\x80\x80\x80\x01\x22\x16BBBBBBBBBBBBBBBBBBBBBB")
	nonce := seq(0x40, 24)
	env, err := SealRecord(enc, 1, "bookmarks", v["record_id"], 7, body, CompressionNone, nonce)
	if err != nil {
		t.Fatal(err)
	}
	v["record_body"] = h(body)
	v["record_nonce"] = h(nonce)
	v["record_version"] = "7"
	v["record_aad"] = h(RecordAAD(1, "bookmarks", v["record_id"], 7))
	v["record_padded_size"] = "64"
	v["record_envelope"] = h(env)

	// Device keys and certificate.
	signPriv := ed25519.NewKeyFromSeed(seq(0x20, 32))
	signPub := signPriv.Public().(ed25519.PublicKey)
	boxPriv := seq(0x60, 32)
	boxPub := x25519Pub(boxPriv)
	v["device_sign_seed"] = h(seq(0x20, 32))
	v["device_sign_pub"] = h(signPub)
	v["device_box_priv"] = h(boxPriv)
	v["device_box_pub"] = h(boxPub)
	v["device_cert"] = h(DeviceCert(ark, signPub, boxPub))

	// Authentication.
	serverID, deviceID, accountID := "AAAAAAAAAAAAAAAAAAAAAA", "BBBBBBBBBBBBBBBBBBBBBB", "CCCCCCCCCCCCCCCCCCCCCC"
	challenge := seq(0x80, 32)
	v["server_id"], v["device_id"], v["account_id"] = serverID, deviceID, accountID
	v["auth_challenge"] = h(challenge)
	msg := AuthMessage(serverID, deviceID, challenge)
	v["auth_message"] = h(msg)
	v["auth_signature"] = h(ed25519.Sign(signPriv, msg))

	// Recovery.
	rk := EncodeRecoveryKey(seq(0xa0, 20))
	salt := seq(0xc0, 16)
	rec, err := DeriveRecovery(rk, salt, RecoveryOpsLimit, RecoveryMemLimit)
	if err != nil {
		t.Fatal(err)
	}
	v["recovery_raw"] = h(seq(0xa0, 20))
	v["recovery_key"] = rk
	v["recovery_salt"] = h(salt)
	v["recovery_opslimit"] = "3"
	v["recovery_memlimit"] = "268435456"
	v["recovery_master"] = h(rec.Master)
	v["recovery_wrap_key"] = h(rec.WrapKey)
	v["recovery_auth_pub"] = h(rec.AuthPub)
	wrapped, err := WrapKey(rec.WrapKey, ark, RecoveryWrapLabel, 1, seq(0xd0, 24))
	if err != nil {
		t.Fatal(err)
	}
	v["recovery_wrapped_ark"] = h(wrapped)
	renroll := RecoveryEnrollMessage(serverID, accountID, challenge, signPub, boxPub)
	v["recovery_enroll_message"] = h(renroll)
	v["recovery_enroll_signature"] = h(ed25519.Sign(rec.AuthPriv, renroll))

	// Pairing.
	initPriv := seq(0xe0, 32)
	initPub := x25519Pub(initPriv)
	eNonce, nNonce := seq(0x10, 32), seq(0x30, 32)
	v["pairing_id"] = "DDDDDDDDDDDDDDDDDDDDDD"
	v["pairing_initiator_priv"] = h(initPriv)
	v["pairing_initiator_pub"] = h(initPub)
	v["pairing_initiator_nonce"] = h(eNonce)
	v["pairing_joiner_nonce"] = h(nNonce)
	v["pairing_commit"] = h(PairingCommit(boxPub, signPub, nNonce))
	v["pairing_sas"] = PairingSAS(serverID, v["pairing_id"], initPub, boxPub, signPub, eNonce, nNonce)
	payload := []byte("pairing payload bytes")
	v["pairing_payload"] = h(payload)
	v["pairing_box_nonce"] = h(seq(0x50, 24))
	v["pairing_sealed"] = h(SealPairingPayload(payload, arr32(boxPub), arr32(initPriv), seq(0x50, 24)))

	accountVectors(t, v, ark, signPub, boxPub, challenge, rec)

	// Padding buckets: len(inner) → bucket.
	for _, n := range []int{0, 62, 63, 64, 127, 1000, 65535, 65536, 200000} {
		v["bucket_"+itoa(n)] = itoa(BucketSize(n))
	}
	return v
}

func itoa(n int) string { return string(appendInt(nil, n)) }
func appendInt(b []byte, n int) []byte {
	if n >= 10 {
		b = appendInt(b, n/10)
	}
	return append(b, byte('0'+n%10))
}

func TestVectors(t *testing.T) {
	got := vectors(t)
	path := filepath.Join("testdata", "vectors.json")
	if *update {
		// crypto_box_seal is randomized: keep one sealed value for the C++ side to open (the existing one
		// if there is one, so updates do not churn it).
		got["sealed_to_device"] = hex.EncodeToString(SealToDevice(seq(0x00, 32), arr32(mustHex(got["device_box_pub"]))))
		if raw, err := os.ReadFile(path); err == nil {
			var old map[string]string
			if json.Unmarshal(raw, &old) == nil && old["sealed_to_device"] != "" {
				got["sealed_to_device"] = old["sealed_to_device"]
			}
		}
		var buf bytes.Buffer
		enc := json.NewEncoder(&buf)
		enc.SetEscapeHTML(false) // keep "<type>_<sync id>" readable in the _doc_ entries
		enc.SetIndent("", "  ")
		if err := enc.Encode(got); err != nil {
			t.Fatal(err)
		}
		if err := os.MkdirAll("testdata", 0o755); err != nil {
			t.Fatal(err)
		}
		if err := os.WriteFile(path, buf.Bytes(), 0o644); err != nil {
			t.Fatal(err)
		}
		return
	}
	raw, err := os.ReadFile(path)
	if err != nil {
		t.Fatal(err)
	}
	var want map[string]string
	if err := json.Unmarshal(raw, &want); err != nil {
		t.Fatal(err)
	}
	for k, w := range want {
		if k == "sealed_to_device" {
			continue
		}
		if got[k] != w {
			t.Errorf("%s:\n got  %s\n want %s", k, got[k], w)
		}
	}
	for k := range got {
		if _, ok := want[k]; !ok {
			t.Errorf("vector %s missing from %s (run with -update)", k, path)
		}
	}
	// The stored sealed box opens with the device box key (crypto_box_seal_open).
	ark, err := OpenSealed(mustHex(want["sealed_to_device"]), arr32(mustHex(want["device_box_pub"])), arr32(mustHex(want["device_box_priv"])))
	if err != nil || !bytes.Equal(ark, seq(0x00, 32)) {
		t.Fatalf("sealed_to_device: %v", err)
	}
}

func mustHex(s string) []byte {
	b, err := hex.DecodeString(s)
	if err != nil {
		panic(err)
	}
	return b
}
