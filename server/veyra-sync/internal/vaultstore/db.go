// Package vaultstore keeps Veyra Vault and Stash on the server (docs/VAULT_SPEC.md §5, §6, §9, §10): the
// metadata in its own SQLite file vault.db (WAL, synchronous=FULL, one writer) and the encrypted contents
// as immutable files under the Vault and Stash folders, written in the crash-safe order of §10.2. It never
// sees plaintext: names, tags, notes and keys live inside envelopes only the clients can open.
package vaultstore

import (
	"context"
	"database/sql"
	"errors"
	"fmt"
	"net/url"
	"os"
	"path/filepath"
	"sync"
	"time"

	_ "modernc.org/sqlite" // "sqlite" driver (pure Go)
)

// Areas (api.proto Area).
const (
	AreaVault = 1
	AreaStash = 2
)

// Content states (stored; api.proto Content.State has the same numbers).
const (
	StateUploading = 1
	StateCommitted = 2
	StateDead      = 3
	StateDamaged   = 4
)

// Error is a protocol error with the code of docs/VAULT_SPEC.md §13; the server maps the code to an HTTP
// status.
type Error struct {
	Code string
	Msg  string
}

func (e *Error) Error() string { return e.Code + ": " + e.Msg }

func errc(code, msg string) *Error { return &Error{Code: code, Msg: msg} }

// CodeOf returns the protocol code of err ("" if it is not an *Error).
func CodeOf(err error) string {
	var e *Error
	if errors.As(err, &e) {
		return e.Code
	}
	return ""
}

var (
	ErrNotFound     = errc("not_found", "not found")
	ErrSchemaTooNew = errors.New("vault.db schema is newer than this server")
)

// Limits are the Vault and Stash limits (§6.1). DefaultLimits() gives production values.
type Limits struct {
	MaxFileBytes         uint64 // plaintext
	MaxStashItemBytes    uint64 // plaintext
	MaxNodes             int64
	MaxDepth             int
	MaxOpenUploads       int
	UploadExpiry         time.Duration
	TrashRetention       time.Duration
	VersionRetention     time.Duration
	MaxVersions          int
	MaxStashItems        int
	StashQuota           uint64 // ciphertext bytes per account
	StashMinTTL          time.Duration
	StashMaxTTL          time.Duration
	StashDefaultTTL      time.Duration
	VaultTombstones      time.Duration
	StashTombstones      time.Duration
	UnreferencedGrace    time.Duration // committed, never referenced: left alone this long
	DeadGrace            time.Duration // vault dead contents: files kept this long
	AccountQuota         uint64        // 0 = none (default for accounts without their own)
	Reserve              int64         // free disk space never used; < 0 = max(50 GiB, 5 % of the disk)
	MaxSmallContents     int
	MaxSmallContentBytes int
	MaxSmallAnswer       int
}

func DefaultLimits() Limits {
	return Limits{
		MaxFileBytes:         64 << 30,
		MaxStashItemBytes:    2 << 30,
		MaxNodes:             1_000_000,
		MaxDepth:             64,
		MaxOpenUploads:       64,
		UploadExpiry:         48 * time.Hour,
		TrashRetention:       30 * 24 * time.Hour,
		VersionRetention:     30 * 24 * time.Hour,
		MaxVersions:          20,
		MaxStashItems:        1000,
		StashQuota:           20 << 30,
		StashMinTTL:          10 * time.Minute,
		StashMaxTTL:          30 * 24 * time.Hour,
		StashDefaultTTL:      24 * time.Hour,
		VaultTombstones:      120 * 24 * time.Hour,
		StashTombstones:      31 * 24 * time.Hour,
		UnreferencedGrace:    24 * time.Hour,
		DeadGrace:            7 * 24 * time.Hour,
		AccountQuota:         0,
		Reserve:              -1,
		MaxSmallContents:     100,
		MaxSmallContentBytes: 256 << 10,
		MaxSmallAnswer:       8 << 20,
	}
}

