package vaultstore

import (
	"bytes"
	"context"
	"crypto/sha256"
	"database/sql"
	"errors"
	"io"
	"os"
	"path/filepath"

	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/vaultcrypto"
)

// UploadStatus is api.proto UploadStatus (State: 1 uploading, 2 committed, 3 aborted).
type UploadStatus struct {
	ContentID     string
	Area          int
	CipherSize    uint64
	ChunkCount    uint32
	State         int
	Received      []byte // bitmap, bit i = byte i/8, bit i%8 (LSB first)
	ReceivedCount uint32
	ExpiresMs     int64
}

const (
	UploadUploading = 1
	UploadCommitted = 2
	UploadAborted   = 3
)

// maxCipherFor is the largest cipher_size accepted for a plaintext limit.
func maxCipherFor(plain uint64) uint64 { return vaultcrypto.CipherSize(plain) }

func (s *Store) uploadStatus(ctx context.Context, q interface {
	QueryContext(context.Context, string, ...any) (*sql.Rows, error)
}, c *Content) (*UploadStatus, error) {
	st := &UploadStatus{ContentID: c.ContentID, Area: c.Area, CipherSize: c.CipherSize, ChunkCount: c.ChunkCount}
	if c.State != StateUploading {
		st.State = UploadCommitted
		st.ReceivedCount = c.ChunkCount
		st.Received = make([]byte, (c.ChunkCount+7)/8)
		for i := uint32(0); i < c.ChunkCount; i++ {
			st.Received[i/8] |= 1 << (i % 8)
		}
		return st, nil
	}
	st.State = UploadUploading
	st.ExpiresMs = c.TouchedMs + s.lim.UploadExpiry.Milliseconds()
	st.Received = make([]byte, (c.ChunkCount+7)/8)
	rows, err := q.QueryContext(ctx, `SELECT idx FROM upload_chunks WHERE content_id = ?`, c.ContentID)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	for rows.Next() {
		var i uint32
		if err := rows.Scan(&i); err != nil {
			return nil, err
		}
		if i < c.ChunkCount {
			st.Received[i/8] |= 1 << (i % 8)
			st.ReceivedCount++
		}
	}
	return st, rows.Err()
}

// CreateUpload starts (or resumes) an upload of a content of cipherSize bytes in chunkCount chunks
// (§6.3): idempotent per content ID; checks the geometry, limits, quota and disk; reserves the space
// and preallocates the .part file.
func (s *Store) CreateUpload(ctx context.Context, acc, id string, area int, cipherSize uint64, chunkCount uint32) (*UploadStatus, error) {
	if !vaultcrypto.ValidID(id) || (area != AreaVault && area != AreaStash) {
		return nil, errc("bad_request", "invalid content_id or area")
	}
	if !vaultcrypto.PlausibleGeometry(cipherSize, chunkCount) {
		return nil, errc("bad_request", "cipher_size and chunk_count do not form a valid chunk geometry")
	}
	limit := s.lim.MaxFileBytes
	if area == AreaStash {
		limit = min(limit, s.lim.MaxStashItemBytes)
	}
	if cipherSize > maxCipherFor(limit) {
		return nil, errc("request_too_large", "file larger than the server allows")
	}
	var st *UploadStatus
	created := false
	err := s.write(ctx, func(w *wtx) error {
		a, err := w.ensureAccount(acc)
		if err != nil {
			return err
		}
		c, err := w.content(id)
		if err != nil {
			return err
		}
		if c != nil {
			if c.AccountID != acc || c.Area != area || c.CipherSize != cipherSize || c.ChunkCount != chunkCount {
				// A moved Stash content has area vault now; a repeat of its stash create is still a match.
				if !(c.AccountID == acc && c.Area == AreaVault && c.FileArea == AreaStash && area == AreaStash && c.CipherSize == cipherSize && c.ChunkCount == chunkCount) {
					return errc("upload_mismatch", "another upload with this content_id has a different size, count or area")
				}
			}
			st, err = s.uploadStatus(w.ctx, w.tx, c)
			return err
		}
		var open int64
		if err := w.row(`SELECT COUNT(*) FROM contents WHERE account_id = ? AND state = ?`, acc, StateUploading).Scan(&open); err != nil {
			return err
		}
		if open >= int64(s.lim.MaxOpenUploads) {
			return errc("too_many_uploads", "too many unfinished uploads")
		}
		if area == AreaStash {
			var stash int64
			if err := w.row(`SELECT COALESCE(SUM(cipher_size), 0) FROM contents WHERE account_id = ? AND area = ? AND (refs > 0 OR state = ?)`,
				acc, AreaStash, StateUploading).Scan(&stash); err != nil {
				return err
			}
			if uint64(stash)+cipherSize > s.lim.StashQuota {
				return errc("stash_full", "the Stash is full")
			}
		}
		if err := s.checkSpace(a, area, cipherSize); err != nil {
			return err
		}
		if _, err := w.exec(`INSERT INTO contents(content_id, account_id, area, file_area, state, cipher_size, chunk_count, created_ms, touched_ms)
			VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?)`, id, acc, area, area, StateUploading, int64(cipherSize), int64(chunkCount), w.now, w.now); err != nil {
			return err
		}
		if err := w.addUsed(acc, int64(cipherSize)); err != nil {
			return err
		}
		created = true
		st = &UploadStatus{ContentID: id, Area: area, CipherSize: cipherSize, ChunkCount: chunkCount, State: UploadUploading,
			Received: make([]byte, (chunkCount+7)/8), ExpiresMs: w.now + s.lim.UploadExpiry.Milliseconds()}
		return nil
	})
	if err != nil || !created {
		return st, err
	}
	if err := s.preallocatePart(area, id, int64(cipherSize)); err != nil {
		_ = s.write(ctx, func(w *wtx) error {
			c, err := w.content(id)
			if err != nil || c == nil {
				return err
			}
			return w.dropContent(c)
		})
		if IsNoSpace(err) {
			return nil, errc("insufficient_storage", "the server's disk is full")
		}
		return nil, err
	}
	return st, nil
}

