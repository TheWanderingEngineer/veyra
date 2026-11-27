package vaultstore

import (
	"bytes"
	"context"
	"crypto/sha256"
	"errors"
	"fmt"
	"io"
	"os"
	"path/filepath"

	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/vaultcrypto"
)

// Background jobs (§10.5). Each returns what it did (counts only: logs never carry IDs or sizes per item)
// and, where a feed moved, the accounts whose heads changed so the server can send events.

// Moved is an account whose vault and/or stash head moved in a job.
type Moved struct {
	Account  string
	VaultSeq uint64 // 0 = unchanged
	StashSeq uint64 // 0 = unchanged
	StashTTL uint32
}

func (s *Store) accountsWhere(ctx context.Context, q string, args ...any) ([]string, error) {
	rows, err := s.r.QueryContext(ctx, q, args...)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	var out []string
	for rows.Next() {
		var a string
		if err := rows.Scan(&a); err != nil {
			return nil, err
		}
		out = append(out, a)
	}
	return out, rows.Err()
}

// ExpireStash deletes items whose created + lifetime has passed: one transaction per account (§9).
// accounts limits the pass to those accounts (nil = all). Their contents' files go at once.
func (s *Store) ExpireStash(ctx context.Context, accounts []string) (moved []Moved, items int, err error) {
	if accounts == nil {
		accounts, err = s.accountsWhere(ctx, `SELECT DISTINCT account_id FROM stash_items WHERE deleted = 0 AND created_ms <= ?`,
			s.nowMs()-s.lim.StashMinTTL.Milliseconds())
		if err != nil {
			return nil, 0, err
		}
	}
	for _, acc := range accounts {
		var m Moved
		err := s.write(ctx, func(w *wtx) error {
			ttl, err := w.stashTTL(acc)
			if err != nil {
				return err
			}
			old, err := w.liveStash(acc, w.now-int64(ttl)*1000)
			if err != nil {
				return err
			}
			for _, it := range old {
				if err := w.tombstoneStash(acc, it); err != nil {
					return err
				}
			}
			if len(old) > 0 {
				m = Moved{Account: acc, StashTTL: ttl}
				items += len(old)
				return w.row(`SELECT stash_seq FROM accounts WHERE account_id = ?`, acc).Scan(&m.StashSeq)
			}
			return nil
		})
		if err != nil {
			return moved, items, err
		}
		if m.Account != "" {
			moved = append(moved, m)
		}
	}
	return moved, items, nil
}

// PurgeOldTrash purges trash roots older than the trash retention (§5.4).
func (s *Store) PurgeOldTrash(ctx context.Context) (moved []Moved, roots int, err error) {
	cutoff := s.nowMs() - s.lim.TrashRetention.Milliseconds()
	accs, err := s.accountsWhere(ctx, `SELECT DISTINCT account_id FROM nodes WHERE deleted = 0 AND trashed_ms > 0 AND trashed_ms < ?`, cutoff)
	if err != nil {
		return nil, 0, err
	}
	for _, acc := range accs {
		var m Moved
		err := s.write(ctx, func(w *wtx) error {
			ids, err := w.trashRoots(acc, cutoff)
			if err != nil {
				return err
			}
			for _, id := range ids {
				var del int64
				if err := w.row(`SELECT deleted FROM nodes WHERE account_id = ? AND node_id = ?`, acc, id).Scan(&del); err != nil {
					return err
				}
				if del != 0 {
					continue
				}
				if _, err := w.purgeSubtree(acc, "", id, nil); err != nil {
					return err
				}
				roots++
			}
			m.Account = acc
			return w.row(`SELECT vault_seq FROM accounts WHERE account_id = ?`, acc).Scan(&m.VaultSeq)
		})
		if err != nil {
			return moved, roots, err
		}
		moved = append(moved, m)
	}
	return moved, roots, nil
}

