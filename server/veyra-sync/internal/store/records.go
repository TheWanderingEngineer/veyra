package store

import (
	"context"
	"database/sql"
	"errors"
	"strings"
)

// Record is one stored record (SYNC_PROTOCOL §4). Payload is opaque ciphertext.
type Record struct {
	RecordID   string
	Version    uint64
	Seq        uint64
	Deleted    bool
	Payload    []byte
	ModifiedMs int64
	ExpiresMs  int64
}

// Collection is the head state of one collection.
type Collection struct {
	Name      string
	Seq       uint64
	PurgedSeq uint64
	Records   int64
	Bytes     int64
}

// WriteOp is one compare-and-swap write (SYNC_PROTOCOL §5, §9).
type WriteOp struct {
	OpID            []byte
	RecordID        string
	ExpectedVersion uint64
	Deleted         bool
	Payload         []byte
	TTLSeconds      uint32
}

type WriteStatus int

const (
	Applied WriteStatus = iota + 1
	Conflict
	Rejected
)

// WriteResult is the outcome of one WriteOp.
type WriteResult struct {
	Status   WriteStatus
	Version  uint64
	Seq      uint64
	Current  *Record // Conflict: stored record, nil if none
	Error    string  // Rejected: error code
	Replayed bool
}

func isUniqueViolation(err error) bool {
	return err != nil && strings.Contains(err.Error(), "UNIQUE constraint failed")
}

// Collections lists the collections of an account.
func (s *Store) Collections(ctx context.Context, accountID string) ([]Collection, error) {
	rows, err := s.r.QueryContext(ctx, `SELECT name, seq, purged_seq, records, bytes FROM collections WHERE account_id = ? ORDER BY name`, accountID)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	var out []Collection
	for rows.Next() {
		var c Collection
		var seq, purged int64
		if err := rows.Scan(&c.Name, &seq, &purged, &c.Records, &c.Bytes); err != nil {
			return nil, err
		}
		c.Seq, c.PurgedSeq = uint64(seq), uint64(purged)
		out = append(out, c)
	}
	return out, rows.Err()
}

func getCollection(ctx context.Context, q interface {
	QueryRowContext(context.Context, string, ...any) *sql.Row
}, accountID, name string) (Collection, bool, error) {
	c := Collection{Name: name}
	var seq, purged int64
	err := q.QueryRowContext(ctx, `SELECT seq, purged_seq, records, bytes FROM collections WHERE account_id = ? AND name = ?`, accountID, name).
		Scan(&seq, &purged, &c.Records, &c.Bytes)
	if errors.Is(err, sql.ErrNoRows) {
		return c, false, nil
	}
	c.Seq, c.PurgedSeq = uint64(seq), uint64(purged)
	return c, err == nil, err
}

// Changes returns up to limit records of a collection with seq > since, ordered by seq, in one read
// transaction. ErrResync if since is older than the collection's purge horizon (SYNC_PROTOCOL §6).
func (s *Store) Changes(ctx context.Context, accountID, collection string, since uint64, limit int) (recs []Record, head Collection, more bool, err error) {
	return s.ChangesFrom(ctx, accountID, collection, since, 0, limit)
}