// Options configure a Store.
type Options struct {
	VaultDir string // holds vault.db, content/, uploads/, backups/
	StashDir string // content/, uploads/
	Limits   Limits
	Now      func() time.Time
	// DiskFree reports total and free bytes of the file system holding dir (default: statfs).
	DiskFree func(dir string) (total, free uint64, err error)
	// FailPoint (tests only) is called at the named steps of the durable write order (§10.2, §10.3); an
	// error stops the operation there, as a crash would.
	FailPoint func(point string) error
	// NoReconcile skips the startup reconciliation (admin commands sharing the database with the server).
	NoReconcile         bool
	SkipSynchronousFull bool // tests only
}

// Store is safe for concurrent use.
type Store struct {
	opt    Options
	lim    Limits
	dbPath string
	w      *sql.DB
	r      *sql.DB
	locks  keyedLocks
	relMu  sync.Mutex // one relocation / scrub pass at a time
	ReconcileReport
}

func dsn(path string, readOnly, syncFull bool) string {
	q := url.Values{}
	q.Add("_pragma", "busy_timeout(10000)")
	// The container has a read-only root and no /tmp: statement journals, sorts and VACUUM INTO must keep
	// their temporary data in memory (else SQLITE_IOERR_GETTEMPPATH).
	q.Add("_pragma", "temp_store(2)")
	if syncFull {
		q.Add("_pragma", "synchronous(FULL)")
	} else {
		q.Add("_pragma", "synchronous(NORMAL)")
	}
	if readOnly {
		q.Add("_pragma", "query_only(1)")
	} else {
		q.Add("_pragma", "journal_mode(WAL)")
		q.Add("_txlock", "immediate")
	}
	return "file:" + filepath.ToSlash(path) + "?" + q.Encode()
}

// DBPath is the location of vault.db in a Vault folder.
func DBPath(vaultDir string) string { return filepath.Join(vaultDir, "vault.db") }

// Open opens (creating if needed) vault.db and the folder layout, applies migrations and, unless
// NoReconcile, runs the startup reconciliation (§10.2).
func Open(opt Options) (*Store, error) {
	if opt.Now == nil {
		opt.Now = time.Now
	}
	if opt.DiskFree == nil {
		opt.DiskFree = diskFree
	}
	if opt.Limits == (Limits{}) {
		opt.Limits = DefaultLimits()
	}
	if opt.VaultDir == "" || opt.StashDir == "" {
		return nil, errors.New("vaultstore: VaultDir and StashDir are required")
	}
	for _, d := range []string{
		opt.VaultDir, filepath.Join(opt.VaultDir, "content"), filepath.Join(opt.VaultDir, "uploads"),
		opt.StashDir, filepath.Join(opt.StashDir, "content"), filepath.Join(opt.StashDir, "uploads"),
	} {
		if err := os.MkdirAll(d, 0o700); err != nil {
			return nil, err
		}
	}
	for _, d := range []string{opt.VaultDir, opt.StashDir} {
		if err := checkWritable(d); err != nil {
			return nil, err
		}
	}
	s := &Store{opt: opt, lim: opt.Limits, dbPath: DBPath(opt.VaultDir)}
	w, err := sql.Open("sqlite", dsn(s.dbPath, false, !opt.SkipSynchronousFull))
	if err != nil {
		return nil, err
	}
	w.SetMaxOpenConns(1)
	w.SetMaxIdleConns(1)
	w.SetConnMaxLifetime(0)
	if err := migrate(w); err != nil {
		w.Close()
		return nil, err
	}
	r, err := sql.Open("sqlite", dsn(s.dbPath, true, !opt.SkipSynchronousFull))
	if err != nil {
		w.Close()
		return nil, err
	}
	r.SetMaxOpenConns(4)
	r.SetMaxIdleConns(4)
	s.w, s.r = w, r
	_ = os.Chmod(s.dbPath, 0o600)
	if !opt.NoReconcile {
		rep, err := s.Reconcile(context.Background(), false)
		if err != nil {
			s.Close()
			return nil, fmt.Errorf("vault reconcile: %w", err)
		}
		s.ReconcileReport = rep
	}
	return s, nil
}