// ExpireVersions drops versions older than the version retention (the per-node maximum is applied on
// every write).
func (s *Store) ExpireVersions(ctx context.Context) (int, error) {
	cutoff := s.nowMs() - s.lim.VersionRetention.Milliseconds()
	n := 0
	err := s.write(ctx, func(w *wtx) error {
		rows, err := w.tx.QueryContext(w.ctx, `SELECT account_id, node_id, version FROM versions WHERE replaced_ms < ?`, cutoff)
		if err != nil {
			return err
		}
		type key struct {
			acc, node string
			v         int64
		}
		var ks []key
		for rows.Next() {
			var k key
			if err := rows.Scan(&k.acc, &k.node, &k.v); err != nil {
				rows.Close()
				return err
			}
			ks = append(ks, k)
		}
		rows.Close()
		for _, k := range ks {
			if err := w.dropVersion(k.acc, k.node, k.v); err != nil {
				return err
			}
			n++
		}
		return rows.Err()
	})
	return n, err
}

// ExpireUploads deletes uploads idle longer than the upload expiry (files and rows).
func (s *Store) ExpireUploads(ctx context.Context) (n int, bytes uint64, err error) {
	cutoff := s.nowMs() - s.lim.UploadExpiry.Milliseconds()
	err = s.write(ctx, func(w *wtx) error {
		rows, err := w.tx.QueryContext(w.ctx, `SELECT `+contentCols+` FROM contents WHERE state = ? AND touched_ms < ?`, StateUploading, cutoff)
		if err != nil {
			return err
		}
		var cs []*Content
		for rows.Next() {
			c, err := scanContent(rows)
			if err != nil {
				rows.Close()
				return err
			}
			cs = append(cs, c)
		}
		rows.Close()
		for _, c := range cs {
			if err := w.dropContent(c); err != nil {
				return err
			}
			n++
			bytes += c.CipherSize
		}
		return rows.Err()
	})
	return
}

// CollectDead handles unreferenced contents (§10.5): committed and unreferenced for longer than the
// unreferenced grace → dead (Stash: deleted at once); vault dead longer than the dead grace → deleted.
// now = true deletes dead vault contents without the grace (admin gc --now).
func (s *Store) CollectDead(ctx context.Context, now bool) (marked, deleted int, freed uint64, err error) {
	t := s.nowMs()
	err = s.write(ctx, func(w *wtx) error {
		res, err := w.exec(`UPDATE contents SET state = ?, dead_ms = ? WHERE refs = 0 AND state = ? AND area = ? AND committed_ms < ?`,
			StateDead, t, StateCommitted, AreaVault, t-s.lim.UnreferencedGrace.Milliseconds())
		if err != nil {
			return err
		}
		k, _ := res.RowsAffected()
		marked = int(k)
		deadCut := t - s.lim.DeadGrace.Milliseconds()
		if now {
			deadCut = t + 1
		}
		rows, err := w.tx.QueryContext(w.ctx, `SELECT `+contentCols+` FROM contents WHERE refs = 0 AND (
			(state = ? AND dead_ms < ?) OR (area = ? AND state IN (?, ?) AND committed_ms < ?))`,
			StateDead, deadCut, AreaStash, StateCommitted, StateDamaged, t-s.lim.UnreferencedGrace.Milliseconds())
		if err != nil {
			return err
		}
		var cs []*Content
		for rows.Next() {
			c, err := scanContent(rows)
			if err != nil {
				rows.Close()
				return err
			}
			cs = append(cs, c)
		}
		rows.Close()
		for _, c := range cs {
			if err := w.dropContent(c); err != nil {
				return err
			}
			deleted++
			freed += c.CipherSize
		}
		return rows.Err()
	})
	return
}