// ChangesFrom is Changes for the later pages of a full read (SYNC_PROTOCOL §6, §12.4): purged is the
// purged_seq the full read saw on its first page (0 = not a full-read continuation). A since below the
// purge horizon is answered normally when purged still equals the collection's purged_seq (nothing
// was compacted or reset since the full read began); otherwise ErrResync.
func (s *Store) ChangesFrom(ctx context.Context, accountID, collection string, since, purged uint64, limit int) (recs []Record, head Collection, more bool, err error) {
	tx, err := s.r.BeginTx(ctx, &sql.TxOptions{ReadOnly: true})
	if err != nil {
		return nil, head, false, err
	}
	defer tx.Rollback()
	head, _, err = getCollection(ctx, tx, accountID, collection)
	if err != nil {
		return nil, head, false, err
	}
	if since > 0 && since < head.PurgedSeq && (purged == 0 || purged != head.PurgedSeq) {
		return nil, head, false, ErrResync
	}
	rows, err := tx.QueryContext(ctx, `SELECT record_id, version, seq, deleted, payload, modified_ms, expires_ms FROM records
		WHERE account_id = ? AND collection = ? AND seq > ? ORDER BY seq LIMIT ?`, accountID, collection, int64(since), limit+1)
	if err != nil {
		return nil, head, false, err
	}
	defer rows.Close()
	for rows.Next() {
		var r Record
		var ver, seq, del int64
		if err := rows.Scan(&r.RecordID, &ver, &seq, &del, &r.Payload, &r.ModifiedMs, &r.ExpiresMs); err != nil {
			return nil, head, false, err
		}
		r.Version, r.Seq, r.Deleted = uint64(ver), uint64(seq), del != 0
		recs = append(recs, r)
	}
	if err := rows.Err(); err != nil {
		return nil, head, false, err
	}
	if len(recs) > limit {
		recs, more = recs[:limit], true
	}
	return recs, head, more, nil
}

// BatchLimits are enforced while applying a batch.
type BatchLimits struct {
	MaxRecordBytes int
	MaxCollections int
	QuotaBytes     int64
	QuotaRecords   int64
}