func checkWritable(dir string) error {
	f, err := os.CreateTemp(dir, ".veyra-write-check-*")
	if err != nil {
		return fmt.Errorf("vault folder %s is not writable: %w", dir, err)
	}
	name := f.Name()
	f.Close()
	return os.Remove(name)
}

func (s *Store) Close() error {
	var errs []error
	if s.r != nil {
		errs = append(errs, s.r.Close())
	}
	if s.w != nil {
		_, _ = s.w.Exec("PRAGMA wal_checkpoint(TRUNCATE)")
		errs = append(errs, s.w.Close())
	}
	return errors.Join(errs...)
}

// Path of vault.db.
func (s *Store) Path() string { return s.dbPath }

// Limits in force.
func (s *Store) Limits() Limits { return s.lim }

func (s *Store) nowMs() int64 { return s.opt.Now().UnixMilli() }

func (s *Store) fail(point string) error {
	if s.opt.FailPoint != nil {
		return s.opt.FailPoint(point)
	}
	return nil
}

// Ping checks that vault.db answers.
func (s *Store) Ping(ctx context.Context) error {
	var one int
	return s.r.QueryRowContext(ctx, `SELECT 1`).Scan(&one)
}

// wtx is one write transaction with what has to happen after it commits.
type wtx struct {
	ctx    context.Context
	tx     *sql.Tx
	s      *Store
	now    int64
	remove []string // files to delete after commit (stash contents, purged accounts)
	sp     int
}

func (s *Store) write(ctx context.Context, fn func(*wtx) error) error {
	tx, err := s.w.BeginTx(ctx, nil)
	if err != nil {
		return err
	}
	w := &wtx{ctx: ctx, tx: tx, s: s, now: s.nowMs()}
	if err := fn(w); err != nil {
		_ = tx.Rollback()
		return err
	}
	if err := tx.Commit(); err != nil {
		return err
	}
	for _, p := range w.remove {
		if err := os.Remove(p); err != nil && !os.IsNotExist(err) {
			// Left for the next reconcile / gc; never fatal.
			continue
		}
	}
	return nil
}

func (w *wtx) exec(q string, args ...any) (sql.Result, error) {
	return w.tx.ExecContext(w.ctx, q, args...)
}
func (w *wtx) row(q string, args ...any) *sql.Row { return w.tx.QueryRowContext(w.ctx, q, args...) }

// savepoint runs fn; when keep returns false (an op that did not apply) its writes are undone.
func (w *wtx) savepoint(fn func() (keep bool, err error)) error {
	w.sp++
	name := fmt.Sprintf("op%d", w.sp)
	if _, err := w.exec("SAVEPOINT " + name); err != nil {
		return err
	}
	removed := len(w.remove)
	keep, err := fn()
	if err != nil {
		return err
	}
	if !keep {
		w.remove = w.remove[:removed]
		if _, err := w.exec("ROLLBACK TO " + name); err != nil {
			return err
		}
	}
	_, err = w.exec("RELEASE " + name)
	return err
}

func b2i(b bool) int64 {
	if b {
		return 1
	}
	return 0
}

func nonNil(b []byte) []byte {
	if b == nil {
		return []byte{}
	}
	return b
}

// ---- migrations (SRV-015 style: refuse a newer schema) ----

