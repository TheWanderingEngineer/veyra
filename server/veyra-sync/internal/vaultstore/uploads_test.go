package vaultstore

import (
	"bytes"
	"database/sql"
	"os"
	"path/filepath"
	"sync"
	"syscall"
	"testing"
	"time"

	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/vaultcrypto"
)

func TestUploadIdempotencyAndErrors(t *testing.T) {
	e := newEnv(t, nil)
	b := newBlob(2*vaultcrypto.ChunkSize + 5)
	st := e.create(b, AreaVault)
	if st.State != UploadUploading || st.ReceivedCount != 0 || len(st.Received) != 1 {
		t.Fatalf("status %+v", st)
	}
	if !exists(e.s.partPath(AreaVault, b.id)) {
		t.Fatal("no preallocated .part")
	}
	if fi, _ := os.Stat(e.s.partPath(AreaVault, b.id)); fi.Size() != int64(b.cipher()) {
		t.Fatalf("preallocated %d, want %d", fi.Size(), b.cipher())
	}
	// Same request again: resume.
	if st := e.create(b, AreaVault); st.State != UploadUploading {
		t.Fatal("repeat create")
	}
	if _, err := e.s.CreateUpload(ctx, acc, b.id, AreaVault, b.cipher(), b.count()+1); CodeOf(err) != "bad_request" {
		t.Fatalf("bad geometry: %v", err)
	}
	if _, err := e.s.CreateUpload(ctx, acc, b.id, AreaStash, b.cipher(), b.count()); CodeOf(err) != "upload_mismatch" {
		t.Fatalf("area mismatch: %v", err)
	}
	other := newBlob(10)
	if _, err := e.s.CreateUpload(ctx, acc, b.id, AreaVault, other.cipher(), other.count()); CodeOf(err) != "upload_mismatch" {
		t.Fatalf("size mismatch: %v", err)
	}
	if _, err := e.s.CreateUpload(ctx, acc2, b.id, AreaVault, b.cipher(), b.count()); CodeOf(err) != "upload_mismatch" {
		t.Fatalf("other account: %v", err)
	}
	// Chunk errors.
	c0 := b.chunks[0]
	if _, err := e.s.PutChunk(ctx, acc, b.id, 0, int64(len(c0)-1), vaultcrypto.ChunkSHA256(c0), bytes.NewReader(c0)); CodeOf(err) != "bad_chunk_length" {
		t.Fatalf("length: %v", err)
	}
	if _, err := e.s.PutChunk(ctx, acc, b.id, 2, int64(len(c0)), vaultcrypto.ChunkSHA256(c0), bytes.NewReader(c0)); CodeOf(err) != "bad_chunk_length" {
		t.Fatalf("last chunk length: %v", err)
	}
	if _, err := e.s.PutChunk(ctx, acc, b.id, 3, 297, vaultcrypto.ChunkSHA256(c0), bytes.NewReader(c0)); CodeOf(err) != "bad_request" {
		t.Fatalf("index: %v", err)
	}
	wrong := vaultcrypto.ChunkSHA256(b.chunks[1])
	if _, err := e.s.PutChunk(ctx, acc, b.id, 0, int64(len(c0)), wrong, bytes.NewReader(c0)); CodeOf(err) != "chunk_hash_mismatch" {
		t.Fatalf("hash: %v", err)
	}
	if _, err := e.s.PutChunk(ctx, acc, b.id, 0, int64(len(c0)), vaultcrypto.ChunkSHA256(c0), bytes.NewReader(c0[:100])); CodeOf(err) != "bad_chunk_length" {
		t.Fatalf("short body: %v", err)
	}
	if _, err := e.s.Commit(ctx, acc, dev, b.id, b.manifest(), nil, nil); CodeOf(err) != "chunks_missing" {
		t.Fatalf("commit early: %v", err)
	}
	ack, err := e.put(b, 0)
	if err != nil || ack.Replayed || ack.ReceivedCount != 1 {
		t.Fatalf("put 0: %+v %v", ack, err)
	}
	if ack, err := e.put(b, 0); err != nil || !ack.Replayed {
		t.Fatalf("repeat: %+v %v", ack, err)
	}
	if _, err := e.s.PutChunk(ctx, acc, b.id, 0, int64(len(c0)), wrong, bytes.NewReader(c0)); CodeOf(err) != "chunk_mismatch" {
		t.Fatalf("different hash for a received chunk: %v", err)
	}
	st, _ = e.s.GetUpload(ctx, acc, b.id)
	if st.ReceivedCount != 1 || st.Received[0] != 1 {
		t.Fatalf("bitmap %+v", st)
	}
	e.put(b, 1)
	e.put(b, 2)
	if _, err := e.s.Commit(ctx, acc, dev, b.id, vaultcrypto.Random(32), nil, nil); CodeOf(err) != "manifest_mismatch" {
		t.Fatalf("manifest: %v", err)
	}
	if _, err := e.s.Commit(ctx, acc, dev, b.id, b.manifest(), nil, nil); err != nil {
		t.Fatal(err)
	}
	if exists(e.s.partPath(AreaVault, b.id)) || !exists(e.s.finalPath(AreaVault, b.id)) {
		t.Fatal("not moved into place")
	}
	if !bytes.Equal(e.readAll(b), b.bytes()) {
		t.Fatal("stored bytes differ")
	}
	if st := e.create(b, AreaVault); st.State != UploadCommitted {
		t.Fatal("create of a committed content")
	}
	if _, err := e.put(b, 0); CodeOf(err) != "upload_committed" {
		t.Fatalf("put after commit: %v", err)
	}
	if _, err := e.s.AbortUpload(ctx, acc, b.id); CodeOf(err) != "upload_committed" {
		t.Fatalf("abort committed: %v", err)
	}
	// Commit again (lost answer): idempotent.
	if _, err := e.s.Commit(ctx, acc, dev, b.id, b.manifest(), nil, nil); err != nil {
		t.Fatal(err)
	}
	// Abort of an open upload removes it and its reservation.
	a := newBlob(1000)
	e.create(a, AreaVault)
	before := e.used()
	if st, err := e.s.AbortUpload(ctx, acc, a.id); err != nil || st.State != UploadAborted {
		t.Fatal(err)
	}
	if exists(e.s.partPath(AreaVault, a.id)) || e.used() != before-int64(a.cipher()) {
		t.Fatal("abort left the file or the reservation")
	}
	if _, err := e.s.GetUpload(ctx, acc, a.id); err != ErrNotFound {
		t.Fatal("aborted upload still there")
	}
}