// ApplyBatch applies ops in order in one transaction. Each op succeeds or conflicts on its own.
// Returns the results and the collection head after the batch.
func (s *Store) ApplyBatch(ctx context.Context, accountID, collection string, ops []WriteOp, lim BatchLimits) ([]WriteResult, uint64, error) {
	results := make([]WriteResult, len(ops))
	var head uint64
	now := s.nowMs()
	err := s.tx(ctx, func(tx *sql.Tx) error {
		c, exists, err := getCollection(ctx, tx, accountID, collection)
		if err != nil {
			return err
		}
		var totalBytes, totalRecords, nColl int64
		if err := tx.QueryRowContext(ctx, `SELECT COALESCE(SUM(bytes), 0), COALESCE(SUM(records), 0), COUNT(*) FROM collections WHERE account_id = ?`, accountID).
			Scan(&totalBytes, &totalRecords, &nColl); err != nil {
			return err
		}
		if !exists {
			if lim.MaxCollections > 0 && nColl >= int64(lim.MaxCollections) {
				return ErrTooMany
			}
			if _, err := tx.ExecContext(ctx, `INSERT INTO collections(account_id, name) VALUES(?, ?)`, accountID, collection); err != nil {
				return err
			}
		}
		seq := c.Seq
		for i, op := range ops {
			res := &results[i]
			if lim.MaxRecordBytes > 0 && len(op.Payload) > lim.MaxRecordBytes {
				*res = WriteResult{Status: Rejected, Error: "record_too_large"}
				continue
			}
			// Idempotency: an op ID applied before answers its original result.
			var opColl, opRec string
			var opVer, opSeq int64
			err := tx.QueryRowContext(ctx, `SELECT collection, record_id, version, seq FROM ops WHERE account_id = ? AND op_id = ?`, accountID, op.OpID).
				Scan(&opColl, &opRec, &opVer, &opSeq)
			if err == nil {
				if opColl != collection || opRec != op.RecordID {
					*res = WriteResult{Status: Rejected, Error: "op_id_reused"}
				} else {
					*res = WriteResult{Status: Applied, Version: uint64(opVer), Seq: uint64(opSeq), Replayed: true}
				}
				continue
			} else if !errors.Is(err, sql.ErrNoRows) {
				return err
			}
			var cur Record
			var curVer, curSeq, curDel int64
			err = tx.QueryRowContext(ctx, `SELECT version, seq, deleted, payload, modified_ms, expires_ms FROM records WHERE account_id = ? AND collection = ? AND record_id = ?`,
				accountID, collection, op.RecordID).Scan(&curVer, &curSeq, &curDel, &cur.Payload, &cur.ModifiedMs, &cur.ExpiresMs)
			found := err == nil
			if err != nil && !errors.Is(err, sql.ErrNoRows) {
				return err
			}
			cur.RecordID, cur.Version, cur.Seq, cur.Deleted = op.RecordID, uint64(curVer), uint64(curSeq), curDel != 0
			if cur.Version != op.ExpectedVersion {
				*res = WriteResult{Status: Conflict}
				if found {
					rc := cur
					res.Current = &rc
				}
				continue
			}
			oldSize := int64(0)
			if found {
				oldSize = int64(len(cur.Payload))
			}
			newBytes := totalBytes - oldSize + int64(len(op.Payload))
			newRecords := totalRecords
			if !found {
				newRecords++
			}
			if (lim.QuotaBytes > 0 && newBytes > lim.QuotaBytes && newBytes > totalBytes) ||
				(lim.QuotaRecords > 0 && newRecords > lim.QuotaRecords && !found) {
				*res = WriteResult{Status: Rejected, Error: "quota_exceeded"}
				continue
			}
			seq++
			ver := op.ExpectedVersion + 1
			var exp int64
			if op.TTLSeconds > 0 {
				exp = now + int64(op.TTLSeconds)*1000
			}
			del := 0
			if op.Deleted {
				del = 1
			}
			if _, err := tx.ExecContext(ctx, `INSERT INTO records(account_id, collection, record_id, version, seq, deleted, payload, modified_ms, expires_ms)
				VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?)
				ON CONFLICT(account_id, collection, record_id) DO UPDATE SET version = excluded.version, seq = excluded.seq,
				deleted = excluded.deleted, payload = excluded.payload, modified_ms = excluded.modified_ms, expires_ms = excluded.expires_ms`,
				accountID, collection, op.RecordID, int64(ver), int64(seq), del, op.Payload, now, exp); err != nil {
				return err
			}
			if _, err := tx.ExecContext(ctx, `INSERT INTO ops(account_id, op_id, collection, record_id, version, seq, created_ms) VALUES(?, ?, ?, ?, ?, ?, ?)`,
				accountID, op.OpID, collection, op.RecordID, int64(ver), int64(seq), now); err != nil {
				return err
			}
			c.Bytes += int64(len(op.Payload)) - oldSize
			if !found {
				c.Records++
			}
			totalBytes, totalRecords = newBytes, newRecords
			*res = WriteResult{Status: Applied, Version: ver, Seq: seq}
		}
		head = seq
		_, err = tx.ExecContext(ctx, `UPDATE collections SET seq = ?, records = ?, bytes = ? WHERE account_id = ? AND name = ?`,
			int64(seq), c.Records, c.Bytes, accountID, collection)
		return err
	})
	if err != nil {
		return nil, 0, err
	}
	return results, head, nil
}

// ResetCollection deletes all records of a collection; seq stays, purged_seq = seq (SYNC_PROTOCOL §6).
func (s *Store) ResetCollection(ctx context.Context, accountID, collection string) (Collection, error) {
	var c Collection
	err := s.tx(ctx, func(tx *sql.Tx) error {
		if _, err := tx.ExecContext(ctx, `DELETE FROM records WHERE account_id = ? AND collection = ?`, accountID, collection); err != nil {
			return err
		}
		if _, err := tx.ExecContext(ctx, `DELETE FROM ops WHERE account_id = ? AND collection = ?`, accountID, collection); err != nil {
			return err
		}
		if _, err := tx.ExecContext(ctx, `UPDATE collections SET purged_seq = seq, records = 0, bytes = 0 WHERE account_id = ? AND name = ?`, accountID, collection); err != nil {
			return err
		}
		var err error
		c, _, err = getCollection(ctx, tx, accountID, collection)
		return err
	})
	return c, err
}
