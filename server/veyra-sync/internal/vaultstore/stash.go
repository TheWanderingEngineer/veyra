package vaultstore

import (
	"bytes"
	"context"
	"database/sql"
	"errors"

	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/vaultcrypto"
)

// StashItem is api.proto StashItem (§5.5).
type StashItem struct {
	ItemID      string
	Version     uint64
	Seq         uint64
	Meta        []byte
	MetaGen     uint32
	ContentID   string
	ThumbID     string
	StoredBytes uint64
	CreatedMs   int64
	ExpiresMs   int64
	CreatedBy   string
	Deleted     bool

	lastOp []byte
}

// StashCreate is api.proto CreateStashItemRequest.
type StashCreate struct {
	OpID      []byte
	ItemID    string
	Meta      []byte
	ContentID string
	ThumbID   string
}

const stashCols = `i.item_id, i.version, i.seq, i.meta, i.meta_gen, i.content_id, i.thumb_id, i.created_ms, i.created_by, i.deleted, i.last_op,
 COALESCE((SELECT cipher_size FROM contents c WHERE c.content_id = i.content_id), 0) + COALESCE((SELECT cipher_size FROM contents c WHERE c.content_id = i.thumb_id), 0)`

func scanStash(sc scanner, ttlSeconds uint32) (*StashItem, error) {
	it := &StashItem{}
	var ver, seq, gen, del, stored int64
	if err := sc.Scan(&it.ItemID, &ver, &seq, &it.Meta, &gen, &it.ContentID, &it.ThumbID, &it.CreatedMs, &it.CreatedBy, &del, &it.lastOp, &stored); err != nil {
		return nil, err
	}
	it.Version, it.Seq, it.MetaGen, it.Deleted, it.StoredBytes = uint64(ver), uint64(seq), uint32(gen), del != 0, uint64(stored)
	if it.Deleted {
		*it = StashItem{ItemID: it.ItemID, Seq: it.Seq, Deleted: true, lastOp: it.lastOp}
		return it, nil
	}
	it.ExpiresMs = it.CreatedMs + int64(ttlSeconds)*1000
	return it, nil
}

func (w *wtx) stashTTL(acc string) (uint32, error) {
	var ttl int64
	if err := w.row(`SELECT stash_ttl FROM accounts WHERE account_id = ?`, acc).Scan(&ttl); err != nil {
		return 0, err
	}
	return w.s.ttlSeconds(ttl), nil
}

func (w *wtx) stashItem(acc, id string) (*StashItem, error) {
	ttl, err := w.stashTTL(acc)
	if err != nil {
		return nil, err
	}
	it, err := scanStash(w.row(`SELECT `+stashCols+` FROM stash_items i WHERE i.account_id = ? AND i.item_id = ?`, acc, id), ttl)
	if errors.Is(err, sql.ErrNoRows) {
		return nil, nil
	}
	return it, err
}

// CreateStashItem creates a stash item (text and links carry no content; files and images reference a
// committed content of area stash). Idempotent per item_id + op_id.
func (s *Store) CreateStashItem(ctx context.Context, acc, dev string, req *StashCreate) (*StashItem, uint64, error) {
	var it *StashItem
	var head uint64
	err := s.write(ctx, func(w *wtx) error {
		if _, err := w.ensureAccount(acc); err != nil {
			return err
		}
		var code string
		var err error
		it, code, err = w.createStashItem(acc, dev, req)
		if err != nil {
			return err
		}
		if code != "" {
			return errc(code, "stash item not created")
		}
		return w.row(`SELECT stash_seq FROM accounts WHERE account_id = ?`, acc).Scan(&head)
	})
	return it, head, err
}

