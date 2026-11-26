// Package store keeps the sync server's state in SQLite (WAL): accounts, devices, tokens, key bundles,
// collections and encrypted records (docs/SYNC_PROTOCOL.md §4, §14). It never sees plaintext.
package store

import (
	"context"
	"crypto/rand"
	"database/sql"
	"encoding/base64"
	"errors"
	"fmt"
	"net/url"
	"os"
	"path/filepath"
	"time"

	_ "modernc.org/sqlite" // registers the "sqlite" driver (pure Go)
)

// Store is safe for concurrent use. Writes go through one connection (SQLite has one writer anyway);
// reads use a small pool of read-only connections.
type Store struct {
	path     string
	w        *sql.DB
	r        *sql.DB
	serverID string
	secret   []byte // server secret for fake login salts (SYNC_PROTOCOL §7.5), never leaves the server
	now      func() time.Time
}

var (
	ErrNotFound       = errors.New("not found")
	ErrConflict       = errors.New("conflict")
	ErrInvalidToken   = errors.New("invalid or used setup token")
	ErrResync         = errors.New("resync required")
	ErrQuota          = errors.New("quota exceeded")
	ErrTooMany        = errors.New("too many collections")
	ErrDuplicateKey   = errors.New("device key already enrolled")
	ErrSchemaTooNew   = errors.New("database schema is newer than this server")
	ErrRevoked        = errors.New("device revoked")
	ErrAccountMissing = errors.New("account not found")
	ErrUsernameTaken  = errors.New("username taken")
	ErrAmbiguous      = errors.New("matches a username and a different account ID")
)

// Options tune limits that the store enforces itself.
type Options struct {
	MaxCollections      int
	QuotaBytes          int64
	QuotaRecords        int64
	Now                 func() time.Time // injectable clock (tests)
	SkipSynchronousFull bool             // tests only: faster fsync settings
}