// Relocate moves the files of contents that changed from Stash to Vault (§10.3): copy to
// <vault>/uploads/<hex>.reloc while checking every chunk hash, fsync, rename into content/, fsync the
// directory, switch the row, then remove the Stash file. Idempotent after a crash.
func (s *Store) Relocate(ctx context.Context) (int, error) {
	s.relMu.Lock()
	defer s.relMu.Unlock()
	rows, err := s.r.QueryContext(ctx, `SELECT `+contentCols+` FROM contents WHERE area != file_area AND state IN (?, ?, ?)`, StateCommitted, StateDead, StateDamaged)
	if err != nil {
		return 0, err
	}
	var cs []*Content
	for rows.Next() {
		c, err := scanContent(rows)
		if err != nil {
			rows.Close()
			return 0, err
		}
		cs = append(cs, c)
	}
	rows.Close()
	if err := rows.Err(); err != nil {
		return 0, err
	}
	n := 0
	for _, c := range cs {
		if err := s.relocateOne(ctx, c); err != nil {
			return n, err
		}
		n++
	}
	return n, nil
}

// verifyBlob checks a stored blob's size and every chunk hash (relocation, scrub). throttle is called
// with the bytes read so far (scrub rate limit).
func verifyBlob(path string, c *Content, throttle func(int64)) error {
	f, err := os.Open(path)
	if err != nil {
		return err
	}
	defer f.Close()
	fi, err := f.Stat()
	if err != nil {
		return err
	}
	if uint64(fi.Size()) != c.CipherSize {
		return fmt.Errorf("size %d, want %d", fi.Size(), c.CipherSize)
	}
	h := sha256.New()
	for i := uint32(0); i < c.ChunkCount; i++ {
		n := int64(vaultcrypto.StoredChunkLen(c.CipherSize, c.ChunkCount, i))
		h.Reset()
		if k, err := copyN(h, f, n); err != nil || k != n {
			return fmt.Errorf("chunk %d: short read", i)
		}
		if !bytes.Equal(h.Sum(nil), c.ChunkHashes[i*32:i*32+32]) {
			return fmt.Errorf("chunk %d: hash mismatch", i)
		}
		if throttle != nil {
			throttle(n)
		}
	}
	return nil
}

func (s *Store) relocateOne(ctx context.Context, c *Content) error {
	src := s.finalPath(c.FileArea, c.ContentID)
	if _, err := os.Stat(src); os.IsNotExist(err) {
		src = s.partPath(c.FileArea, c.ContentID)
	}
	dst := s.finalPath(c.Area, c.ContentID)
	reloc := s.relocPath(c.ContentID)
	// Adopt a finished copy from an interrupted earlier pass.
	if verifyBlob(dst, c, nil) != nil {
		if err := s.fail("reloc.copy"); err != nil {
			return err
		}
		if err := copyVerified(src, reloc, c); err != nil {
			_ = os.Remove(reloc)
			if os.IsNotExist(err) {
				// Source gone: if the row still points there, the content is damaged.
				_ = s.markDamaged(ctx, c.ContentID)
				return nil
			}
			if errors.Is(err, errHashMismatch) {
				_ = s.markDamaged(ctx, c.ContentID)
				return nil
			}
			return err
		}
		if err := mkdirAllSynced(filepath.Join(s.areaDir(c.Area), "content"), filepath.Dir(dst)); err != nil {
			return err
		}
		if err := s.fail("reloc.rename"); err != nil {
			return err
		}
		if err := os.Rename(reloc, dst); err != nil {
			return err
		}
		if err := syncDir(filepath.Dir(dst)); err != nil {
			return err
		}
	}
	if err := s.fail("reloc.tx"); err != nil {
		return err
	}
	if _, err := s.w.ExecContext(ctx, `UPDATE contents SET file_area = area WHERE content_id = ?`, c.ContentID); err != nil {
		return err
	}
	if err := s.fail("reloc.unlink"); err != nil {
		return err
	}
	_ = os.Remove(s.finalPath(c.FileArea, c.ContentID))
	_ = os.Remove(s.partPath(c.FileArea, c.ContentID))
	return nil
}

var errHashMismatch = errors.New("hash mismatch")

