package vaultstore

import (
	"context"
	"database/sql"
	"errors"

	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/vaultcrypto"
)

// ---- keyring and prefs (CAS objects, §4.2, §4.5) ----

// CASObject is the keyring or the prefs envelope.
type CASObject struct {
	Version    uint64
	Envelope   []byte
	ModifiedMs int64
	ModifiedBy string
}

func casCols(kind string) string {
	return kind + "_version, " + kind + ", " + kind + "_ms, " + kind + "_by"
}

func (s *Store) getCAS(ctx context.Context, acc, kind string) (*CASObject, error) {
	o := &CASObject{}
	var v int64
	err := s.r.QueryRowContext(ctx, `SELECT `+casCols(kind)+` FROM accounts WHERE account_id = ?`, acc).Scan(&v, &o.Envelope, &o.ModifiedMs, &o.ModifiedBy)
	if errors.Is(err, sql.ErrNoRows) || (err == nil && v == 0) {
		return nil, ErrNotFound
	}
	o.Version = uint64(v)
	return o, err
}

func (s *Store) putCAS(ctx context.Context, acc, dev, kind string, expected uint64, env []byte) (*CASObject, error) {
	minLen := vaultcrypto.MinEnvelope
	if kind == "keyring" {
		minLen = vaultcrypto.MinKeyring
	}
	if len(env) > vaultcrypto.MaxMetaBytes {
		return nil, errc("meta_too_large", "envelope larger than 64 KiB")
	}
	if len(env) < minLen || env[0] != vaultcrypto.FormatV1 {
		return nil, errc("bad_request", "malformed envelope")
	}
	o := &CASObject{}
	err := s.write(ctx, func(w *wtx) error {
		if _, err := w.ensureAccount(acc); err != nil {
			return err
		}
		var v int64
		if err := w.row(`SELECT `+kind+`_version FROM accounts WHERE account_id = ?`, acc).Scan(&v); err != nil {
			return err
		}
		if uint64(v) != expected {
			return errc("version_conflict", "the "+kind+" changed; fetch it and retry")
		}
		o.Version, o.Envelope, o.ModifiedMs, o.ModifiedBy = expected+1, env, w.now, dev
		_, err := w.exec(`UPDATE accounts SET `+kind+`_version = ?, `+kind+` = ?, `+kind+`_ms = ?, `+kind+`_by = ? WHERE account_id = ?`,
			int64(o.Version), env, w.now, dev, acc)
		return err
	})
	if err != nil {
		return nil, err
	}
	return o, nil
}

func (s *Store) GetKeyring(ctx context.Context, acc string) (*CASObject, error) {
	return s.getCAS(ctx, acc, "keyring")
}

func (s *Store) PutKeyring(ctx context.Context, acc, dev string, expected uint64, env []byte) (*CASObject, error) {
	return s.putCAS(ctx, acc, dev, "keyring", expected, env)
}

func (s *Store) GetPrefs(ctx context.Context, acc string) (*CASObject, error) {
	return s.getCAS(ctx, acc, "prefs")
}

func (s *Store) PutPrefs(ctx context.Context, acc, dev string, expected uint64, env []byte) (*CASObject, error) {
	return s.putCAS(ctx, acc, dev, "prefs", expected, env)
}

// ---- change feeds (§8.1: exactly Sync's paging rules) ----

// ErrResync is the 410 answer: the reader's cursor is below the purge horizon.
var ErrResync = errc("resync_required", "changes before the purge horizon are gone; do a full read")

// Page is one page of a feed.
type Page struct {
	Head, Purged, NextSince uint64
	More                    bool
	TTLSeconds              uint32 // stash
}

func (s *Store) feedHead(tx *sql.Tx, ctx context.Context, acc, kind string) (head, purged uint64, ttl int64, err error) {
	var h, p int64
	err = tx.QueryRowContext(ctx, `SELECT `+kind+`_seq, `+kind+`_purged, stash_ttl FROM accounts WHERE account_id = ?`, acc).Scan(&h, &p, &ttl)
	if errors.Is(err, sql.ErrNoRows) {
		return 0, 0, 0, nil
	}
	return uint64(h), uint64(p), ttl, err
}

func finishPage(pg *Page, since uint64, lastSeq uint64, n int, more bool) {
	pg.NextSince = since
	if n > 0 {
		pg.NextSince = lastSeq
	}
	pg.More = more
	if !more && pg.Head > pg.NextSince {
		pg.NextSince = pg.Head
	}
}

// VaultChanges returns nodes (and tombstones) with seq > since in seq order. purged is the full-read
// continuation value (the purged_seq of the read's first page, 0 for incremental reads).
func (s *Store) VaultChanges(ctx context.Context, acc string, since, purged uint64, limit int) ([]*Node, Page, error) {
	var pg Page
	tx, err := s.r.BeginTx(ctx, &sql.TxOptions{ReadOnly: true})
	if err != nil {
		return nil, pg, err
	}
	defer tx.Rollback()
	pg.Head, pg.Purged, _, err = s.feedHead(tx, ctx, acc, "vault")
	if err != nil {
		return nil, pg, err
	}
	if since > 0 && since < pg.Purged && (purged == 0 || purged != pg.Purged) {
		return nil, pg, ErrResync
	}
	rows, err := tx.QueryContext(ctx, `SELECT `+nodeCols+` FROM nodes n WHERE n.account_id = ? AND n.seq > ? ORDER BY n.seq LIMIT ?`, acc, int64(since), limit+1)
	if err != nil {
		return nil, pg, err
	}
	defer rows.Close()
	var out []*Node
	for rows.Next() {
		n, err := s.scanNode(rows)
		if err != nil {
			return nil, pg, err
		}
		out = append(out, n)
	}
	if err := rows.Err(); err != nil {
		return nil, pg, err
	}
	more := len(out) > limit
	if more {
		out = out[:limit]
	}
	var last uint64
	if len(out) > 0 {
		last = out[len(out)-1].Seq
	}
	finishPage(&pg, since, last, len(out), more)
	return out, pg, nil
}

