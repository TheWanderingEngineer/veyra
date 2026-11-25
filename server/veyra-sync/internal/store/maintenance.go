package store

import (
	"context"
	"database/sql"
	"fmt"
	"os"
	"path/filepath"
	"sort"
	"strings"
	"time"
)

// CompactStats reports what Compact removed.
type CompactStats struct {
	Tombstones     int64 // expired tombstones and expired records
	Ops            int64
	Tokens         int64
	SetupTokens    int64
	TouchedCollect int
}

// Compact removes expired tombstones/records (raising purged_seq), old op IDs, expired tokens and old
// setup tokens (SRV-016, SYNC_PROTOCOL §6).
func (s *Store) Compact(ctx context.Context, tombstoneRetention, opRetention time.Duration) (CompactStats, error) {
	var st CompactStats
	now := s.nowMs()
	tombCutoff := now - tombstoneRetention.Milliseconds()
	opCutoff := now - opRetention.Milliseconds()
	const cond = `((deleted = 1 AND modified_ms < ?1) OR (expires_ms > 0 AND expires_ms < ?2))`
	err := s.tx(ctx, func(tx *sql.Tx) error {
		rows, err := tx.QueryContext(ctx, `SELECT account_id, collection, MAX(seq), COUNT(*), SUM(length(payload)) FROM records WHERE `+cond+` GROUP BY account_id, collection`, tombCutoff, now)
		if err != nil {
			return err
		}
		type agg struct {
			acc, coll string
			maxSeq, n int64
			bytes     int64
		}
		var aggs []agg
		for rows.Next() {
			var a agg
			if err := rows.Scan(&a.acc, &a.coll, &a.maxSeq, &a.n, &a.bytes); err != nil {
				rows.Close()
				return err
			}
			aggs = append(aggs, a)
		}
		rows.Close()
		if err := rows.Err(); err != nil {
			return err
		}
		for _, a := range aggs {
			if _, err := tx.ExecContext(ctx, `UPDATE collections SET purged_seq = MAX(purged_seq, ?), records = records - ?, bytes = bytes - ? WHERE account_id = ? AND name = ?`,
				a.maxSeq, a.n, a.bytes, a.acc, a.coll); err != nil {
				return err
			}
			st.Tombstones += a.n
		}
		st.TouchedCollect = len(aggs)
		if _, err := tx.ExecContext(ctx, `DELETE FROM records WHERE `+cond, tombCutoff, now); err != nil {
			return err
		}
		res, err := tx.ExecContext(ctx, `DELETE FROM ops WHERE created_ms < ?`, opCutoff)
		if err != nil {
			return err
		}
		st.Ops, _ = res.RowsAffected()
		res, err = tx.ExecContext(ctx, `DELETE FROM tokens WHERE expires_ms < ?`, now)
		if err != nil {
			return err
		}
		st.Tokens, _ = res.RowsAffected()
		res, err = tx.ExecContext(ctx, `DELETE FROM setup_tokens WHERE expires_ms < ?`, now-30*24*3600*1000)
		if err != nil {
			return err
		}
		st.SetupTokens, _ = res.RowsAffected()
		return nil
	})
	if err == nil {
		_, _ = s.w.ExecContext(ctx, `PRAGMA optimize`)
	}
	return st, err
}

// Vacuum rebuilds the database file to return free pages to the disk (after deleting accounts).
func (s *Store) Vacuum(ctx context.Context) error {
	if _, err := s.w.ExecContext(ctx, `VACUUM`); err != nil {
		return err
	}
	_, err := s.w.ExecContext(ctx, `PRAGMA wal_checkpoint(TRUNCATE)`)
	return err
}

// Stats are the numbers shown by `veyra-sync admin stats`.
type Stats struct {
	Accounts, Devices, RevokedDevices, Records, Tombstones int64
	PayloadBytes, FileBytes, WALBytes                      int64
	SchemaVersion                                          int
}