var migrations = []string{
	// 1: initial schema (docs/VAULT_SPEC.md §5, §10).
	`
CREATE TABLE meta (key TEXT PRIMARY KEY, value TEXT NOT NULL) STRICT;
CREATE TABLE accounts (
  account_id TEXT PRIMARY KEY,
  created_ms INTEGER NOT NULL,
  vault_seq INTEGER NOT NULL DEFAULT 0,
  vault_purged INTEGER NOT NULL DEFAULT 0,
  stash_seq INTEGER NOT NULL DEFAULT 0,
  stash_purged INTEGER NOT NULL DEFAULT 0,
  stash_ttl INTEGER NOT NULL DEFAULT 0,
  stash_ttl_ms INTEGER NOT NULL DEFAULT 0,
  keyring_version INTEGER NOT NULL DEFAULT 0,
  keyring BLOB NOT NULL DEFAULT x'',
  keyring_ms INTEGER NOT NULL DEFAULT 0,
  keyring_by TEXT NOT NULL DEFAULT '',
  prefs_version INTEGER NOT NULL DEFAULT 0,
  prefs BLOB NOT NULL DEFAULT x'',
  prefs_ms INTEGER NOT NULL DEFAULT 0,
  prefs_by TEXT NOT NULL DEFAULT '',
  quota INTEGER NOT NULL DEFAULT -1,
  live_nodes INTEGER NOT NULL DEFAULT 0,
  used_bytes INTEGER NOT NULL DEFAULT 0,
  deleting_ms INTEGER NOT NULL DEFAULT 0
) STRICT;
CREATE TABLE contents (
  content_id TEXT PRIMARY KEY,
  account_id TEXT NOT NULL,
  area INTEGER NOT NULL,
  file_area INTEGER NOT NULL,
  state INTEGER NOT NULL,
  cipher_size INTEGER NOT NULL,
  chunk_count INTEGER NOT NULL,
  received INTEGER NOT NULL DEFAULT 0,
  chunk_hashes BLOB NOT NULL DEFAULT x'',
  manifest_hash BLOB NOT NULL DEFAULT x'',
  refs INTEGER NOT NULL DEFAULT 0,
  created_ms INTEGER NOT NULL,
  touched_ms INTEGER NOT NULL,
  committed_ms INTEGER NOT NULL DEFAULT 0,
  dead_ms INTEGER NOT NULL DEFAULT 0,
  scrubbed_ms INTEGER NOT NULL DEFAULT 0
) STRICT;
CREATE INDEX contents_account ON contents(account_id, area, state);
CREATE INDEX contents_unref ON contents(state, committed_ms) WHERE refs = 0;
CREATE INDEX contents_reloc ON contents(content_id) WHERE area != file_area;
CREATE TABLE upload_chunks (
  content_id TEXT NOT NULL,
  idx INTEGER NOT NULL,
  sha BLOB NOT NULL,
  PRIMARY KEY (content_id, idx)
) STRICT, WITHOUT ROWID;
CREATE TABLE nodes (
  account_id TEXT NOT NULL,
  node_id TEXT NOT NULL,
  parent_id TEXT NOT NULL,
  folder INTEGER NOT NULL,
  version INTEGER NOT NULL,
  seq INTEGER NOT NULL,
  name_tag TEXT NOT NULL,
  meta BLOB NOT NULL,
  meta_gen INTEGER NOT NULL,
  content_id TEXT NOT NULL DEFAULT '',
  thumb_id TEXT NOT NULL DEFAULT '',
  trashed_ms INTEGER NOT NULL DEFAULT 0,
  in_trash INTEGER NOT NULL DEFAULT 0,
  created_ms INTEGER NOT NULL,
  modified_ms INTEGER NOT NULL,
  created_by TEXT NOT NULL,
  modified_by TEXT NOT NULL,
  last_op BLOB NOT NULL,
  deleted INTEGER NOT NULL DEFAULT 0,
  PRIMARY KEY (account_id, node_id)
) STRICT;
CREATE UNIQUE INDEX nodes_seq ON nodes(account_id, seq);
CREATE UNIQUE INDEX nodes_name ON nodes(account_id, parent_id, name_tag) WHERE deleted = 0 AND trashed_ms = 0;
CREATE INDEX nodes_children ON nodes(account_id, parent_id) WHERE deleted = 0;
CREATE INDEX nodes_content ON nodes(account_id, content_id) WHERE content_id != '';
CREATE INDEX nodes_thumb ON nodes(account_id, thumb_id) WHERE thumb_id != '';
CREATE INDEX nodes_trash ON nodes(trashed_ms) WHERE trashed_ms > 0 AND deleted = 0;
CREATE INDEX nodes_tombstones ON nodes(modified_ms) WHERE deleted = 1;
CREATE TABLE versions (
  account_id TEXT NOT NULL,
  node_id TEXT NOT NULL,
  version INTEGER NOT NULL,
  parent_id TEXT NOT NULL,
  folder INTEGER NOT NULL,
  meta BLOB NOT NULL,
  content_id TEXT NOT NULL,
  thumb_id TEXT NOT NULL,
  replaced_ms INTEGER NOT NULL,
  replaced_by TEXT NOT NULL,
  PRIMARY KEY (account_id, node_id, version)
) STRICT;
CREATE INDEX versions_age ON versions(replaced_ms);
CREATE INDEX versions_content ON versions(account_id, content_id);
CREATE INDEX versions_thumb ON versions(account_id, thumb_id) WHERE thumb_id != '';
CREATE TABLE stash_items (
  account_id TEXT NOT NULL,
  item_id TEXT NOT NULL,
  version INTEGER NOT NULL,
  seq INTEGER NOT NULL,
  meta BLOB NOT NULL,
  meta_gen INTEGER NOT NULL,
  content_id TEXT NOT NULL DEFAULT '',
  thumb_id TEXT NOT NULL DEFAULT '',
  created_ms INTEGER NOT NULL,
  created_by TEXT NOT NULL,
  modified_ms INTEGER NOT NULL,
  last_op BLOB NOT NULL,
  deleted INTEGER NOT NULL DEFAULT 0,
  PRIMARY KEY (account_id, item_id)
) STRICT;
CREATE UNIQUE INDEX stash_seq ON stash_items(account_id, seq);
CREATE INDEX stash_live ON stash_items(account_id, created_ms) WHERE deleted = 0;
CREATE INDEX stash_tombstones ON stash_items(modified_ms) WHERE deleted = 1;
CREATE INDEX stash_content ON stash_items(account_id, content_id) WHERE content_id != '' AND deleted = 0;
`,
}