// createStashItem returns the item, or an error code (the item is not created), or a real error.
func (w *wtx) createStashItem(acc, dev string, req *StashCreate) (*StashItem, string, error) {
	if len(req.OpID) != 16 || !vaultcrypto.ValidID(req.ItemID) {
		return nil, "bad_request", nil
	}
	gen, code := validMeta(req.Meta)
	if code != "" {
		return nil, code, nil
	}
	cur, err := w.stashItem(acc, req.ItemID)
	if err != nil {
		return nil, "", err
	}
	if cur != nil {
		if bytes.Equal(cur.lastOp, req.OpID) {
			return cur, "", nil
		}
		return cur, "item_exists", nil
	}
	var live int64
	if err := w.row(`SELECT COUNT(*) FROM stash_items WHERE account_id = ? AND deleted = 0`, acc).Scan(&live); err != nil {
		return nil, "", err
	}
	if live >= int64(w.s.lim.MaxStashItems) {
		return nil, "stash_full", nil
	}
	for _, id := range []string{req.ContentID, req.ThumbID} {
		if _, code, err := w.refCheck(acc, id, AreaStash); err != nil || code != "" {
			return nil, code, err
		}
	}
	seq, err := w.nextStashSeq(acc)
	if err != nil {
		return nil, "", err
	}
	if _, err := w.exec(`INSERT INTO stash_items(account_id, item_id, version, seq, meta, meta_gen, content_id, thumb_id, created_ms, created_by, modified_ms, last_op)
		VALUES(?, ?, 1, ?, ?, ?, ?, ?, ?, ?, ?, ?)`, acc, req.ItemID, int64(seq), req.Meta, int64(gen), req.ContentID, req.ThumbID, w.now, dev, w.now, req.OpID); err != nil {
		return nil, "", err
	}
	for _, id := range []string{req.ContentID, req.ThumbID} {
		if err := w.addRef(id, 1); err != nil {
			return nil, "", err
		}
	}
	it, err := w.stashItem(acc, req.ItemID)
	return it, "", err
}

// UpdateStashItem attaches a thumbnail (new meta + thumb_id) with CAS on the version (§9).
func (s *Store) UpdateStashItem(ctx context.Context, acc, id string, opID []byte, expected uint64, meta []byte, thumbID string) (*StashItem, uint64, error) {
	if len(opID) != 16 || !vaultcrypto.ValidID(id) {
		return nil, 0, errc("bad_request", "invalid op_id or item_id")
	}
	gen, code := validMeta(meta)
	if code != "" {
		return nil, 0, errc(code, "invalid meta")
	}
	var it *StashItem
	var head uint64
	err := s.write(ctx, func(w *wtx) error {
		if _, err := w.ensureAccount(acc); err != nil {
			return err
		}
		cur, err := w.stashItem(acc, id)
		if err != nil {
			return err
		}
		if cur == nil || cur.Deleted {
			return ErrNotFound
		}
		if bytes.Equal(cur.lastOp, opID) {
			it = cur
			return w.row(`SELECT stash_seq FROM accounts WHERE account_id = ?`, acc).Scan(&head)
		}
		if cur.Version != expected {
			return errc("version_conflict", "the item changed; fetch it and retry")
		}
		if thumbID != cur.ThumbID {
			if _, code, err := w.refCheck(acc, thumbID, AreaStash); err != nil || code != "" {
				if err != nil {
					return err
				}
				return errc(code, "thumbnail content")
			}
		}
		seq, err := w.nextStashSeq(acc)
		if err != nil {
			return err
		}
		if _, err := w.exec(`UPDATE stash_items SET version = version + 1, seq = ?, meta = ?, meta_gen = ?, thumb_id = ?, modified_ms = ?, last_op = ?
			WHERE account_id = ? AND item_id = ?`, int64(seq), meta, int64(gen), thumbID, w.now, opID, acc, id); err != nil {
			return err
		}
		if thumbID != cur.ThumbID {
			if err := w.addRef(thumbID, 1); err != nil {
				return err
			}
			if err := w.addRef(cur.ThumbID, -1); err != nil {
				return err
			}
		}
		head = seq
		it, err = w.stashItem(acc, id)
		return err
	})
	return it, head, err
}