func dsn(path string, readOnly bool, syncFull bool) string {
	q := url.Values{}
	q.Add("_pragma", "busy_timeout(10000)")
	q.Add("_pragma", "foreign_keys(1)")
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

// Open opens (creating if needed) the database at path and applies migrations.
func Open(path string, opt Options) (*Store, error) {
	if opt.Now == nil {
		opt.Now = time.Now
	}
	if err := os.MkdirAll(filepath.Dir(path), 0o700); err != nil {
		return nil, err
	}
	w, err := sql.Open("sqlite", dsn(path, false, !opt.SkipSynchronousFull))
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
	r, err := sql.Open("sqlite", dsn(path, true, !opt.SkipSynchronousFull))
	if err != nil {
		w.Close()
		return nil, err
	}
	r.SetMaxOpenConns(4)
	r.SetMaxIdleConns(4)
	s := &Store{path: path, w: w, r: r, now: opt.Now}
	if err := s.loadServerID(); err != nil {
		s.Close()
		return nil, err
	}
	if err := s.loadSecret(); err != nil {
		s.Close()
		return nil, err
	}
	_ = os.Chmod(path, 0o600)
	return s, nil
}

func (s *Store) Close() error {
	var errs []error
	if s.r != nil {
		errs = append(errs, s.r.Close())
	}
	if s.w != nil {
		// Checkpoint so a stopped server leaves a self-contained file behind.
		_, _ = s.w.Exec("PRAGMA wal_checkpoint(TRUNCATE)")
		errs = append(errs, s.w.Close())
	}
	return errors.Join(errs...)
}

// Path of the database file.
func (s *Store) Path() string { return s.path }

// ServerID is the random identity of this server instance (SYNC_PROTOCOL §2).
func (s *Store) ServerID() string { return s.serverID }

func (s *Store) nowMs() int64 { return s.now().UnixMilli() }

// Secret returns the 32-byte server secret (fake login salts, SYNC_PROTOCOL §7.5).
func (s *Store) Secret() []byte { return s.secret }

func (s *Store) loadSecret() error {
	var fresh [32]byte
	if _, err := rand.Read(fresh[:]); err != nil {
		return err
	}
	// OR IGNORE: the admin CLI may open the database while the server does.
	if _, err := s.w.Exec(`INSERT OR IGNORE INTO meta(key, value) VALUES('login_secret', ?)`, base64.RawURLEncoding.EncodeToString(fresh[:])); err != nil {
		return err
	}
	var v string
	if err := s.w.QueryRow(`SELECT value FROM meta WHERE key = 'login_secret'`).Scan(&v); err != nil {
		return err
	}
	b, err := base64.RawURLEncoding.DecodeString(v)
	if err != nil || len(b) != 32 {
		return errors.New("meta login_secret is malformed")
	}
	s.secret = b
	return nil
}

func (s *Store) loadServerID() error {
	var id string
	err := s.w.QueryRow(`SELECT value FROM meta WHERE key = 'server_id'`).Scan(&id)
	if errors.Is(err, sql.ErrNoRows) {
		id = NewID()
		if _, err := s.w.Exec(`INSERT INTO meta(key, value) VALUES('server_id', ?)`, id); err != nil {
			return err
		}
	} else if err != nil {
		return err
	}
	s.serverID = id
	return nil
}

// NewID returns 16 random bytes as base64url without padding (22 characters).
func NewID() string {
	var b [16]byte
	if _, err := rand.Read(b[:]); err != nil {
		panic(err)
	}
	return base64.RawURLEncoding.EncodeToString(b[:])
}

// Ping checks that the database answers (health endpoint).
func (s *Store) Ping(ctx context.Context) error {
	var one int
	return s.r.QueryRowContext(ctx, `SELECT 1`).Scan(&one)
}

func (s *Store) tx(ctx context.Context, fn func(*sql.Tx) error) error {
	tx, err := s.w.BeginTx(ctx, nil)
	if err != nil {
		return err
	}
	if err := fn(tx); err != nil {
		_ = tx.Rollback()
		return err
	}
	return tx.Commit()
}

// ---- migrations (SRV-015) ----

var migrations = []string{
	// 1: initial schema.
	`
CREATE TABLE meta (key TEXT PRIMARY KEY, value TEXT NOT NULL) STRICT;
CREATE TABLE accounts (
  id TEXT PRIMARY KEY,
  created_ms INTEGER NOT NULL,
  key_bundle BLOB NOT NULL,
  key_version INTEGER NOT NULL,
  key_epoch INTEGER NOT NULL,
  recovery_kdf INTEGER NOT NULL,
  recovery_ops INTEGER NOT NULL,
  recovery_mem INTEGER NOT NULL,
  recovery_salt BLOB NOT NULL,
  recovery_auth_pub BLOB NOT NULL
) STRICT;
CREATE TABLE setup_tokens (
  token_hash BLOB PRIMARY KEY,
  created_ms INTEGER NOT NULL,
  expires_ms INTEGER NOT NULL,
  used_ms INTEGER NOT NULL DEFAULT 0,
  account_id TEXT NOT NULL DEFAULT '',
  note TEXT NOT NULL DEFAULT ''
) STRICT;
CREATE TABLE devices (
  id TEXT PRIMARY KEY,
  account_id TEXT NOT NULL REFERENCES accounts(id) ON DELETE CASCADE,
  name TEXT NOT NULL,
  platform TEXT NOT NULL,
  sign_pub BLOB NOT NULL UNIQUE,
  box_pub BLOB NOT NULL,
  cert BLOB NOT NULL DEFAULT x'',
  created_ms INTEGER NOT NULL,
  last_seen_ms INTEGER NOT NULL,
  revoked_ms INTEGER NOT NULL DEFAULT 0,
  enrolled_via TEXT NOT NULL
) STRICT;
CREATE INDEX devices_account ON devices(account_id);
CREATE TABLE sealed_keys (
  device_id TEXT NOT NULL REFERENCES devices(id) ON DELETE CASCADE,
  epoch INTEGER NOT NULL,
  sealed BLOB NOT NULL,
  PRIMARY KEY (device_id, epoch)
) STRICT;
CREATE TABLE tokens (
  token_hash BLOB PRIMARY KEY,
  device_id TEXT NOT NULL REFERENCES devices(id) ON DELETE CASCADE,
  expires_ms INTEGER NOT NULL
) STRICT;
CREATE INDEX tokens_device ON tokens(device_id);
CREATE TABLE collections (
  account_id TEXT NOT NULL REFERENCES accounts(id) ON DELETE CASCADE,
  name TEXT NOT NULL,
  seq INTEGER NOT NULL DEFAULT 0,
  purged_seq INTEGER NOT NULL DEFAULT 0,
  records INTEGER NOT NULL DEFAULT 0,
  bytes INTEGER NOT NULL DEFAULT 0,
  PRIMARY KEY (account_id, name)
) STRICT, WITHOUT ROWID;
CREATE TABLE records (
  account_id TEXT NOT NULL,
  collection TEXT NOT NULL,
  record_id TEXT NOT NULL,
  version INTEGER NOT NULL,
  seq INTEGER NOT NULL,
  deleted INTEGER NOT NULL,
  payload BLOB NOT NULL,
  modified_ms INTEGER NOT NULL,
  expires_ms INTEGER NOT NULL DEFAULT 0,
  PRIMARY KEY (account_id, collection, record_id),
  FOREIGN KEY (account_id, collection) REFERENCES collections(account_id, name) ON DELETE CASCADE
) STRICT;
CREATE UNIQUE INDEX records_seq ON records(account_id, collection, seq);
CREATE INDEX records_tombstones ON records(modified_ms) WHERE deleted = 1;
CREATE INDEX records_expiry ON records(expires_ms) WHERE expires_ms > 0;
CREATE TABLE ops (
  account_id TEXT NOT NULL,
  op_id BLOB NOT NULL,
  collection TEXT NOT NULL,
  record_id TEXT NOT NULL,
  version INTEGER NOT NULL,
  seq INTEGER NOT NULL,
  created_ms INTEGER NOT NULL,
  PRIMARY KEY (account_id, op_id)
) STRICT, WITHOUT ROWID;
CREATE INDEX ops_created ON ops(created_ms);
`,
	// 2: accounts with username and password (SYNC_PROTOCOL §7.0, §7.5). Setup-token accounts keep a NULL
	// username and an empty login slot.
	`
ALTER TABLE accounts ADD COLUMN username TEXT;
ALTER TABLE accounts ADD COLUMN login_kdf INTEGER NOT NULL DEFAULT 0;
ALTER TABLE accounts ADD COLUMN login_ops INTEGER NOT NULL DEFAULT 0;
ALTER TABLE accounts ADD COLUMN login_mem INTEGER NOT NULL DEFAULT 0;
ALTER TABLE accounts ADD COLUMN login_salt BLOB NOT NULL DEFAULT x'';
ALTER TABLE accounts ADD COLUMN login_auth_pub BLOB NOT NULL DEFAULT x'';
CREATE UNIQUE INDEX accounts_username ON accounts(username) WHERE username IS NOT NULL;
`,
}

// SchemaVersion is the newest schema this binary knows.
func SchemaVersion() int { return len(migrations) }

func migrate(db *sql.DB) error {
	var v int
	if err := db.QueryRow(`PRAGMA user_version`).Scan(&v); err != nil {
		return err
	}
	if v > len(migrations) {
		return fmt.Errorf("%w: database has schema %d, this server knows up to %d", ErrSchemaTooNew, v, len(migrations))
	}
	for i := v; i < len(migrations); i++ {
		tx, err := db.Begin()
		if err != nil {
			return err
		}
		if _, err := tx.Exec(migrations[i]); err != nil {
			_ = tx.Rollback()
			return fmt.Errorf("migration %d: %w", i+1, err)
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
