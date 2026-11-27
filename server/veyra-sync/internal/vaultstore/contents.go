package vaultstore

import (
	"context"
	"database/sql"
	"errors"
	"io"
	"os"

	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/vaultcrypto"
)

// Content is a stored content row (§5.2).
type Content struct {
	ContentID    string
	AccountID    string
	Area         int
	FileArea     int
	State        int
	CipherSize   uint64
	ChunkCount   uint32
	Received     uint32
	ChunkHashes  []byte
	ManifestHash []byte
	Refs         int64
	CreatedMs    int64
	TouchedMs    int64
	CommittedMs  int64
	DeadMs       int64
}

// Readable reports whether a content's bytes are served (committed, dead within its grace, damaged).
func (c *Content) Readable() bool {
	return c.State == StateCommitted || c.State == StateDead || c.State == StateDamaged
}

const contentCols = `content_id, account_id, area, file_area, state, cipher_size, chunk_count, received, chunk_hashes, manifest_hash, refs, created_ms, touched_ms, committed_ms, dead_ms`

type scanner interface{ Scan(...any) error }

func scanContent(sc scanner) (*Content, error) {
	c := &Content{}
	var size, count, recv int64
	if err := sc.Scan(&c.ContentID, &c.AccountID, &c.Area, &c.FileArea, &c.State, &size, &count, &recv, &c.ChunkHashes, &c.ManifestHash,
		&c.Refs, &c.CreatedMs, &c.TouchedMs, &c.CommittedMs, &c.DeadMs); err != nil {
		return nil, err
	}
	c.CipherSize, c.ChunkCount, c.Received = uint64(size), uint32(count), uint32(recv)
	return c, nil
}

func (w *wtx) content(id string) (*Content, error) {
	c, err := scanContent(w.row(`SELECT `+contentCols+` FROM contents WHERE content_id = ?`, id))
	if errors.Is(err, sql.ErrNoRows) {
		return nil, nil
	}
	return c, err
}

func (s *Store) readContent(ctx context.Context, id string) (*Content, error) {
	c, err := scanContent(s.r.QueryRowContext(ctx, `SELECT `+contentCols+` FROM contents WHERE content_id = ?`, id))
	if errors.Is(err, sql.ErrNoRows) {
		return nil, nil
	}
	return c, err
}

// GetContent returns an account's content (any state) or ErrNotFound.
func (s *Store) GetContent(ctx context.Context, acc, id string) (*Content, error) {
	c, err := s.readContent(ctx, id)
	if err != nil {
		return nil, err
	}
	if c == nil || c.AccountID != acc {
		return nil, ErrNotFound
	}
	return c, nil
}

// addRef changes a content's reference count, keeping the account's used bytes in step (a content
// counts once while referenced) and reviving a dead content that gets referenced again. A Stash content
// that loses its last reference is deleted at once (§9: expired items' files go right away).
func (w *wtx) addRef(id string, delta int64) error {
	if id == "" || delta == 0 {
		return nil
	}
	c, err := w.content(id)
	if err != nil {
		return err
	}
	if c == nil {
		return errors.New("vaultstore: reference to a missing content")
	}
	n := c.Refs + delta
	if n < 0 {
		n = 0
	}
	switch {
	case c.Refs == 0 && n > 0:
		if err := w.addUsed(c.AccountID, int64(c.CipherSize)); err != nil {
			return err
		}
		if c.State == StateDead {
			if _, err := w.exec(`UPDATE contents SET state = ?, dead_ms = 0 WHERE content_id = ?`, StateCommitted, id); err != nil {
				return err
			}
		}
	case c.Refs > 0 && n == 0:
		if err := w.addUsed(c.AccountID, -int64(c.CipherSize)); err != nil {
			return err
		}
		if c.Area == AreaStash {
			return w.dropContent(c)
		}
	}
	_, err = w.exec(`UPDATE contents SET refs = ? WHERE content_id = ?`, n, id)
	return err
}

// dropContent deletes a content row and (after the transaction) its files.
func (w *wtx) dropContent(c *Content) error {
	if _, err := w.exec(`DELETE FROM contents WHERE content_id = ?`, c.ContentID); err != nil {
		return err
	}
	if _, err := w.exec(`DELETE FROM upload_chunks WHERE content_id = ?`, c.ContentID); err != nil {
		return err
	}
	w.remove = append(w.remove, w.s.finalPath(c.FileArea, c.ContentID), w.s.partPath(c.FileArea, c.ContentID))
	if c.FileArea != c.Area {
		w.remove = append(w.remove, w.s.finalPath(c.Area, c.ContentID), w.s.relocPath(c.ContentID))
	}
	if c.State == StateUploading {
		return w.addUsed(c.AccountID, -int64(c.CipherSize))
	}
	return nil
}

// refCheck validates a content a node (area vault) or a stash item (area stash) wants to reference.
func (w *wtx) refCheck(acc, id string, area int) (*Content, string, error) {
	if id == "" {
		return nil, "", nil
	}
	if !vaultcrypto.ValidID(id) {
		return nil, "bad_request", nil
	}
	c, err := w.content(id)
	if err != nil {
		return nil, "", err
	}
	if c == nil || c.AccountID != acc || !c.Readable() {
		return nil, "content_not_found", nil
	}
	if c.Area != area {
		return nil, "content_wrong_area", nil
	}
	return c, "", nil
}