// tombstoneStash deletes a live item (delete, expiry, move to the Vault): a tombstone with a new seq; its
// contents lose the reference (Stash contents are then deleted at once).
func (w *wtx) tombstoneStash(acc string, it *StashItem) error {
	seq, err := w.nextStashSeq(acc)
	if err != nil {
		return err
	}
	if _, err := w.exec(`UPDATE stash_items SET deleted = 1, seq = ?, modified_ms = ?, meta = x'', content_id = '', thumb_id = '' WHERE account_id = ? AND item_id = ?`,
		int64(seq), w.now, acc, it.ItemID); err != nil {
		return err
	}
	if err := w.addRef(it.ContentID, -1); err != nil {
		return err
	}
	return w.addRef(it.ThumbID, -1)
}

// DeleteStashItem deletes one item (idempotent: a tombstone answers with itself).
func (s *Store) DeleteStashItem(ctx context.Context, acc, id string) (*StashItem, uint64, bool, error) {
	if !vaultcrypto.ValidID(id) {
		return nil, 0, false, errc("bad_request", "invalid item_id")
	}
	var it *StashItem
	var head uint64
	changed := false
	err := s.write(ctx, func(w *wtx) error {
		if _, err := w.ensureAccount(acc); err != nil {
			return err
		}
		cur, err := w.stashItem(acc, id)
		if err != nil {
			return err
		}
		if cur == nil {
			return ErrNotFound
		}
		if !cur.Deleted {
			if err := w.tombstoneStash(acc, cur); err != nil {
				return err
			}
			changed = true
		}
		if it, err = w.stashItem(acc, id); err != nil {
			return err
		}
		return w.row(`SELECT stash_seq FROM accounts WHERE account_id = ?`, acc).Scan(&head)
	})
	return it, head, changed, err
}

// ClearStash deletes every live item of the account.
func (s *Store) ClearStash(ctx context.Context, acc string) (uint32, uint64, error) {
	var n uint32
	var head uint64
	err := s.write(ctx, func(w *wtx) error {
		if _, err := w.ensureAccount(acc); err != nil {
			return err
		}
		items, err := w.liveStash(acc, -1)
		if err != nil {
			return err
		}
		for _, it := range items {
			if err := w.tombstoneStash(acc, it); err != nil {
				return err
			}
			n++
		}
		return w.row(`SELECT stash_seq FROM accounts WHERE account_id = ?`, acc).Scan(&head)
	})
	return n, head, err
}

// liveStash lists live items created at or before cutoff (-1 = all).
func (w *wtx) liveStash(acc string, cutoff int64) ([]*StashItem, error) {
	ttl, err := w.stashTTL(acc)
	if err != nil {
		return nil, err
	}
	q := `SELECT ` + stashCols + ` FROM stash_items i WHERE i.account_id = ? AND i.deleted = 0`
	args := []any{acc}
	if cutoff >= 0 {
		q += ` AND i.created_ms <= ?`
		args = append(args, cutoff)
	}
	rows, err := w.tx.QueryContext(w.ctx, q, args...)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	var out []*StashItem
	for rows.Next() {
		it, err := scanStash(rows, ttl)
		if err != nil {
			return nil, err
		}
		out = append(out, it)
	}
	return out, rows.Err()
}

