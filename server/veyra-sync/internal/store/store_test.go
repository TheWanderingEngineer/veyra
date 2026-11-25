package store

import (
	"context"
	"database/sql"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"testing"
	"time"
)

type clock struct{ t time.Time }

func (c *clock) now() time.Time { return c.t }

func open(t *testing.T) (*Store, *clock, string) {
	t.Helper()
	c := &clock{t: time.Date(2026, 11, 26, 12, 0, 0, 0, time.UTC)}
	path := filepath.Join(t.TempDir(), "sync.db")
	s, err := Open(path, Options{Now: c.now, SkipSynchronousFull: true})
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { s.Close() })
	return s, c, path
}

func account(t *testing.T, s *Store) (string, string) {
	t.Helper()
	ctx := context.Background()
	tok, _, err := s.CreateSetupToken(ctx, time.Hour, "")
	if err != nil {
		t.Fatal(err)
	}
	kb := KeyBundle{Bundle: []byte("bundle"), Epoch: 1, RecoveryKDF: 1, RecoveryOps: 3, RecoveryMem: 1 << 28, Salt: make([]byte, 16), AuthPub: make([]byte, 32)}
	sign := make([]byte, 32)
	copy(sign, NewID())
	acc, dev, err := s.EnrollFirst(ctx, tok, NewDevice{Name: "d", Platform: "p", SignPub: sign, BoxPub: make([]byte, 32)}, kb)
	if err != nil {
		t.Fatal(err)
	}
	return acc, dev
}

func op(id byte, rid string, expected uint64, payload string, deleted bool) WriteOp {
	o := make([]byte, 16)
	o[0] = id
	o[1] = byte(len(rid))
	copy(o[2:], rid)
	return WriteOp{OpID: o, RecordID: rid, ExpectedVersion: expected, Payload: []byte(payload), Deleted: deleted}
}

func TestMigrationsAndNewerSchema(t *testing.T) {
	s, _, path := open(t)
	if s.ServerID() == "" || len(s.ServerID()) != 22 {
		t.Fatalf("server id %q", s.ServerID())
	}
	id := s.ServerID()
	s.Close()
	s2, err := Open(path, Options{SkipSynchronousFull: true})
	if err != nil || s2.ServerID() != id {
		t.Fatalf("reopen: %v (server id stable: %v)", err, s2 != nil && s2.ServerID() == id)
	}
	s2.Close()
	// A database from a newer server is refused (SRV-015).
	db, _ := sql.Open("sqlite", "file:"+filepath.ToSlash(path))
	if _, err := db.Exec(fmt.Sprintf("PRAGMA user_version = %d", SchemaVersion()+1)); err != nil {
		t.Fatal(err)
	}
	db.Close()
	if _, err := Open(path, Options{}); !errors.Is(err, ErrSchemaTooNew) {
		t.Fatalf("newer schema: %v", err)
	}
}

func TestSetupTokenSingleUseAndExpiry(t *testing.T) {
	s, c, _ := open(t)
	ctx := context.Background()
	tok, _, _ := s.CreateSetupToken(ctx, time.Hour, "")
	kb := KeyBundle{Bundle: []byte("b"), Epoch: 1, Salt: make([]byte, 16), AuthPub: make([]byte, 32)}
	if _, _, err := s.EnrollFirst(ctx, tok, NewDevice{Name: "a", SignPub: []byte("1"), BoxPub: []byte("1")}, kb); err != nil {
		t.Fatal(err)
	}
	if _, _, err := s.EnrollFirst(ctx, tok, NewDevice{Name: "a", SignPub: []byte("2"), BoxPub: []byte("2")}, kb); !errors.Is(err, ErrInvalidToken) {
		t.Fatalf("reuse: %v", err)
	}
	tok2, _, _ := s.CreateSetupToken(ctx, time.Hour, "")
	c.t = c.t.Add(2 * time.Hour)
	if _, _, err := s.EnrollFirst(ctx, tok2, NewDevice{Name: "a", SignPub: []byte("3"), BoxPub: []byte("3")}, kb); !errors.Is(err, ErrInvalidToken) {
		t.Fatalf("expired: %v", err)
	}
}