func TestLimitsQuotaAndReserve(t *testing.T) {
	e := newEnv(t, func(l *Limits) {
		l.Reserve = 1 << 20
		l.AccountQuota = 3 << 20
		l.MaxOpenUploads = 2
		l.MaxStashItemBytes = 1 << 20
		l.StashQuota = 2 << 20
	})
	e.disk.free = 10 << 20
	a, b, c := newBlob(1<<20), newBlob(1<<20), newBlob(1<<20)
	e.create(a, AreaVault)
	e.create(b, AreaVault)
	if _, err := e.s.CreateUpload(ctx, acc, c.id, AreaVault, c.cipher(), c.count()); CodeOf(err) != "too_many_uploads" {
		t.Fatalf("open uploads: %v", err)
	}
	e.s.AbortUpload(ctx, acc, b.id)
	// Quota: 3 MiB, one 1 MiB+ upload reserved; a 2 MiB one does not fit.
	big := newBlob(2 << 20)
	if _, err := e.s.CreateUpload(ctx, acc, big.id, AreaVault, big.cipher(), big.count()); CodeOf(err) != "quota_exceeded" {
		t.Fatalf("quota: %v", err)
	}
	// Disk: free 1.5 MiB with a 1 MiB reserve.
	e.disk.free = 3 << 19
	if _, err := e.s.CreateUpload(ctx, acc, c.id, AreaVault, c.cipher(), c.count()); CodeOf(err) != "insufficient_storage" {
		t.Fatalf("disk reserve: %v", err)
	}
	u, _ := e.s.Usage(ctx, acc)
	if u.Reserve != 1<<20 || u.Available != (3<<19)-(1<<20) || u.UploadsBytes != a.cipher() || u.Capacity != u.UsedBytes+u.Available {
		t.Fatalf("usage %+v", u)
	}
	// Stash item size limit.
	e.disk.free = 100 << 20
	s := newBlob(1<<20 + 65536) // the server sees sizes at 64 KiB granularity
	if _, err := e.s.CreateUpload(ctx, acc, s.id, AreaStash, s.cipher(), s.count()); CodeOf(err) != "request_too_large" {
		t.Fatalf("stash item size: %v", err)
	}
	// Auto reserve: max(50 GiB, 5 %).
	e.s.lim.Reserve = -1
	if e.s.reserve(837e9) != 50<<30 || e.s.reserve(2000<<30) != 100<<30 {
		t.Fatal("auto reserve")
	}
}