// SchemaVersion is the newest vault.db schema this binary knows.
func SchemaVersion() int { return len(migrations) }

func migrate(db *sql.DB) error {
	var v int
	if err := db.QueryRow(`PRAGMA user_version`).Scan(&v); err != nil {
		return err
	}
	if v > len(migrations) {
		return fmt.Errorf("%w: vault.db has schema %d, this server knows up to %d", ErrSchemaTooNew, v, len(migrations))
	}
	for i := v; i < len(migrations); i++ {
		tx, err := db.Begin()
		if err != nil {
			return err
		}
		if _, err := tx.Exec(migrations[i]); err != nil {
			_ = tx.Rollback()
			return fmt.Errorf("vault migration %d: %w", i+1, err)
		}
		if _, err := tx.Exec(fmt.Sprintf(`PRAGMA user_version = %d`, i+1)); err != nil {
			_ = tx.Rollback()
			return err
		}
		if err := tx.Commit(); err != nil {
			return err
		}
	}
	return nil
}

// ---- accounts ----

// account is the per-account row (created on first use).
type account struct {
	vaultSeq, vaultPurged, stashSeq, stashPurged uint64
	stashTTL                                     int64
	quota                                        int64
	liveNodes                                    int64
	used                                         int64
	deleting                                     int64
}