func (s *Store) Stats(ctx context.Context) (Stats, error) {
	var st Stats
	q := func(dst *int64, sql string) error { return s.r.QueryRowContext(ctx, sql).Scan(dst) }
	for _, x := range []struct {
		dst *int64
		sql string
	}{
		{&st.Accounts, `SELECT COUNT(*) FROM accounts`},
		{&st.Devices, `SELECT COUNT(*) FROM devices WHERE revoked_ms = 0`},
		{&st.RevokedDevices, `SELECT COUNT(*) FROM devices WHERE revoked_ms != 0`},
		{&st.Records, `SELECT COUNT(*) FROM records`},
		{&st.Tombstones, `SELECT COUNT(*) FROM records WHERE deleted = 1`},
		{&st.PayloadBytes, `SELECT COALESCE(SUM(length(payload)), 0) FROM records`},
	} {
		if err := q(x.dst, x.sql); err != nil {
			return st, err
		}
	}
	if fi, err := os.Stat(s.path); err == nil {
		st.FileBytes = fi.Size()
	}
	if fi, err := os.Stat(s.path + "-wal"); err == nil {
		st.WALBytes = fi.Size()
	}
	var v int64
	if err := q(&v, `PRAGMA user_version`); err != nil {
		return st, err
	}
	st.SchemaVersion = int(v)
	return st, nil
}

// Verify runs PRAGMA integrity_check on the live database (or on another file if path != "").
func (s *Store) Verify(ctx context.Context) error { return VerifyFile(ctx, s.path) }

// VerifyFile opens a database file read-only and checks its integrity and schema version.
func VerifyFile(ctx context.Context, path string) error {
	db, err := sql.Open("sqlite", "file:"+filepath.ToSlash(path)+"?mode=ro&_pragma=query_only(1)")
	if err != nil {
		return err
	}
	defer db.Close()
	rows, err := db.QueryContext(ctx, `PRAGMA integrity_check`)
	if err != nil {
		return err
	}
	defer rows.Close()
	var msgs []string
	for rows.Next() {
		var m string
		if err := rows.Scan(&m); err != nil {
			return err
		}
		msgs = append(msgs, m)
	}
	if err := rows.Err(); err != nil {
		return err
	}
	if len(msgs) != 1 || msgs[0] != "ok" {
		return fmt.Errorf("integrity_check: %s", strings.Join(msgs, "; "))
	}
	var v int
	if err := db.QueryRowContext(ctx, `PRAGMA user_version`).Scan(&v); err != nil {
		return err
	}
	if v < 1 || v > SchemaVersion() {
		return fmt.Errorf("unexpected schema version %d", v)
	}
	return nil
}

const backupPrefix = "veyra-sync-"

// Backup writes a consistent online snapshot (VACUUM INTO) to dir, verifies it and keeps the newest
// `keep` snapshots (SRV-014). Returns the new file's path.
func (s *Store) Backup(ctx context.Context, dir string, keep int) (string, error) {
	if err := os.MkdirAll(dir, 0o700); err != nil {
		return "", err
	}
	name := backupPrefix + s.now().UTC().Format("20060102-150405") + ".db"
	final := filepath.Join(dir, name)
	tmp := final + ".partial"
	_ = os.Remove(tmp)
	// A separate connection so the snapshot does not hold the writer.
	db, err := sql.Open("sqlite", dsn(s.path, false, true))
	if err != nil {
		return "", err
	}
	defer db.Close()
	if _, err := db.ExecContext(ctx, `VACUUM INTO ?`, tmp); err != nil {
		_ = os.Remove(tmp)
		return "", fmt.Errorf("vacuum into: %w", err)
	}
	if err := VerifyFile(ctx, tmp); err != nil {
		_ = os.Remove(tmp)
		return "", fmt.Errorf("backup verification failed: %w", err)
	}
	_ = os.Chmod(tmp, 0o600)
	if err := os.Rename(tmp, final); err != nil {
		return "", err
	}
	if keep > 0 {
		if err := rotateBackups(dir, keep); err != nil {
			return final, err
		}
	}
	return final, nil
}

// ListBackups returns backup files in dir, newest first.
func ListBackups(dir string) ([]string, error) {
	ents, err := os.ReadDir(dir)
	if err != nil {
		if os.IsNotExist(err) {
			return nil, nil
		}
		return nil, err
	}
	var names []string
	for _, e := range ents {
		n := e.Name()
		if !e.IsDir() && strings.HasPrefix(n, backupPrefix) && strings.HasSuffix(n, ".db") {
			names = append(names, n)
		}
	}
	sort.Sort(sort.Reverse(sort.StringSlice(names)))
	for i := range names {
		names[i] = filepath.Join(dir, names[i])
	}
	return names, nil
}

func rotateBackups(dir string, keep int) error {
	files, err := ListBackups(dir)
	if err != nil {
		return err
	}
	for i := keep; i < len(files); i++ {
		if err := os.Remove(files[i]); err != nil {
			return err
		}
	}
	return nil
}