func TestBatchCASSequencesAndQuota(t *testing.T) {
	s, _, _ := open(t)
	ctx := context.Background()
	acc, _ := account(t, s)
	lim := BatchLimits{MaxRecordBytes: 100, MaxCollections: 2, QuotaBytes: 50, QuotaRecords: 3}
	res, head, err := s.ApplyBatch(ctx, acc, "c", []WriteOp{op(1, "r1", 0, "aaaa", false), op(2, "r1", 1, "bbbb", false), op(3, "r2", 5, "x", false)}, lim)
	if err != nil {
		t.Fatal(err)
	}
	if res[0].Status != Applied || res[1].Status != Applied || res[1].Version != 2 || res[2].Status != Conflict || res[2].Current != nil || head != 2 {
		t.Fatalf("results %+v head %d", res, head)
	}
	// Conflict carries the current record.
	res, _, _ = s.ApplyBatch(ctx, acc, "c", []WriteOp{op(4, "r1", 1, "cccc", false)}, lim)
	if res[0].Status != Conflict || res[0].Current == nil || string(res[0].Current.Payload) != "bbbb" || res[0].Current.Version != 2 {
		t.Fatalf("conflict %+v", res[0])
	}
	// Replay.
	res, head, _ = s.ApplyBatch(ctx, acc, "c", []WriteOp{op(2, "r1", 1, "bbbb", false)}, lim)
	if res[0].Status != Applied || !res[0].Replayed || head != 2 {
		t.Fatalf("replay %+v head %d", res[0], head)
	}
	// Quota: bytes and record count.
	res, _, _ = s.ApplyBatch(ctx, acc, "c", []WriteOp{op(5, "big", 0, string(make([]byte, 60)), false)}, lim)
	if res[0].Status != Rejected || res[0].Error != "quota_exceeded" {
		t.Fatalf("quota %+v", res[0])
	}
	res, _, _ = s.ApplyBatch(ctx, acc, "c", []WriteOp{op(6, "r3", 0, "1", false), op(7, "r4", 0, "1", false), op(8, "r5", 0, "1", false)}, lim)
	if res[0].Status != Applied || res[1].Status != Applied || res[2].Status != Rejected {
		t.Fatalf("record quota %+v", res)
	}
	// Collections limit.
	if _, _, err := s.ApplyBatch(ctx, acc, "d", []WriteOp{op(9, "r", 0, "1", false)}, lim); err != nil {
		t.Fatal(err)
	}
	if _, _, err := s.ApplyBatch(ctx, acc, "e", []WriteOp{op(10, "r", 0, "1", false)}, lim); !errors.Is(err, ErrTooMany) {
		t.Fatalf("collections limit: %v", err)
	}
	// Paging.
	recs, h, more, err := s.Changes(ctx, acc, "c", 0, 2)
	if err != nil || len(recs) != 2 || !more || h.Seq != 4 || recs[0].Seq >= recs[1].Seq {
		t.Fatalf("page 1: %v %v %v %v", recs, h, more, err)
	}
	recs, _, more, _ = s.Changes(ctx, acc, "c", recs[1].Seq, 2)
	if len(recs) != 1 || more {
		t.Fatalf("page 2: %v %v", recs, more)
	}
}