// checkSpace applies §10.4 to n new bytes: the account quota and the disk reserve.
func (s *Store) checkSpace(a *account, area int, n uint64) error {
	if q := s.effectiveQuota(a.quota); q > 0 && uint64(max(a.used, 0))+n > q {
		return errc("quota_exceeded", "the account's Vault quota is used up")
	}
	total, free, err := s.opt.DiskFree(s.areaDir(area))
	if err != nil {
		return err
	}
	if res := s.reserve(total); free < res || free-res < n {
		return errc("insufficient_storage", "the server's disk is full")
	}
	return nil
}

// reserve is the free space the Vault never uses (§10.4).
func (s *Store) reserve(total uint64) uint64 {
	if s.lim.Reserve >= 0 {
		return uint64(s.lim.Reserve)
	}
	return max(50<<30, total/20)
}

func (s *Store) preallocatePart(area int, id string, size int64) error {
	if err := s.fail("upload.prealloc"); err != nil {
		return err
	}
	f, err := os.OpenFile(s.partPath(area, id), os.O_RDWR|os.O_CREATE, 0o600)
	if err != nil {
		return err
	}
	if err := preallocate(f, size); err != nil {
		f.Close()
		_ = os.Remove(f.Name())
		return err
	}
	return f.Close()
}

// GetUpload returns an upload's status (committed contents answer COMMITTED).
func (s *Store) GetUpload(ctx context.Context, acc, id string) (*UploadStatus, error) {
	c, err := s.GetContent(ctx, acc, id)
	if err != nil {
		return nil, err
	}
	return s.uploadStatus(ctx, s.r, c)
}

// ChunkAck is the answer to a chunk PUT.
type ChunkAck struct {
	Index         uint32
	ReceivedCount uint32
	Replayed      bool
}