// StashChanges is VaultChanges for the stash feed (items carry expires_at_ms from the current lifetime).
func (s *Store) StashChanges(ctx context.Context, acc string, since, purged uint64, limit int) ([]*StashItem, Page, error) {
	var pg Page
	tx, err := s.r.BeginTx(ctx, &sql.TxOptions{ReadOnly: true})
	if err != nil {
		return nil, pg, err
	}
	defer tx.Rollback()
	var ttl int64
	pg.Head, pg.Purged, ttl, err = s.feedHead(tx, ctx, acc, "stash")
	if err != nil {
		return nil, pg, err
	}
	pg.TTLSeconds = s.ttlSeconds(ttl)
	if since > 0 && since < pg.Purged && (purged == 0 || purged != pg.Purged) {
		return nil, pg, ErrResync
	}
	rows, err := tx.QueryContext(ctx, `SELECT `+stashCols+` FROM stash_items i WHERE i.account_id = ? AND i.seq > ? ORDER BY i.seq LIMIT ?`, acc, int64(since), limit+1)
	if err != nil {
		return nil, pg, err
	}
	defer rows.Close()
	var out []*StashItem
	for rows.Next() {
		it, err := scanStash(rows, pg.TTLSeconds)
		if err != nil {
			return nil, pg, err
		}
		out = append(out, it)
	}
	if err := rows.Err(); err != nil {
		return nil, pg, err
	}
	more := len(out) > limit
	if more {
		out = out[:limit]
	}
	var last uint64
	if len(out) > 0 {
		last = out[len(out)-1].Seq
	}
	finishPage(&pg, since, last, len(out), more)
	return out, pg, nil
}

// ---- usage (§10.4) ----

// Usage is api.proto Usage.
type Usage struct {
	VaultBytes, TrashBytes, VersionsBytes, StashBytes, UploadsBytes, UsedBytes uint64
	QuotaBytes, DiskTotal, DiskFree, Reserve, Available, Capacity, StashQuota  uint64
	Damaged                                                                    uint32
}

// Usage computes an account's usage breakdown and what is still available.
func (s *Store) Usage(ctx context.Context, acc string) (*Usage, error) {
	u := &Usage{StashQuota: s.lim.StashQuota}
	var quota int64 = -1
	var used int64
	err := s.r.QueryRowContext(ctx, `SELECT quota, used_bytes FROM accounts WHERE account_id = ?`, acc).Scan(&quota, &used)
	if err != nil && !errors.Is(err, sql.ErrNoRows) {
		return nil, err
	}
	rows, err := s.r.QueryContext(ctx, `SELECT c.cipher_size, c.state, c.area,
		EXISTS(SELECT 1 FROM nodes n WHERE n.account_id = c.account_id AND n.content_id = c.content_id AND n.deleted = 0 AND n.in_trash = 0)
		 OR EXISTS(SELECT 1 FROM nodes n WHERE n.account_id = c.account_id AND n.thumb_id = c.content_id AND n.deleted = 0 AND n.in_trash = 0),
		EXISTS(SELECT 1 FROM nodes n WHERE n.account_id = c.account_id AND n.content_id = c.content_id AND n.deleted = 0 AND n.in_trash = 1)
		 OR EXISTS(SELECT 1 FROM nodes n WHERE n.account_id = c.account_id AND n.thumb_id = c.content_id AND n.deleted = 0 AND n.in_trash = 1)
		FROM contents c WHERE c.account_id = ? AND (c.refs > 0 OR c.state = ?)`, acc, StateUploading)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	for rows.Next() {
		var size int64
		var state, area, live, trash int
		if err := rows.Scan(&size, &state, &area, &live, &trash); err != nil {
			return nil, err
		}
		n := uint64(size)
		switch {
		case state == StateUploading:
			u.UploadsBytes += n
		case area == AreaStash:
			u.StashBytes += n
		case live != 0:
			u.VaultBytes += n
		case trash != 0:
			u.TrashBytes += n
		default:
			u.VersionsBytes += n
		}
		if state == StateDamaged {
			u.Damaged++
		}
	}
	if err := rows.Err(); err != nil {
		return nil, err
	}
	u.UsedBytes = u.VaultBytes + u.TrashBytes + u.VersionsBytes + u.StashBytes + u.UploadsBytes
	u.QuotaBytes = s.effectiveQuota(quota)
	total, free, err := s.opt.DiskFree(s.opt.VaultDir)
	if err != nil {
		return nil, err
	}
	u.DiskTotal, u.DiskFree, u.Reserve = total, free, s.reserve(total)
	if free > u.Reserve {
		u.Available = free - u.Reserve
	}
	if u.QuotaBytes > 0 {
		left := uint64(0)
		if u.QuotaBytes > u.UsedBytes {
			left = u.QuotaBytes - u.UsedBytes
		}
		u.Available = min(u.Available, left)
	}
	u.Capacity = u.UsedBytes + u.Available
	return u, nil
}
