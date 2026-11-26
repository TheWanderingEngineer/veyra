package store

import (
	"bytes"
	"context"
	"database/sql"
	"errors"
	"path/filepath"
	"testing"
	"time"
)

func loginBundle(salt, pub byte) KeyBundle {
	return KeyBundle{Bundle: []byte("bundle"), Epoch: 1, RecoveryKDF: 1, RecoveryOps: 3, RecoveryMem: 1 << 28, Salt: make([]byte, 16), AuthPub: bytes.Repeat([]byte{9}, 32),
		Login: LoginSlot{KDF: 1, Ops: 3, Mem: 1 << 28, Salt: bytes.Repeat([]byte{salt}, 16), AuthPub: bytes.Repeat([]byte{pub}, 32)}}
}

func dev(b byte) NewDevice {
	return NewDevice{Name: "d", Platform: "p", SignPub: bytes.Repeat([]byte{b}, 32), BoxPub: make([]byte, 32)}
}

// A database written by server 0.1.x (schema 1, with an account) migrates to schema 2 and keeps its data.
func TestMigrationFromSchema1(t *testing.T) {
	path := filepath.Join(t.TempDir(), "sync.db")
	db, err := sql.Open("sqlite", dsn(path, false, false))
	if err != nil {
		t.Fatal(err)
	}
	if _, err := db.Exec(migrations[0]); err != nil {
		t.Fatal(err)
	}
	if _, err := db.Exec(`PRAGMA user_version = 1`); err != nil {
		t.Fatal(err)
	}
	if _, err := db.Exec(`INSERT INTO meta(key, value) VALUES('server_id', 'SSSSSSSSSSSSSSSSSSSSSS')`); err != nil {
		t.Fatal(err)
	}
	if _, err := db.Exec(`INSERT INTO accounts(id, created_ms, key_bundle, key_version, key_epoch, recovery_kdf, recovery_ops, recovery_mem, recovery_salt, recovery_auth_pub)
		VALUES('AAAAAAAAAAAAAAAAAAAAAA', 1, x'00', 1, 1, 1, 3, 268435456, x'00', x'00')`); err != nil {
		t.Fatal(err)
	}
	db.Close()

	s, err := Open(path, Options{SkipSynchronousFull: true})
	if err != nil {
		t.Fatal(err)
	}
	defer s.Close()
	var v int
	if err := s.r.QueryRow(`PRAGMA user_version`).Scan(&v); err != nil || v != SchemaVersion() || v != 2 {
		t.Fatalf("schema %d %v", v, err)
	}
	if s.ServerID() != "SSSSSSSSSSSSSSSSSSSSSS" || len(s.Secret()) != 32 {
		t.Fatal("server id or secret")
	}
	accs, err := s.Accounts(context.Background())
	if err != nil || len(accs) != 1 || accs[0].Username != "" {
		t.Fatalf("accounts after migration: %v %v", accs, err)
	}
	if u, err := s.Username(context.Background(), "AAAAAAAAAAAAAAAAAAAAAA"); err != nil || u != "" {
		t.Fatalf("username of a migrated account: %q %v", u, err)
	}
	secret := s.Secret()
	s.Close()
	s2, err := Open(path, Options{SkipSynchronousFull: true})
	if err != nil {
		t.Fatal(err)
	}
	defer s2.Close()
	if !bytes.Equal(s2.Secret(), secret) {
		t.Fatal("secret changed on reopen")
	}
}