func TestNoSpaceAtPreallocAndWrite(t *testing.T) {
	e := newEnv(t, nil)
	b := newBlob(100)
	e.fail.set("upload.prealloc", syscall.ENOSPC)
	if _, err := e.s.CreateUpload(ctx, acc, b.id, AreaVault, b.cipher(), b.count()); CodeOf(err) != "insufficient_storage" {
		t.Fatalf("prealloc: %v", err)
	}
	if _, err := e.s.GetUpload(ctx, acc, b.id); err != ErrNotFound || e.used() != 0 {
		t.Fatal("failed create left a row or a reservation")
	}
	e.fail.clear()
	e.create(b, AreaVault)
	e.fail.set("chunk.write", syscall.ENOSPC)
	if _, err := e.put(b, 0); !IsNoSpace(err) {
		t.Fatalf("write: %v", err)
	}
	e.fail.clear()
	if st, _ := e.s.GetUpload(ctx, acc, b.id); st.ReceivedCount != 0 {
		t.Fatal("chunk recorded after ENOSPC")
	}
	e.putAll(b)
}

func TestConcurrentChunkPuts(t *testing.T) {
	e := newEnv(t, nil)
	b := newBlob(5*vaultcrypto.ChunkSize + 77)
	e.create(b, AreaVault)
	var wg sync.WaitGroup
	errs := make(chan error, 32)
	replays := make(chan bool, 32)
	for round := 0; round < 2; round++ { // every index twice at the same time
		for i := range b.chunks {
			wg.Add(1)
			go func(i uint32) {
				defer wg.Done()
				ack, err := e.put(b, i)
				if err != nil {
					errs <- err
					return
				}
				replays <- ack.Replayed
			}(uint32(i))
		}
	}
	wg.Wait()
	close(errs)
	close(replays)
	for err := range errs {
		t.Fatal(err)
	}
	n := 0
	for r := range replays {
		if r {
			n++
		}
	}
	if n != len(b.chunks) {
		t.Fatalf("%d replays, want %d", n, len(b.chunks))
	}
	if _, err := e.s.Commit(ctx, acc, dev, b.id, b.manifest(), nil, nil); err != nil {
		t.Fatal(err)
	}
	if !bytes.Equal(e.readAll(b), b.bytes()) {
		t.Fatal("bytes differ after concurrent puts")
	}
}

