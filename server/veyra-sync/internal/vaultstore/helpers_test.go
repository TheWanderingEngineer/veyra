package vaultstore

import (
	"bytes"
	"context"
	"crypto/rand"
	"errors"
	"os"
	"path/filepath"
	"sync"
	"testing"
	"time"

	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/vaultcrypto"
)

type clock struct {
	mu sync.Mutex
	t  time.Time
}

func (c *clock) now() time.Time { c.mu.Lock(); defer c.mu.Unlock(); return c.t }
func (c *clock) advance(d time.Duration) {
	c.mu.Lock()
	c.t = c.t.Add(d)
	c.mu.Unlock()
}

type disk struct {
	mu          sync.Mutex
	total, free uint64
}

func (d *disk) get(string) (uint64, uint64, error) {
	d.mu.Lock()
	defer d.mu.Unlock()
	return d.total, d.free, nil
}

// failer injects errors at named fail points.
type failer struct {
	mu     sync.Mutex
	points map[string]error
}

func (f *failer) set(point string, err error) { f.mu.Lock(); f.points[point] = err; f.mu.Unlock() }
func (f *failer) clear()                      { f.mu.Lock(); f.points = map[string]error{}; f.mu.Unlock() }
func (f *failer) fail(point string) error {
	f.mu.Lock()
	defer f.mu.Unlock()
	return f.points[point]
}

var errCrash = errors.New("simulated crash")

type env struct {
	t     *testing.T
	s     *Store
	opt   Options
	clock *clock
	disk  *disk
	fail  *failer
}

func newEnv(t *testing.T, tweak func(*Limits)) *env {
	t.Helper()
	root := t.TempDir()
	e := &env{t: t, clock: &clock{t: time.Date(2026, 11, 27, 12, 0, 0, 0, time.UTC)}, disk: &disk{total: 1 << 40, free: 1 << 39},
		fail: &failer{points: map[string]error{}}}
	lim := DefaultLimits()
	if tweak != nil {
		tweak(&lim)
	}
	e.opt = Options{VaultDir: filepath.Join(root, "vault"), StashDir: filepath.Join(root, "stash"), Limits: lim, Now: e.clock.now,
		DiskFree: e.disk.get, FailPoint: e.fail.fail, SkipSynchronousFull: true}
	e.open()
	t.Cleanup(func() { e.s.Close() })
	return e
}

func (e *env) open() {
	e.t.Helper()
	s, err := Open(e.opt)
	if err != nil {
		e.t.Fatal(err)
	}
	e.s = s
}

// reopen simulates a restart (with the startup reconciliation).
func (e *env) reopen() ReconcileReport {
	e.t.Helper()
	e.s.Close()
	e.fail.clear()
	e.open()
	return e.s.ReconcileReport
}

var ctx = context.Background()

const acc = "AAAAAAAAAAAAAAAAAAAAAA"
const acc2 = "BBBBBBBBBBBBBBBBBBBBBA"
const dev = "DDDDDDDDDDDDDDDDDDDDDA"

func id() string { return vaultcrypto.NewID() }

func opID() []byte { return vaultcrypto.Random(16) }

// meta is a fake envelope: the server never decrypts, it only checks the header and size.
func meta(gen uint32) []byte {
	b := make([]byte, vaultcrypto.MinEnvelope+16)
	b[0] = 1
	b[4] = byte(gen)
	return b
}

func tag() string { return id() }

// blob is a content upload: chunk ciphertexts of the geometry of plain bytes (random bytes; the server
// cannot tell).
type blob struct {
	id     string
	plain  uint64
	chunks [][]byte
}

func newBlob(plain uint64) *blob {
	b := &blob{id: id(), plain: plain}
	n := vaultcrypto.ChunkCount(plain)
	for i := uint32(0); i < n; i++ {
		c := make([]byte, vaultcrypto.ChunkCipherSize(plain, i))
		_, _ = rand.Read(c)
		b.chunks = append(b.chunks, c)
	}
	return b
}

func (b *blob) cipher() uint64 { return vaultcrypto.CipherSize(b.plain) }
func (b *blob) count() uint32  { return vaultcrypto.ChunkCount(b.plain) }
func (b *blob) manifest() []byte {
	var all []byte
	for _, c := range b.chunks {
		all = append(all, vaultcrypto.ChunkSHA256(c)...)
	}
	return vaultcrypto.ManifestHash(b.count(), b.cipher(), all)
}