func TestCompactionAndReset(t *testing.T) {
	s, c, _ := open(t)
	ctx := context.Background()
	acc, _ := account(t, s)
	s.ApplyBatch(ctx, acc, "c", []WriteOp{op(1, "a", 0, "1", false), op(2, "b", 0, "1", false)}, BatchLimits{})
	s.ApplyBatch(ctx, acc, "c", []WriteOp{op(3, "a", 1, "t", true)}, BatchLimits{})
	exp := op(4, "msg", 0, "m", false)
	exp.TTLSeconds = 3600
	s.ApplyBatch(ctx, acc, "send_tab", []WriteOp{exp}, BatchLimits{})
	st, err := s.Compact(ctx, 120*24*time.Hour, 30*24*time.Hour)
	if err != nil || st.Tombstones != 0 {
		t.Fatalf("early compact %+v %v", st, err)
	}
	c.t = c.t.Add(2 * time.Hour) // message expired, tombstone not yet
	st, _ = s.Compact(ctx, 120*24*time.Hour, 30*24*time.Hour)
	if st.Tombstones != 1 {
		t.Fatalf("expired message: %+v", st)
	}
	c.t = c.t.Add(121 * 24 * time.Hour)
	st, _ = s.Compact(ctx, 120*24*time.Hour, 30*24*time.Hour)
	if st.Tombstones != 1 || st.Ops != 4 {
		t.Fatalf("tombstone compaction: %+v", st)
	}
	cols, _ := s.Collections(ctx, acc)
	for _, col := range cols {
		if col.Name == "c" && (col.PurgedSeq != 3 || col.Records != 1) {
			t.Fatalf("collection after compaction: %+v", col)
		}
	}
	if _, _, _, err := s.Changes(ctx, acc, "c", 2, 10); !errors.Is(err, ErrResync) {
		t.Fatalf("old cursor: %v", err)
	}
	if _, _, _, err := s.Changes(ctx, acc, "c", 3, 10); err != nil {
		t.Fatalf("cursor at horizon: %v", err)
	}
	col, err := s.ResetCollection(ctx, acc, "c")
	if err != nil || col.PurgedSeq != col.Seq || col.Records != 0 {
		t.Fatalf("reset %+v %v", col, err)
	}
}

func TestBackupVerifyRotate(t *testing.T) {
	s, c, path := open(t)
	ctx := context.Background()
	acc, dev := account(t, s)
	s.ApplyBatch(ctx, acc, "c", []WriteOp{op(1, "a", 0, "payload", false)}, BatchLimits{})
	dir := filepath.Join(filepath.Dir(path), "backups")
	var last string
	for i := 0; i < 4; i++ {
		p, err := s.Backup(ctx, dir, 3)
		if err != nil {
			t.Fatal(err)
		}
		last = p
		c.t = c.t.Add(time.Hour)
	}
	files, _ := ListBackups(dir)
	if len(files) != 3 || files[0] != last {
		t.Fatalf("rotation: %v", files)
	}
	// Restore drill: the snapshot opens as a database with the same data.
	r, err := Open(last, Options{SkipSynchronousFull: true})
	if err != nil {
		t.Fatal(err)
	}
	defer r.Close()
	recs, _, _, err := r.Changes(ctx, acc, "c", 0, 10)
	if err != nil || len(recs) != 1 || string(recs[0].Payload) != "payload" || r.ServerID() != s.ServerID() {
		t.Fatalf("restored: %v %v", recs, err)
	}
	if d, err := r.GetDevice(ctx, dev); err != nil || d.AccountID != acc {
		t.Fatalf("restored device: %v", err)
	}
	// A damaged file fails verification.
	bad := filepath.Join(dir, "broken.db")
	os.WriteFile(bad, []byte("not a database"), 0o600)
	if err := VerifyFile(ctx, bad); err == nil {
		t.Fatal("garbage verified")
	}
}

func TestRevocationAndTokens(t *testing.T) {
	s, c, _ := open(t)
	ctx := context.Background()
	acc, dev := account(t, s)
	tok, _, _ := s.CreateToken(ctx, dev, time.Hour)
	ti, err := s.LookupToken(ctx, tok)
	if err != nil || ti.Device.ID != dev || ti.Device.AccountID != acc {
		t.Fatalf("lookup: %v", err)
	}
	if _, err := s.RevokeDevice(ctx, "other-account-id-xxxxx", dev); !errors.Is(err, ErrNotFound) {
		t.Fatalf("revoke from another account: %v", err)
	}
	d, err := s.RevokeDevice(ctx, acc, dev)
	if err != nil || !d.Revoked() {
		t.Fatalf("revoke: %v", err)
	}
	if ti, err := s.LookupToken(ctx, tok); err != nil || !ti.Device.Revoked() {
		t.Fatalf("token after revoke must resolve to a revoked device: %v", err)
	}
	c.t = c.t.Add(time.Minute)
	if err := s.DeleteAccount(ctx, acc); err != nil {
		t.Fatal(err)
	}
	if ds, _ := s.ListDevices(ctx, ""); len(ds) != 0 {
		t.Fatalf("devices after account delete: %d", len(ds))
	}
	if err := s.Vacuum(ctx); err != nil {
		t.Fatalf("vacuum: %v", err)
	}
	if err := s.Verify(ctx); err != nil {
		t.Fatal(err)
	}
}