// The crash points of §10.2: every interruption leaves a state from which a retry or the startup
// reconciliation gets to a committed, readable content (or an untouched upload).
func TestCrashOrderAndReconcile(t *testing.T) {
	e := newEnv(t, nil)
	b := newBlob(vaultcrypto.ChunkSize + 9)
	e.create(b, AreaVault)

	// Crash after the write, before fdatasync / before the record: the chunk is not recorded; resending works.
	for _, p := range []string{"chunk.sync", "chunk.record"} {
		e.fail.set(p, errCrash)
		if _, err := e.put(b, 0); err != errCrash {
			t.Fatalf("%s: %v", p, err)
		}
		e.reopen()
		if st, _ := e.s.GetUpload(ctx, acc, b.id); st.ReceivedCount != 0 {
			t.Fatalf("%s: chunk recorded", p)
		}
	}
	e.putAll(b)

	// Crash before the commit transaction: still uploading; commit again.
	e.fail.set("commit.tx", errCrash)
	if _, err := e.s.Commit(ctx, acc, dev, b.id, b.manifest(), nil, nil); err != errCrash {
		t.Fatalf("commit.tx: %v", err)
	}
	e.reopen()
	if c := e.content(b.id); c.State != StateUploading {
		t.Fatal("committed despite the crash")
	}
	// Crash after the transaction, before the rename: committed, readable from the .part; the restart renames.
	e.fail.set("commit.rename", errCrash)
	if _, err := e.s.Commit(ctx, acc, dev, b.id, b.manifest(), nil, nil); err != nil {
		t.Fatal(err)
	}
	if c := e.content(b.id); c.State != StateCommitted || exists(e.s.finalPath(AreaVault, b.id)) {
		t.Fatal("state after crash before rename")
	}
	if !bytes.Equal(e.readAll(b), b.bytes()) {
		t.Fatal("not readable from .part")
	}
	rep := e.reopen()
	if rep.Renamed != 1 || !exists(e.s.finalPath(AreaVault, b.id)) || exists(e.s.partPath(AreaVault, b.id)) {
		t.Fatalf("reconcile %+v", rep)
	}
	if !bytes.Equal(e.readAll(b), b.bytes()) {
		t.Fatal("not readable after reconcile")
	}

	// Crash after the rename, before the directory fsync: nothing to do (file in place).
	c := newBlob(50)
	e.create(c, AreaVault)
	e.putAll(c)
	e.fail.set("commit.syncdir", errCrash)
	if _, err := e.s.Commit(ctx, acc, dev, c.id, c.manifest(), nil, nil); err != nil {
		t.Fatal(err)
	}
	if rep := e.reopen(); rep.Renamed != 0 || rep.MarkedDamaged != 0 {
		t.Fatalf("reconcile after syncdir crash %+v", rep)
	}

	// A committed content with neither file is damaged; stray .part / .reloc files are removed.
	os.Remove(e.s.finalPath(AreaVault, c.id))
	stray := filepath.Join(e.opt.VaultDir, "uploads", vaultcrypto.IDHex(id())+".part")
	os.WriteFile(stray, []byte("x"), 0o600)
	os.WriteFile(filepath.Join(e.opt.VaultDir, "uploads", vaultcrypto.IDHex(id())+".reloc"), []byte("x"), 0o600)
	orphan := e.s.finalPath(AreaVault, id())
	os.MkdirAll(filepath.Dir(orphan), 0o700)
	os.WriteFile(orphan, []byte("x"), 0o600)
	rep = e.reopen()
	if rep.MarkedDamaged != 1 || rep.StrayParts != 2 || rep.Orphans != 1 || exists(stray) || !exists(orphan) {
		t.Fatalf("reconcile %+v", rep)
	}
	if e.content(c.id).State != StateDamaged {
		t.Fatal("not damaged")
	}
	if r, err := e.s.Reconcile(ctx, true); err != nil || r.Orphans != 1 || exists(orphan) {
		t.Fatalf("reconcile --fix %+v %v", r, err)
	}
}

func TestCommitWithFailingAttach(t *testing.T) {
	e := newEnv(t, nil)
	folder := id()
	e.mustApply(createOp(folder, "", true, ""))
	holder := createOp(id(), folder, false, "")
	e.mustApply(holder)
	b := newBlob(10)
	e.create(b, AreaVault)
	e.putAll(b)
	op := createOp(id(), folder, false, b.id)
	op.NameTag = holder.NameTag
	res, err := e.s.Commit(ctx, acc, dev, b.id, b.manifest(), &op, nil)
	if err != nil {
		t.Fatal(err)
	}
	if res.NodeResult.Status != Conflict || res.NodeResult.Error != "name_taken" || res.NodeResult.ExistingNodeID != holder.NodeID {
		t.Fatalf("attach result %+v", res.NodeResult)
	}
	if res.Content.State != StateCommitted {
		t.Fatal("content not committed after a failed attach")
	}
	op.OpID, op.NameTag = opID(), tag()
	if r := e.one(op); r.Status != Applied || r.Node.ContentID != b.id {
		t.Fatalf("create after commit %+v", r)
	}
	if e.used() != int64(b.cipher()) {
		t.Fatalf("used %d, want %d", e.used(), b.cipher())
	}
}