func (e *env) create(b *blob, area int) *UploadStatus {
	e.t.Helper()
	st, err := e.s.CreateUpload(ctx, acc, b.id, area, b.cipher(), b.count())
	if err != nil {
		e.t.Fatal(err)
	}
	return st
}

func (e *env) put(b *blob, i uint32) (*ChunkAck, error) {
	c := b.chunks[i]
	return e.s.PutChunk(ctx, acc, b.id, i, int64(len(c)), vaultcrypto.ChunkSHA256(c), bytes.NewReader(c))
}

func (e *env) putAll(b *blob) {
	e.t.Helper()
	for i := range b.chunks {
		if _, err := e.put(b, uint32(i)); err != nil {
			e.t.Fatal(err)
		}
	}
}

// upload creates, sends and commits a blob in area (no attached op).
func (e *env) upload(b *blob, area int) {
	e.t.Helper()
	e.create(b, area)
	e.putAll(b)
	if _, err := e.s.Commit(ctx, acc, dev, b.id, b.manifest(), nil, nil); err != nil {
		e.t.Fatal(err)
	}
}

func (e *env) readAll(b *blob) []byte {
	e.t.Helper()
	var out []byte
	for i := range b.chunks {
		cr, err := e.s.OpenChunk(ctx, acc, b.id, uint32(i))
		if err != nil {
			e.t.Fatal(err)
		}
		var got bytes.Buffer
		if _, err := got.ReadFrom(cr); err != nil {
			e.t.Fatal(err)
		}
		cr.Close()
		if !bytes.Equal(vaultcrypto.ChunkSHA256(got.Bytes()), cr.SHA256) {
			e.t.Fatalf("chunk %d sha mismatch", i)
		}
		out = append(out, got.Bytes()...)
	}
	return out
}

func (b *blob) bytes() []byte {
	var out []byte
	for _, c := range b.chunks {
		out = append(out, c...)
	}
	return out
}

func (e *env) ops(ops ...NodeOp) []OpResult {
	e.t.Helper()
	res, _, err := e.s.ApplyNodeOps(ctx, acc, dev, ops)
	if err != nil {
		e.t.Fatal(err)
	}
	return res
}

func (e *env) one(op NodeOp) OpResult { e.t.Helper(); return e.ops(op)[0] }

func createOp(node, parent string, folder bool, content string) NodeOp {
	return NodeOp{OpID: opID(), Kind: OpCreate, NodeID: node, ParentID: parent, Folder: folder, NameTag: tag(), Meta: meta(1), ContentID: content}
}

func (e *env) mustApply(op NodeOp) *Node {
	e.t.Helper()
	r := e.one(op)
	if r.Status != Applied {
		e.t.Fatalf("op %d on %s: status %d %s", op.Kind, op.NodeID, r.Status, r.Error)
	}
	return r.Node
}

// update builds an update from a node's current state with changes applied.
func update(n *Node, change func(*NodeOp)) NodeOp {
	op := NodeOp{OpID: opID(), Kind: OpUpdate, NodeID: n.NodeID, ExpectedVersion: n.Version, ParentID: n.ParentID, NameTag: n.NameTag,
		Meta: meta(1), ContentID: n.ContentID, ThumbID: n.ThumbID, Trashed: n.TrashedMs != 0}
	if change != nil {
		change(&op)
	}
	return op
}

func (e *env) node(id string) *Node {
	e.t.Helper()
	n, err := e.s.GetNode(ctx, acc, id)
	if err != nil {
		e.t.Fatal(err)
	}
	return n
}

func (e *env) content(id string) *Content {
	e.t.Helper()
	c, err := e.s.readContent(ctx, id)
	if err != nil {
		e.t.Fatal(err)
	}
	return c
}

func exists(p string) bool { _, err := os.Stat(p); return err == nil }

func (e *env) used() int64 {
	var u int64
	_ = e.s.r.QueryRow(`SELECT used_bytes FROM accounts WHERE account_id = ?`, acc).Scan(&u)
	return u
}