func (w *wtx) ensureAccount(acc string) (*account, error) {
	if _, err := w.exec(`INSERT OR IGNORE INTO accounts(account_id, created_ms) VALUES(?, ?)`, acc, w.now); err != nil {
		return nil, err
	}
	a := &account{}
	var vs, vp, ss, sp int64
	err := w.row(`SELECT vault_seq, vault_purged, stash_seq, stash_purged, stash_ttl, quota, live_nodes, used_bytes, deleting_ms FROM accounts WHERE account_id = ?`, acc).
		Scan(&vs, &vp, &ss, &sp, &a.stashTTL, &a.quota, &a.liveNodes, &a.used, &a.deleting)
	if err != nil {
		return nil, err
	}
	a.vaultSeq, a.vaultPurged, a.stashSeq, a.stashPurged = uint64(vs), uint64(vp), uint64(ss), uint64(sp)
	if a.deleting != 0 {
		return nil, errc("not_found", "account is being deleted")
	}
	return a, nil
}

func (w *wtx) nextVaultSeq(acc string) (uint64, error) {
	var seq int64
	err := w.row(`UPDATE accounts SET vault_seq = vault_seq + 1 WHERE account_id = ? RETURNING vault_seq`, acc).Scan(&seq)
	return uint64(seq), err
}

func (w *wtx) nextStashSeq(acc string) (uint64, error) {
	var seq int64
	err := w.row(`UPDATE accounts SET stash_seq = stash_seq + 1 WHERE account_id = ? RETURNING stash_seq`, acc).Scan(&seq)
	return uint64(seq), err
}

func (w *wtx) addUsed(acc string, delta int64) error {
	if delta == 0 {
		return nil
	}
	_, err := w.exec(`UPDATE accounts SET used_bytes = MAX(0, used_bytes + ?) WHERE account_id = ?`, delta, acc)
	return err
}

// effectiveQuota is the account's own quota, else the server default (0 = none).
func (s *Store) effectiveQuota(own int64) uint64 {
	if own >= 0 {
		return uint64(own)
	}
	return s.lim.AccountQuota
}

// Heads are an account's sequence numbers and CAS versions (events, info).
type Heads struct {
	VaultSeq, StashSeq, KeyringVersion, PrefsVersion uint64
	StashTTL                                         uint32
}

// Heads returns the account's heads (zeros for an account that never used the Vault).
func (s *Store) Heads(ctx context.Context, acc string) (Heads, error) {
	var h Heads
	var vs, ss, kv, pv, ttl int64
	err := s.r.QueryRowContext(ctx, `SELECT vault_seq, stash_seq, keyring_version, prefs_version, stash_ttl FROM accounts WHERE account_id = ?`, acc).
		Scan(&vs, &ss, &kv, &pv, &ttl)
	if errors.Is(err, sql.ErrNoRows) {
		h.StashTTL = uint32(s.lim.StashDefaultTTL.Seconds())
		return h, nil
	}
	if err != nil {
		return h, err
	}
	h.VaultSeq, h.StashSeq, h.KeyringVersion, h.PrefsVersion = uint64(vs), uint64(ss), uint64(kv), uint64(pv)
	h.StashTTL = s.ttlSeconds(ttl)
	return h, nil
}

func (s *Store) ttlSeconds(stored int64) uint32 {
	if stored <= 0 {
		return uint32(s.lim.StashDefaultTTL.Seconds())
	}
	return uint32(stored)
}

// SetQuota sets an account's quota in bytes (0 = none, -1 = server default) (admin).
func (s *Store) SetQuota(ctx context.Context, acc string, quota int64) error {
	return s.write(ctx, func(w *wtx) error {
		if _, err := w.ensureAccount(acc); err != nil {
			return err
		}
		_, err := w.exec(`UPDATE accounts SET quota = ? WHERE account_id = ?`, quota, acc)
		return err
	})
}

// AccountIDs lists the accounts known to vault.db.
func (s *Store) AccountIDs(ctx context.Context) ([]string, error) {
	rows, err := s.r.QueryContext(ctx, `SELECT account_id FROM accounts ORDER BY created_ms`)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	var out []string
	for rows.Next() {
		var id string
		if err := rows.Scan(&id); err != nil {
			return nil, err
		}
		out = append(out, id)
	}
	return out, rows.Err()
}