// StashToVault creates a Vault node from a live stash item and removes the item in one transaction,
// without uploading again: the item's contents change to area vault and are relocated in the background
// (§9, §10.3). The op must be a create whose content_id equals the item's (thumb_id equal or empty).
func (s *Store) StashToVault(ctx context.Context, acc, dev, itemID string, op *NodeOp) (*OpResult, uint64, uint64, error) {
	if op == nil || op.Kind != OpCreate || !vaultcrypto.ValidID(itemID) {
		return nil, 0, 0, errc("bad_request", "needs a create op")
	}
	var res *OpResult
	var vaultHead, stashHead uint64
	err := s.write(ctx, func(w *wtx) error {
		if _, err := w.ensureAccount(acc); err != nil {
			return err
		}
		it, err := w.stashItem(acc, itemID)
		if err != nil {
			return err
		}
		if it == nil {
			return ErrNotFound
		}
		if it.Deleted {
			// A retry after a lost answer: the node made by this op is there.
			n, err := w.node(acc, op.NodeID)
			if err != nil {
				return err
			}
			if n != nil && bytes.Equal(n.lastOp, op.OpID) {
				res = &OpResult{Status: Applied, Node: n, Replayed: true}
				return nil
			}
			return ErrNotFound
		}
		if op.ContentID != it.ContentID || (op.ThumbID != "" && op.ThumbID != it.ThumbID) {
			res = rejected("bad_request")
			return nil
		}
		return w.savepoint(func() (bool, error) {
			for _, id := range []string{it.ContentID, op.ThumbID} {
				if id == "" {
					continue
				}
				if _, err := w.exec(`UPDATE contents SET area = ? WHERE content_id = ?`, AreaVault, id); err != nil {
					return false, err
				}
			}
			r, err := w.applyNodeOp(acc, dev, op)
			if err != nil {
				return false, err
			}
			res = r
			if r.Status != Applied || r.Replayed {
				return false, nil
			}
			if err := w.tombstoneStash(acc, it); err != nil {
				return false, err
			}
			if err := w.row(`SELECT vault_seq, stash_seq FROM accounts WHERE account_id = ?`, acc).Scan(&vaultHead, &stashHead); err != nil {
				return false, err
			}
			return true, nil
		})
	})
	return res, vaultHead, stashHead, err
}

// StashSettings are the account's Stash lifetime and its bounds.
type StashSettings struct {
	TTLSeconds, DefaultTTLSeconds, MinTTLSeconds, MaxTTLSeconds uint32
	ModifiedMs                                                  int64
}

func (s *Store) settings(ttl, modified int64) StashSettings {
	return StashSettings{TTLSeconds: s.ttlSeconds(ttl), DefaultTTLSeconds: uint32(s.lim.StashDefaultTTL.Seconds()),
		MinTTLSeconds: uint32(s.lim.StashMinTTL.Seconds()), MaxTTLSeconds: uint32(s.lim.StashMaxTTL.Seconds()), ModifiedMs: modified}
}

// GetStashSettings returns the account's Stash lifetime.
func (s *Store) GetStashSettings(ctx context.Context, acc string) (StashSettings, error) {
	var ttl, mod int64
	err := s.r.QueryRowContext(ctx, `SELECT stash_ttl, stash_ttl_ms FROM accounts WHERE account_id = ?`, acc).Scan(&ttl, &mod)
	if errors.Is(err, sql.ErrNoRows) {
		err = nil
	}
	return s.settings(ttl, mod), err
}

// PutStashSettings sets the Stash lifetime (min..max seconds) and bumps the stash seq (§9). Items older
// than the new lifetime are deleted by the next expiry pass (the server runs it right away).
func (s *Store) PutStashSettings(ctx context.Context, acc string, ttl uint32) (StashSettings, uint64, error) {
	if ttl < uint32(s.lim.StashMinTTL.Seconds()) || ttl > uint32(s.lim.StashMaxTTL.Seconds()) {
		return StashSettings{}, 0, errc("bad_request", "ttl_seconds out of range")
	}
	var head uint64
	var st StashSettings
	err := s.write(ctx, func(w *wtx) error {
		if _, err := w.ensureAccount(acc); err != nil {
			return err
		}
		if _, err := w.exec(`UPDATE accounts SET stash_ttl = ?, stash_ttl_ms = ? WHERE account_id = ?`, int64(ttl), w.now, acc); err != nil {
			return err
		}
		var err error
		head, err = w.nextStashSeq(acc)
		st = s.settings(int64(ttl), w.now)
		return err
	})
	return st, head, err
}