func copyVerified(src, dst string, c *Content) error {
	in, err := os.Open(src)
	if err != nil {
		return err
	}
	defer in.Close()
	out, err := os.OpenFile(dst, os.O_WRONLY|os.O_CREATE|os.O_TRUNC, 0o600)
	if err != nil {
		return err
	}
	defer out.Close()
	h := sha256.New()
	for i := uint32(0); i < c.ChunkCount; i++ {
		n := int64(vaultcrypto.StoredChunkLen(c.CipherSize, c.ChunkCount, i))
		h.Reset()
		k, err := copyN(io.MultiWriter(out, h), in, n)
		if err != nil {
			return err
		}
		if k != n || !bytes.Equal(h.Sum(nil), c.ChunkHashes[i*32:i*32+32]) {
			return errHashMismatch
		}
	}
	if err := out.Sync(); err != nil {
		return err
	}
	return out.Close()
}

// CompactTombstones removes vault tombstones older than the vault tombstone retention and stash
// tombstones older than the stash one, raising purged_seq (§8.1).
func (s *Store) CompactTombstones(ctx context.Context) (int, error) {
	now := s.nowMs()
	n := 0
	err := s.write(ctx, func(w *wtx) error {
		for _, t := range []struct {
			table, kind string
			cut         int64
		}{
			{"nodes", "vault", now - s.lim.VaultTombstones.Milliseconds()},
			{"stash_items", "stash", now - s.lim.StashTombstones.Milliseconds()},
		} {
			rows, err := w.tx.QueryContext(w.ctx, `SELECT account_id, MAX(seq), COUNT(*) FROM `+t.table+` WHERE deleted = 1 AND modified_ms < ? GROUP BY account_id`, t.cut)
			if err != nil {
				return err
			}
			type agg struct {
				acc    string
				maxSeq int64
				count  int
			}
			var as []agg
			for rows.Next() {
				var a agg
				if err := rows.Scan(&a.acc, &a.maxSeq, &a.count); err != nil {
					rows.Close()
					return err
				}
				as = append(as, a)
			}
			rows.Close()
			for _, a := range as {
				if _, err := w.exec(`UPDATE accounts SET `+t.kind+`_purged = MAX(`+t.kind+`_purged, ?) WHERE account_id = ?`, a.maxSeq, a.acc); err != nil {
					return err
				}
				n += a.count
			}
			if _, err := w.exec(`DELETE FROM `+t.table+` WHERE deleted = 1 AND modified_ms < ?`, t.cut); err != nil {
				return err
			}
		}
		return nil
	})
	return n, err
}

// MarkAccountDeleting removes an account's Vault and Stash rows at once and leaves its contents for
// CleanupAccounts, which deletes the files (§10.5 account cleanup). Unknown accounts are fine.
func (s *Store) MarkAccountDeleting(ctx context.Context, acc string) error {
	return s.write(ctx, func(w *wtx) error {
		for _, q := range []string{
			`DELETE FROM nodes WHERE account_id = ?`,
			`DELETE FROM versions WHERE account_id = ?`,
			`DELETE FROM stash_items WHERE account_id = ?`,
			`DELETE FROM upload_chunks WHERE content_id IN (SELECT content_id FROM contents WHERE account_id = ?)`,
		} {
			if _, err := w.exec(q, acc); err != nil {
				return err
			}
		}
		_, err := w.exec(`UPDATE accounts SET deleting_ms = ?, keyring = x'', prefs = x'' WHERE account_id = ?`, w.now, acc)
		return err
	})
}