// PutChunk stores chunk index of an upload from body (exactly length bytes), streaming it into the .part
// at index*stride while hashing, then fdatasync, then records (index, sha) (§6.3, §10.2).
func (s *Store) PutChunk(ctx context.Context, acc, id string, index uint32, length int64, sha []byte, body io.Reader) (*ChunkAck, error) {
	if len(sha) != 32 {
		return nil, errc("bad_request", "Veyra-Chunk-Sha256 must be 32 bytes (b64u)")
	}
	c, err := s.readContent(ctx, id)
	if err != nil {
		return nil, err
	}
	if c == nil || c.AccountID != acc {
		return nil, ErrNotFound
	}
	if c.State != StateUploading {
		return nil, errc("upload_committed", "the upload is already committed")
	}
	if index >= c.ChunkCount {
		return nil, errc("bad_request", "chunk index out of range")
	}
	if want := int64(vaultcrypto.StoredChunkLen(c.CipherSize, c.ChunkCount, index)); length != want {
		return nil, errc("bad_chunk_length", "chunk body length does not match its index")
	}
	unlock := s.locks.lock(id + "/" + itoa(int64(index)))
	defer unlock()

	var have []byte
	err = s.r.QueryRowContext(ctx, `SELECT sha FROM upload_chunks WHERE content_id = ? AND idx = ?`, id, index).Scan(&have)
	if err == nil {
		if !bytes.Equal(have, sha) {
			return nil, errc("chunk_mismatch", "this chunk was received with another hash; start over with a new content_id")
		}
		return &ChunkAck{Index: index, ReceivedCount: c.Received, Replayed: true}, nil
	} else if !errors.Is(err, sql.ErrNoRows) {
		return nil, err
	}

	if err := s.fail("chunk.write"); err != nil {
		return nil, err
	}
	f, err := os.OpenFile(s.partPath(c.FileArea, id), os.O_RDWR|os.O_CREATE, 0o600)
	if err != nil {
		return nil, err
	}
	defer f.Close()
	h := sha256.New()
	n, err := copyN(io.MultiWriter(io.NewOffsetWriter(f, int64(index)*vaultcrypto.ChunkStride), h), body, length)
	if err != nil {
		if IsNoSpace(err) {
			return nil, errc("insufficient_storage", "the server's disk is full")
		}
		return nil, errc("bad_request", "chunk body could not be read")
	}
	if n != length {
		return nil, errc("bad_chunk_length", "chunk body shorter than its Content-Length")
	}
	if !bytes.Equal(h.Sum(nil), sha) {
		return nil, errc("chunk_hash_mismatch", "chunk body does not match Veyra-Chunk-Sha256; send it again")
	}
	if err := s.fail("chunk.sync"); err != nil {
		return nil, err
	}
	if err := datasync(f); err != nil {
		if IsNoSpace(err) {
			return nil, errc("insufficient_storage", "the server's disk is full")
		}
		return nil, err
	}
	if err := s.fail("chunk.record"); err != nil {
		return nil, err
	}
	ack := &ChunkAck{Index: index}
	err = s.write(ctx, func(w *wtx) error {
		cur, err := w.content(id)
		if err != nil {
			return err
		}
		if cur == nil {
			return ErrNotFound // aborted meanwhile
		}
		if cur.State != StateUploading {
			return errc("upload_committed", "the upload is already committed")
		}
		res, err := w.exec(`INSERT OR IGNORE INTO upload_chunks(content_id, idx, sha) VALUES(?, ?, ?)`, id, index, sha)
		if err != nil {
			return err
		}
		if k, _ := res.RowsAffected(); k == 0 {
			ack.Replayed = true
			ack.ReceivedCount = cur.Received
			return nil
		}
		var recv int64
		if err := w.row(`UPDATE contents SET received = received + 1, touched_ms = ? WHERE content_id = ? RETURNING received`, w.now, id).Scan(&recv); err != nil {
			return err
		}
		ack.ReceivedCount = uint32(recv)
		return nil
	})
	return ack, err
}

// CommitResult is the outcome of a commit with its optional attached op.
type CommitResult struct {
	Content    *Content
	NodeResult *OpResult  // when a node op was attached
	StashItem  *StashItem // when a stash item was attached and created
	StashError string     // when a stash item was attached and failed
	VaultSeq   uint64     // vault head after the commit if a node op applied (0 otherwise)
	StashSeq   uint64     // stash head after the commit if a stash item was created (0 otherwise)
}

// Commit verifies an upload (every chunk present, manifest equal) and makes the content committed, in one
// transaction with the optional node op or stash item (§6.3). The .part is fsynced before and renamed into
// content/ after the transaction (§10.2). A failing attached op leaves the content committed.
func (s *Store) Commit(ctx context.Context, acc, dev, id string, manifest []byte, op *NodeOp, item *StashCreate) (*CommitResult, error) {
	if len(manifest) != 32 {
		return nil, errc("bad_request", "manifest_hash must be 32 bytes")
	}
	if op != nil && item != nil {
		return nil, errc("bad_request", "attach a node op or a stash item, not both")
	}
	c, err := s.readContent(ctx, id)
	if err != nil {
		return nil, err
	}
	if c == nil || c.AccountID != acc {
		return nil, ErrNotFound
	}
	fresh := c.State == StateUploading
	if fresh {
		if c.Received != c.ChunkCount {
			return nil, errc("chunks_missing", "not every chunk has arrived")
		}
		hashes, err := s.chunkHashes(ctx, id, c.ChunkCount)
		if err != nil {
			return nil, err
		}
		if !bytes.Equal(vaultcrypto.ManifestHash(c.ChunkCount, c.CipherSize, hashes), manifest) {
			return nil, errc("manifest_mismatch", "manifest_hash does not match the received chunks")
		}
		c.ChunkHashes = hashes
		if err := s.fail("commit.fsync"); err != nil {
			return nil, err
		}
		if err := syncFile(s.partPath(c.FileArea, id)); err != nil {
			return nil, err
		}
	} else if !bytes.Equal(c.ManifestHash, manifest) {
		return nil, errc("manifest_mismatch", "manifest_hash does not match the committed content")
	}
	res := &CommitResult{}
	err = s.write(ctx, func(w *wtx) error {
		if fresh {
			cur, err := w.content(id)
			if err != nil {
				return err
			}
			if cur == nil {
				return ErrNotFound
			}
			if cur.State == StateUploading {
				if _, err := w.exec(`UPDATE contents SET state = ?, chunk_hashes = ?, manifest_hash = ?, committed_ms = ?, touched_ms = ? WHERE content_id = ?`,
					StateCommitted, c.ChunkHashes, manifest, w.now, w.now, id); err != nil {
					return err
				}
				if _, err := w.exec(`DELETE FROM upload_chunks WHERE content_id = ?`, id); err != nil {
					return err
				}
				if err := w.addUsed(acc, -int64(c.CipherSize)); err != nil { // the reservation ends; a reference counts it again
					return err
				}
			}
		}
		if op != nil {
			r, err := w.applyNodeOp(acc, dev, op)
			if err != nil {
				return err
			}
			res.NodeResult = r
			if r.Status == Applied && !r.Replayed {
				if err := w.row(`SELECT vault_seq FROM accounts WHERE account_id = ?`, acc).Scan(&res.VaultSeq); err != nil {
					return err
				}
			}
		}
		if item != nil {
			it, code, err := w.createStashItem(acc, dev, item)
			if err != nil {
				return err
			}
			res.StashItem, res.StashError = it, code
			if it != nil && code == "" {
				if err := w.row(`SELECT stash_seq FROM accounts WHERE account_id = ?`, acc).Scan(&res.StashSeq); err != nil {
					return err
				}
			}
		}
		if fresh {
			return s.fail("commit.tx")
		}
		return nil
	})
	if err != nil {
		return nil, err
	}
	if fresh {
		if err := s.moveIntoPlace(c.FileArea, id); err != nil {
			// The content is committed and readable from its .part; the next start renames it.
			_ = err
		}
	}
	res.Content, err = s.GetContent(ctx, acc, id)
	return res, err
}

