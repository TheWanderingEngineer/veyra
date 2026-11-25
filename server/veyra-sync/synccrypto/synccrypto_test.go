package synccrypto

import (
	"bytes"
	"crypto/ed25519"
	"strings"
	"testing"
)

func TestRecordRoundTripAndBinding(t *testing.T) {
	ark := Random(32)
	enc, id := CollectionKeys(ark, "settings", 3)
	rid := RecordID(id, "appearance.theme")
	body := bytes.Repeat([]byte("veyra "), 300) // compressible, ≥ 512 bytes
	for _, comp := range []byte{CompressionNone, ChooseCompression(body)} {
		env, err := SealRecord(enc, 3, "settings", rid, 5, body, comp, nil)
		if err != nil {
			t.Fatal(err)
		}
		if ep, _ := EnvelopeEpoch(env); ep != 3 {
			t.Fatalf("epoch %d", ep)
		}
		got, err := OpenRecord(enc, "settings", rid, 5, env)
		if err != nil || !bytes.Equal(got, body) {
			t.Fatalf("round trip (comp %d): %v", comp, err)
		}
		// Bound to collection, record ID and version (SYNC-023).
		if _, err := OpenRecord(enc, "bookmarks", rid, 5, env); err == nil {
			t.Fatal("opened under another collection")
		}
		if _, err := OpenRecord(enc, "settings", RecordID(id, "other"), 5, env); err == nil {
			t.Fatal("opened under another record id")
		}
		if _, err := OpenRecord(enc, "settings", rid, 4, env); err == nil {
			t.Fatal("opened under another version")
		}
		env[len(env)-1] ^= 1
		if _, err := OpenRecord(enc, "settings", rid, 5, env); err == nil {
			t.Fatal("tampered ciphertext opened")
		}
	}
	if ChooseCompression(body) != CompressionZstd || ChooseCompression([]byte("short")) != CompressionNone {
		t.Fatal("compression choice")
	}
}

func TestPaddingBuckets(t *testing.T) {
	for n := 0; n < 70000; n += 997 {
		p := Pad(bytes.Repeat([]byte{0}, n))
		if len(p) != BucketSize(n) || len(p) <= n {
			t.Fatalf("n=%d bucket %d", n, len(p))
		}
		u, err := Unpad(p)
		if err != nil || len(u) != n {
			t.Fatalf("unpad n=%d: %v", n, err)
		}
	}
	if _, err := Unpad([]byte{1, 2, 0}); err == nil {
		t.Fatal("bad padding accepted")
	}
}

func TestRecoveryKeyFormat(t *testing.T) {
	k := NewRecoveryKey()
	if len(k) != 39 || strings.Count(k, "-") != 7 {
		t.Fatalf("format %q", k)
	}
	n, err := NormalizeRecoveryKey(strings.ToLower(strings.ReplaceAll(k, "-", " ")))
	if err != nil || n != strings.ReplaceAll(k, "-", "") {
		t.Fatalf("normalize: %q %v", n, err)
	}
	if o, _ := NormalizeRecoveryKey(strings.Repeat("O", 16) + strings.Repeat("l", 16)); o != strings.Repeat("0", 16)+strings.Repeat("1", 16) {
		t.Fatalf("crockford mapping %q", o)
	}
	if _, err := NormalizeRecoveryKey("UUUU"); err == nil {
		t.Fatal("U accepted")
	}
}

func TestRecoveryWrap(t *testing.T) {
	ark := Random(32)
	salt := Random(SaltSize)
	k := NewRecoveryKey()
	r1, err := DeriveRecovery(k, salt, 1, 64*1024) // small limits: speed
	if err != nil {
		t.Fatal(err)
	}
	w, _ := WrapKey(r1.WrapKey, ark, RecoveryWrapLabel, 2, nil)
	r2, _ := DeriveRecovery(strings.ToLower(k), salt, 1, 64*1024)
	got, err := UnwrapKey(r2.WrapKey, w, RecoveryWrapLabel, 2)
	if err != nil || !bytes.Equal(got, ark) {
		t.Fatal("unwrap with same key failed")
	}
	if _, err := UnwrapKey(r2.WrapKey, w, RecoveryWrapLabel, 3); err == nil {
		t.Fatal("unwrapped under another epoch")
	}
	r3, _ := DeriveRecovery(NewRecoveryKey(), salt, 1, 64*1024)
	if _, err := UnwrapKey(r3.WrapKey, w, RecoveryWrapLabel, 2); err == nil {
		t.Fatal("unwrapped with wrong recovery key")
	}
	msg := RecoveryEnrollMessage("s", "a", []byte("c"), []byte("p"), []byte("b"))
	if !ed25519.Verify(r2.AuthPub, msg, ed25519.Sign(r1.AuthPriv, msg)) {
		t.Fatal("recovery auth keys differ")
	}
}

func TestPairingAndSealing(t *testing.T) {
	ePub, ePriv := GenerateBoxKey()
	nPub, nPriv := GenerateBoxKey()
	signPub := Random(32)
	en, nn := Random(32), Random(32)
	s1 := PairingSAS("srv", "pid", ePub[:], nPub[:], signPub, en, nn)
	if len(s1) != 6 || s1 != PairingSAS("srv", "pid", ePub[:], nPub[:], signPub, en, nn) {
		t.Fatal("sas")
	}
	if s1 == PairingSAS("srv", "pid", ePub[:], nPub[:], signPub, en, Random(32)) {
		t.Log("SAS collision with another nonce (1e-6 chance)")
	}
	sealed := SealPairingPayload([]byte("ark"), nPub, ePriv, nil)
	got, err := OpenPairingPayload(sealed, ePub, nPriv)
	if err != nil || string(got) != "ark" {
		t.Fatal("pairing payload")
	}
	otherPub, _ := GenerateBoxKey()
	if _, err := OpenPairingPayload(sealed, otherPub, nPriv); err == nil {
		t.Fatal("opened with the wrong sender key (server-substituted initiator)")
	}
	s := SealToDevice([]byte("k"), nPub)
	if k, err := OpenSealed(s, nPub, nPriv); err != nil || string(k) != "k" {
		t.Fatal("sealed box")
	}
}

func TestDeviceCert(t *testing.T) {
	ark := Random(32)
	c := DeviceCert(ark, []byte("s"), []byte("b"))
	if !VerifyDeviceCert(ark, []byte("s"), []byte("b"), c) || VerifyDeviceCert(Random(32), []byte("s"), []byte("b"), c) ||
		VerifyDeviceCert(ark, []byte("s"), []byte("x"), c) {
		t.Fatal("device cert")
	}
}