// CleanupAccounts deletes everything of accounts marked deleting and of accounts that no longer exist
// in sync.db (exists reports that; nil = only marked ones). Returns the number of accounts removed.
func (s *Store) CleanupAccounts(ctx context.Context, exists func(ctx context.Context, acc string) (bool, error)) (int, error) {
	ids, err := s.AccountIDs(ctx)
	if err != nil {
		return 0, err
	}
	n := 0
	for _, acc := range ids {
		var deleting int64
		if err := s.r.QueryRowContext(ctx, `SELECT deleting_ms FROM accounts WHERE account_id = ?`, acc).Scan(&deleting); err != nil {
			return n, err
		}
		if deleting == 0 {
			if exists == nil {
				continue
			}
			ok, err := exists(ctx, acc)
			if err != nil {
				return n, err
			}
			if ok {
				continue
			}
			if err := s.MarkAccountDeleting(ctx, acc); err != nil {
				return n, err
			}
		}
		if err := s.write(ctx, func(w *wtx) error {
			rows, err := w.tx.QueryContext(w.ctx, `SELECT `+contentCols+` FROM contents WHERE account_id = ?`, acc)
			if err != nil {
				return err
			}
			var cs []*Content
			for rows.Next() {
				c, err := scanContent(rows)
				if err != nil {
					rows.Close()
					return err
				}
				cs = append(cs, c)
			}
			rows.Close()
			for _, c := range cs {
				if err := w.dropContent(c); err != nil {
					return err
				}
			}
			_, err = w.exec(`DELETE FROM accounts WHERE account_id = ?`, acc)
			return err
		}); err != nil {
			return n, err
		}
		n++
	}
	return n, nil
}

// RecountUsage recomputes every account's used bytes from the contents (repairs drift; gc).
func (s *Store) RecountUsage(ctx context.Context) error {
	_, err := s.w.ExecContext(ctx, `UPDATE accounts SET used_bytes = (SELECT COALESCE(SUM(cipher_size), 0) FROM contents c
		WHERE c.account_id = accounts.account_id AND (c.refs > 0 OR c.state = ?)),
		live_nodes = (SELECT COUNT(*) FROM nodes n WHERE n.account_id = accounts.account_id AND n.deleted = 0)`, StateUploading)
	return err
}

// RecountRefs recomputes every content's reference count from nodes, versions and stash items and
// reports how many were wrong (admin vault gc / reconcile --fix).
func (s *Store) RecountRefs(ctx context.Context, fix bool) (int, error) {
	const q = `SELECT c.content_id, c.refs,
		(SELECT COUNT(*) FROM nodes n WHERE n.account_id = c.account_id AND n.content_id = c.content_id AND n.deleted = 0) +
		(SELECT COUNT(*) FROM nodes n WHERE n.account_id = c.account_id AND n.thumb_id = c.content_id AND n.deleted = 0) +
		(SELECT COUNT(*) FROM versions v WHERE v.account_id = c.account_id AND v.content_id = c.content_id) +
		(SELECT COUNT(*) FROM versions v WHERE v.account_id = c.account_id AND v.thumb_id = c.content_id) +
		(SELECT COUNT(*) FROM stash_items i WHERE i.account_id = c.account_id AND i.content_id = c.content_id AND i.deleted = 0) +
		(SELECT COUNT(*) FROM stash_items i WHERE i.account_id = c.account_id AND i.thumb_id = c.content_id AND i.deleted = 0)
		FROM contents c WHERE c.state != ?`
	rows, err := s.r.QueryContext(ctx, q, StateUploading)
	if err != nil {
		return 0, err
	}
	type fixup struct {
		id   string
		want int64
	}
	var bad []fixup
	for rows.Next() {
		var id string
		var have, want int64
		if err := rows.Scan(&id, &have, &want); err != nil {
			rows.Close()
			return 0, err
		}
		if have != want {
			bad = append(bad, fixup{id, want})
		}
	}
	rows.Close()
	if err := rows.Err(); err != nil || !fix || len(bad) == 0 {
		return len(bad), err
	}
	err = s.write(ctx, func(w *wtx) error {
		for _, f := range bad {
			if _, err := w.exec(`UPDATE contents SET refs = ? WHERE content_id = ?`, f.want, f.id); err != nil {
				return err
			}
		}
		return nil
	})
	if err != nil {
		return len(bad), err
	}
	return len(bad), s.RecountUsage(ctx)
}