func (s *Store) chunkHashes(ctx context.Context, id string, n uint32) ([]byte, error) {
	rows, err := s.r.QueryContext(ctx, `SELECT idx, sha FROM upload_chunks WHERE content_id = ? ORDER BY idx`, id)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	out := make([]byte, 0, int(n)*32)
	next := uint32(0)
	for rows.Next() {
		var i uint32
		var sha []byte
		if err := rows.Scan(&i, &sha); err != nil {
			return nil, err
		}
		if i != next || len(sha) != 32 {
			return nil, errc("chunks_missing", "not every chunk has arrived")
		}
		out = append(out, sha...)
		next++
	}
	if err := rows.Err(); err != nil {
		return nil, err
	}
	if next != n {
		return nil, errc("chunks_missing", "not every chunk has arrived")
	}
	return out, nil
}

func syncFile(path string) error {
	f, err := os.OpenFile(path, os.O_RDWR, 0)
	if err != nil {
		return err
	}
	err = f.Sync()
	if cerr := f.Close(); err == nil {
		err = cerr
	}
	return err
}

// moveIntoPlace renames a committed content's .part to its final name and fsyncs the directory (§10.2).
func (s *Store) moveIntoPlace(area int, id string) error {
	final := s.finalPath(area, id)
	if err := mkdirAllSynced(filepath.Join(s.areaDir(area), "content"), filepath.Dir(final)); err != nil {
		return err
	}
	if err := s.fail("commit.rename"); err != nil {
		return err
	}
	if err := os.Rename(s.partPath(area, id), final); err != nil {
		return err
	}
	if err := s.fail("commit.syncdir"); err != nil {
		return err
	}
	if err := syncDir(filepath.Dir(final)); err != nil {
		return err
	}
	return syncDir(filepath.Join(s.areaDir(area), "uploads"))
}

// AbortUpload deletes an unfinished upload (§6.3 step 4). Unknown IDs answer ABORTED (idempotent).
func (s *Store) AbortUpload(ctx context.Context, acc, id string) (*UploadStatus, error) {
	if !vaultcrypto.ValidID(id) {
		return nil, errc("bad_request", "invalid content_id")
	}
	st := &UploadStatus{ContentID: id, State: UploadAborted}
	err := s.write(ctx, func(w *wtx) error {
		c, err := w.content(id)
		if err != nil {
			return err
		}
		if c == nil || c.AccountID != acc {
			return nil
		}
		if c.State != StateUploading {
			return errc("upload_committed", "the upload is already committed")
		}
		st.Area, st.CipherSize, st.ChunkCount = c.Area, c.CipherSize, c.ChunkCount
		return w.dropContent(c)
	})
	return st, err
}

func itoa(n int64) string {
	if n == 0 {
		return "0"
	}
	var b [20]byte
	i := len(b)
	for n > 0 {
		i--
		b[i] = byte('0' + n%10)
		n /= 10
	}
	return string(b[i:])
}