// ---- reads ----

// ChunkReader is one chunk's ciphertext ready to be streamed.
type ChunkReader struct {
	io.Reader
	Length int64
	SHA256 []byte
	f      *os.File
}

func (c *ChunkReader) Close() error { return c.f.Close() }

// openContentFile opens a committed content's bytes wherever they are: the final file, else the .part
// (between the commit transaction and the rename, §10.2), re-reading the row once if a relocation moved
// it meanwhile (§10.3).
func (s *Store) openContentFile(ctx context.Context, c *Content) (*os.File, error) {
	for attempt := 0; attempt < 2; attempt++ {
		for _, p := range []string{s.finalPath(c.FileArea, c.ContentID), s.partPath(c.FileArea, c.ContentID)} {
			f, err := os.Open(p)
			if err == nil {
				return f, nil
			}
			if !os.IsNotExist(err) {
				return nil, err
			}
		}
		fresh, err := s.readContent(ctx, c.ContentID)
		if err != nil {
			return nil, err
		}
		if fresh == nil {
			return nil, ErrNotFound
		}
		if fresh.FileArea == c.FileArea {
			break
		}
		c = fresh
	}
	_ = s.markDamaged(ctx, c.ContentID)
	return nil, errors.New("vaultstore: content file missing (marked damaged)")
}

// markDamaged flags a content whose bytes are missing or wrong, and moves the nodes that reference it to
// the head of the feed (new seq, same version) so every device learns Node.damaged at its next sync.
func (s *Store) markDamaged(ctx context.Context, id string) error {
	return s.write(ctx, func(w *wtx) error {
		res, err := w.exec(`UPDATE contents SET state = ? WHERE content_id = ? AND state IN (?, ?)`, StateDamaged, id, StateCommitted, StateDead)
		if err != nil {
			return err
		}
		if n, _ := res.RowsAffected(); n == 0 {
			return nil
		}
		var acc string
		if err := w.row(`SELECT account_id FROM contents WHERE content_id = ?`, id).Scan(&acc); err != nil {
			return err
		}
		rows, err := w.tx.QueryContext(w.ctx, `SELECT node_id FROM nodes WHERE account_id = ? AND deleted = 0 AND (content_id = ? OR thumb_id = ?)`, acc, id, id)
		if err != nil {
			return err
		}
		var nodes []string
		for rows.Next() {
			var n string
			if err := rows.Scan(&n); err != nil {
				rows.Close()
				return err
			}
			nodes = append(nodes, n)
		}
		rows.Close()
		for _, n := range nodes {
			seq, err := w.nextVaultSeq(acc)
			if err != nil {
				return err
			}
			if _, err := w.exec(`UPDATE nodes SET seq = ? WHERE account_id = ? AND node_id = ?`, int64(seq), acc, n); err != nil {
				return err
			}
		}
		return rows.Err()
	})
}

// OpenChunk returns chunk index of an account's committed content (either area, §6.5).
func (s *Store) OpenChunk(ctx context.Context, acc, id string, index uint32) (*ChunkReader, error) {
	c, err := s.readContent(ctx, id)
	if err != nil {
		return nil, err
	}
	if c == nil || c.AccountID != acc || !c.Readable() {
		return nil, ErrNotFound
	}
	if index >= c.ChunkCount {
		return nil, errc("bad_request", "chunk index out of range")
	}
	f, err := s.openContentFile(ctx, c)
	if err != nil {
		return nil, err
	}
	n := int64(vaultcrypto.StoredChunkLen(c.CipherSize, c.ChunkCount, index))
	off := int64(index) * vaultcrypto.ChunkStride
	return &ChunkReader{Reader: io.NewSectionReader(f, off, n), Length: n, SHA256: c.ChunkHashes[index*32 : index*32+32], f: f}, nil
}

// SmallContent is one single-chunk content's ciphertext.
type SmallContent struct {
	ContentID string
	Chunk     []byte
	SHA256    []byte
}

// SmallContents reads committed single-chunk contents of at most MaxSmallContentBytes (thumbnails,
// short notes) up to MaxSmallAnswer bytes in total; the others are returned as missing (§6.5).
func (s *Store) SmallContents(ctx context.Context, acc string, ids []string) ([]SmallContent, []string, error) {
	var out []SmallContent
	var missing []string
	total := 0
	for _, id := range ids {
		c, err := s.readContent(ctx, id)
		if err != nil {
			return nil, nil, err
		}
		if c == nil || c.AccountID != acc || !c.Readable() || c.ChunkCount != 1 || c.CipherSize > uint64(s.lim.MaxSmallContentBytes) ||
			total+int(c.CipherSize) > s.lim.MaxSmallAnswer {
			missing = append(missing, id)
			continue
		}
		f, err := s.openContentFile(ctx, c)
		if err != nil {
			missing = append(missing, id)
			continue
		}
		buf := make([]byte, c.CipherSize)
		_, err = io.ReadFull(f, buf)
		f.Close()
		if err != nil {
			missing = append(missing, id)
			continue
		}
		total += len(buf)
		out = append(out, SmallContent{ContentID: id, Chunk: buf, SHA256: c.ChunkHashes[:32]})
	}
	return out, missing, nil
}
