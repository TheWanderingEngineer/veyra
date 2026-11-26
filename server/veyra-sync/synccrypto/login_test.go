package synccrypto

import (
	"bytes"
	"testing"
)

func TestUsernames(t *testing.T) {
	for in, want := range map[string]string{"Alice": "alice", "BOB.smith-2": "bob.smith-2", "a_b": "a_b", "007": "007"} {
		if got, err := NormalizeUsername(in); err != nil || got != want {
			t.Errorf("%q → %q, %v", in, got, err)
		}
	}
	for _, bad := range []string{"", "ab", ".alice", "-a1", "_a1", "alice!", "al ice", "ålice", "a234567890123456789012345678901234", "ALİCE"} {
		if _, err := NormalizeUsername(bad); err == nil {
			t.Errorf("%q accepted", bad)
		}
	}
	if !ValidUsername("alice") || ValidUsername("Alice") {
		t.Error("ValidUsername")
	}
}

func TestPasswords(t *testing.T) {
	// NFC: a decomposed é and the precomposed one derive the same key.
	a, _ := NormalizePassword("café au lait!")
	b, _ := NormalizePassword("café au lait!")
	if !bytes.Equal(a, b) {
		t.Fatal("NFC normalization")
	}
	salt := Random(SaltSize)
	k1, err := DeriveLogin("café au lait!", salt, 1, 64*1024)
	if err != nil {
		t.Fatal(err)
	}
	k2, _ := DeriveLogin("café au lait!", salt, 1, 64*1024)
	k3, _ := DeriveLogin("café au lait?", salt, 1, 64*1024)
	if !bytes.Equal(k1.AuthPub, k2.AuthPub) || bytes.Equal(k1.AuthPub, k3.AuthPub) || bytes.Equal(k1.WrapKey, k1.AuthSeed) {
		t.Fatal("login derivation")
	}
	if _, err := DeriveLogin("x", salt[:8], 1, 64*1024); err == nil {
		t.Fatal("short salt accepted")
	}
	if _, err := NormalizePassword("bad \xff utf8"); err == nil {
		t.Fatal("invalid UTF-8 accepted")
	}
	for pw, ok := range map[string]bool{"short": false, "0123456789": true, "ÄÖÜäöüßéèê": true, "alice.smith": false, "Alice.Smith": false} {
		if err := CheckPassword(pw, "alice.smith"); (err == nil) != ok {
			t.Errorf("CheckPassword(%q) = %v", pw, err)
		}
	}
}

func TestSignedMessagesAreDistinct(t *testing.T) {
	ch, sp, bp := Random(32), Random(32), Random(32)
	msgs := [][]byte{
		LoginEnrollMessage("s", "u", ch, sp, bp),
		RecoveryEnrollUsernameMessage("s", "u", ch, sp, bp),
		RecoveryEnrollMessage("s", "u", ch, sp, bp),
		LoginChangeMessage("s", "u", sp),
		LoginResetMessage("s", "u", sp),
		AccountDeleteMessage("s", "u"),
	}
	for i := range msgs {
		for j := range msgs {
			if i != j && bytes.Equal(msgs[i], msgs[j]) {
				t.Fatalf("messages %d and %d are equal", i, j)
			}
		}
	}
}