func TestUploadExpiryAndDeadContents(t *testing.T) {
	e := newEnv(t, nil)
	idle := newBlob(10)
	e.create(idle, AreaVault)
	e.clock.advance(49 * time.Hour)
	if n, _, err := e.s.ExpireUploads(ctx); err != nil || n != 1 || exists(e.s.partPath(AreaVault, idle.id)) {
		t.Fatalf("upload expiry: %d %v", n, err)
	}
	// A purged file's content: dead after the 24 h unreferenced grace, deleted 7 days later.
	b := newBlob(10)
	e.upload(b, AreaVault)
	n := e.mustApply(createOp(id(), "", false, b.id))
	n = e.mustApply(update(n, func(o *NodeOp) { o.Trashed = true }))
	e.mustApply(NodeOp{OpID: opID(), Kind: OpPurge, NodeID: n.NodeID, ExpectedVersion: n.Version})
	if e.used() != 0 {
		t.Fatalf("used %d after purge", e.used())
	}
	if m, d, _, _ := e.s.CollectDead(ctx, false); m != 0 || d != 0 {
		t.Fatal("collected inside the grace")
	}
	e.clock.advance(25 * time.Hour)
	if m, _, _, _ := e.s.CollectDead(ctx, false); m != 1 || e.content(b.id).State != StateDead {
		t.Fatal("not marked dead")
	}
	e.clock.advance(6 * 24 * time.Hour)
	if _, d, _, _ := e.s.CollectDead(ctx, false); d != 0 {
		t.Fatal("deleted inside the dead grace")
	}
	// Referenced again while dead (a copy from a snapshot restore): revived.
	e.mustApply(createOp(id(), "", false, b.id))
	if e.content(b.id).State != StateCommitted {
		t.Fatal("not revived")
	}
	c := newBlob(10)
	e.upload(c, AreaVault)
	e.clock.advance(25 * time.Hour)
	e.s.CollectDead(ctx, false)
	e.clock.advance(8 * 24 * time.Hour)
	if _, d, _, _ := e.s.CollectDead(ctx, false); d != 1 || exists(e.s.finalPath(AreaVault, c.id)) || e.content(c.id) != nil {
		t.Fatal("dead content not deleted after the grace")
	}
	// gc --now deletes dead contents at once.
	x := newBlob(10)
	e.upload(x, AreaVault)
	e.clock.advance(25 * time.Hour)
	if _, d, _, _ := e.s.CollectDead(ctx, true); d != 1 {
		t.Fatal("--now")
	}
}

func TestScrubFlagsFlippedByte(t *testing.T) {
	e := newEnv(t, nil)
	b := newBlob(vaultcrypto.ChunkSize + 1000)
	e.upload(b, AreaVault)
	n := e.mustApply(createOp(id(), "", false, b.id))
	if r, err := e.s.Scrub(ctx, ScrubOptions{}); err != nil || r.Checked != 1 || r.Damaged != 0 {
		t.Fatalf("clean scrub %+v %v", r, err)
	}
	p := e.s.finalPath(AreaVault, b.id)
	f, _ := os.OpenFile(p, os.O_RDWR, 0)
	f.WriteAt([]byte{b.chunks[1][10] ^ 0x40}, vaultcrypto.ChunkStride+10)
	f.Close()
	if r, err := e.s.Scrub(ctx, ScrubOptions{}); err != nil || r.Damaged != 1 {
		t.Fatalf("scrub %+v %v", r, err)
	}
	if dn := e.node(n.NodeID); !dn.Damaged || dn.Seq <= n.Seq || dn.Version != n.Version || e.content(b.id).State != StateDamaged {
		t.Fatal("damage not reported (or not moved to the feed head)")
	}
	if u, _ := e.s.Usage(ctx, acc); u.Damaged != 1 {
		t.Fatal("usage does not count damaged")
	}
}

// The container's root is read-only without /tmp: SQLite must never need a temp file.
func TestTempStoreInMemory(t *testing.T) {
	e := newEnv(t, nil)
	for _, db := range []*sql.DB{e.s.w, e.s.r} {
		var v int
		if err := db.QueryRow(`PRAGMA temp_store`).Scan(&v); err != nil || v != 2 {
			t.Fatalf("temp_store %d %v", v, err)
		}
	}
}

func TestSchemaTooNew(t *testing.T) {
	e := newEnv(t, nil)
	e.s.Close()
	db, _ := sql.Open("sqlite", e.s.dbPath)
	db.Exec(`PRAGMA user_version = 99`)
	db.Close()
	if _, err := Open(e.opt); err == nil {
		t.Fatal("opened a newer schema")
	}
	db, _ = sql.Open("sqlite", e.s.dbPath)
	db.Exec(`PRAGMA user_version = 1`)
	db.Close()
	e.open()
}

func TestBackupVerify(t *testing.T) {
	e := newEnv(t, nil)
	e.upload(newBlob(10), AreaVault)
	var last string
	for i := 0; i < 3; i++ {
		p, err := e.s.Backup(ctx, "", 2)
		if err != nil {
			t.Fatal(err)
		}
		last = p
		e.clock.advance(time.Second)
	}
	files, _ := ListBackups(e.s.BackupDir())
	if len(files) != 2 || files[0] != last {
		t.Fatalf("backups %v", files)
	}
	if err := VerifyFile(ctx, last); err != nil {
		t.Fatal(err)
	}
	os.WriteFile(files[1], []byte("not a database"), 0o600)
	if VerifyFile(ctx, files[1]) == nil {
		t.Fatal("garbage verified")
	}
}