func TestRegisterAndLookup(t *testing.T) {
	s, c, _ := open(t)
	ctx := context.Background()
	acc, devID, err := s.Register(ctx, "alice", false, "", dev(1), loginBundle(1, 2))
	if err != nil {
		t.Fatal(err)
	}
	if d, _ := s.GetDevice(ctx, devID); d.EnrolledVia != "register" {
		t.Fatalf("via %q", d.EnrolledVia)
	}
	if _, _, err := s.Register(ctx, "alice", false, "", dev(3), loginBundle(3, 4)); !errors.Is(err, ErrUsernameTaken) {
		t.Fatalf("duplicate: %v", err)
	}
	if _, _, err := s.Register(ctx, "bob", false, "", dev(1), loginBundle(5, 6)); !errors.Is(err, ErrDuplicateKey) {
		t.Fatalf("duplicate device key: %v", err)
	}
	if n, _ := s.Accounts(ctx); len(n) != 1 {
		t.Fatalf("a failed registration left an account: %v", n)
	}
	l, err := s.LoginByUsername(ctx, "alice")
	if err != nil || l.AccountID != acc || !bytes.Equal(l.Login.AuthPub, bytes.Repeat([]byte{2}, 32)) || l.Login.Ops != 3 || l.Recovery.Mem != 1<<28 {
		t.Fatalf("lookup: %+v %v", l, err)
	}
	if _, err := s.LoginByUsername(ctx, "nobody"); !errors.Is(err, ErrAccountMissing) {
		t.Fatalf("unknown: %v", err)
	}

	// Token mode: the setup token is required and consumed.
	if _, _, err := s.Register(ctx, "carol", true, "nope", dev(7), loginBundle(7, 8)); !errors.Is(err, ErrInvalidToken) {
		t.Fatalf("bad token: %v", err)
	}
	tok, _, _ := s.CreateSetupToken(ctx, time.Hour, "")
	if _, _, err := s.Register(ctx, "carol", true, tok, dev(7), loginBundle(7, 8)); err != nil {
		t.Fatal(err)
	}
	if _, _, err := s.Register(ctx, "dave", true, tok, dev(9), loginBundle(9, 10)); !errors.Is(err, ErrInvalidToken) {
		t.Fatalf("token reused: %v", err)
	}
	_ = c

	// PutKeys sees the stored slots and can veto.
	var seen *CurrentKeys
	veto := errors.New("veto")
	if _, err := s.PutKeys(ctx, acc, 1, loginBundle(11, 12), nil, func(ck *CurrentKeys) error { seen = ck; return veto }); !errors.Is(err, veto) {
		t.Fatalf("veto: %v", err)
	}
	if seen == nil || seen.Username != "alice" || !bytes.Equal(seen.Login.AuthPub, bytes.Repeat([]byte{2}, 32)) || !bytes.Equal(seen.RecoveryAuthPub, bytes.Repeat([]byte{9}, 32)) {
		t.Fatalf("current keys: %+v", seen)
	}
	if ver, err := s.PutKeys(ctx, acc, 1, loginBundle(11, 12), nil, nil); err != nil || ver != 2 {
		t.Fatalf("put: %v", err)
	}
	if l, _ := s.LoginByUsername(ctx, "alice"); !bytes.Equal(l.Login.Salt, bytes.Repeat([]byte{11}, 16)) {
		t.Fatal("login slot not updated")
	}

	// FindAccount: username, account ID, ambiguity.
	if id, err := s.FindAccount(ctx, "alice"); err != nil || id != acc {
		t.Fatalf("find by username: %v", err)
	}
	if id, err := s.FindAccount(ctx, acc); err != nil || id != acc {
		t.Fatalf("find by id: %v", err)
	}
	// An account whose ID is also a valid username of another account.
	const lowerID = "abcdefghijklmnopqrstuv"
	if _, err := s.w.Exec(`INSERT INTO accounts(id, created_ms, key_bundle, key_version, key_epoch, recovery_kdf, recovery_ops, recovery_mem, recovery_salt, recovery_auth_pub)
		VALUES(?, 1, x'00', 1, 1, 1, 3, 268435456, x'00', x'00')`, lowerID); err != nil {
		t.Fatal(err)
	}
	if _, _, err := s.Register(ctx, lowerID, false, "", dev(13), loginBundle(13, 14)); err != nil {
		t.Fatal(err)
	}
	if _, err := s.FindAccount(ctx, lowerID); !errors.Is(err, ErrAmbiguous) {
		t.Fatalf("ambiguous find: %v", err)
	}
	if _, err := s.FindAccount(ctx, "nobody"); !errors.Is(err, ErrAccountMissing) {
		t.Fatalf("find unknown: %v", err)
	}
	if err := s.DeleteAccount(ctx, acc); err != nil {
		t.Fatal(err)
	}
	if _, err := s.LoginByUsername(ctx, "alice"); !errors.Is(err, ErrAccountMissing) {
		t.Fatal("deleted account still found")
	}
	if _, _, err := s.Register(ctx, "alice", false, "", dev(15), loginBundle(15, 16)); err != nil {
		t.Fatalf("username not freed: %v", err)
	}
}
