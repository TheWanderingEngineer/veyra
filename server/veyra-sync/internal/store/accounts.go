package store

import (
	"context"
	"crypto/rand"
	"crypto/sha256"
	"database/sql"
	"encoding/base64"
	"errors"
	"time"
)

// Device is one enrolled device (SYNC_PROTOCOL §2).
type Device struct {
	ID          string
	AccountID   string
	Name        string
	Platform    string
	SignPub     []byte
	BoxPub      []byte
	Cert        []byte
	CreatedMs   int64
	LastSeenMs  int64
	RevokedMs   int64
	EnrolledVia string
}

func (d *Device) Revoked() bool { return d.RevokedMs != 0 }

// NewDevice describes a device to enroll.
type NewDevice struct {
	Name     string
	Platform string
	SignPub  []byte
	BoxPub   []byte
	Cert     []byte
	Via      string
}

// KeyBundle is the server's view of an account's key bundle: the opaque serialized message plus the
// fields the server must read itself (recovery enrollment, SYNC_PROTOCOL §7.3).
type KeyBundle struct {
	Bundle      []byte
	Epoch       uint32
	RecoveryKDF uint32
	RecoveryOps uint64
	RecoveryMem uint64
	Salt        []byte
	AuthPub     []byte
	Login       LoginSlot // zero for accounts without a password slot
}

// LoginSlot is the part of KeyBundle.login the server reads (SYNC_PROTOCOL §3.4, §7.5, §7.6).
type LoginSlot struct {
	KDF     uint32
	Ops     uint64
	Mem     uint64
	Salt    []byte
	AuthPub []byte
}

// Present reports whether the slot exists.
func (l LoginSlot) Present() bool { return len(l.AuthPub) != 0 }

// Equal reports whether two slots have the same parameters and auth key (wrapped_ark is not compared).
func (l LoginSlot) Equal(o LoginSlot) bool {
	return l.KDF == o.KDF && l.Ops == o.Ops && l.Mem == o.Mem && string(l.Salt) == string(o.Salt) && string(l.AuthPub) == string(o.AuthPub)
}

// RecoveryParams are served without authentication.
type RecoveryParams struct {
	KDF  uint32
	Ops  uint64
	Mem  uint64
	Salt []byte
}

func hashToken(token string) []byte {
	h := sha256.Sum256([]byte(token))
	return h[:]
}

func randomToken() string {
	var b [32]byte
	if _, err := rand.Read(b[:]); err != nil {
		panic(err)
	}
	return base64.RawURLEncoding.EncodeToString(b[:])
}

// CreateSetupToken makes a one-time token that creates one account (SYNC_PROTOCOL §7.1).
func (s *Store) CreateSetupToken(ctx context.Context, ttl time.Duration, note string) (string, time.Time, error) {
	tok := randomToken()
	now := s.now()
	exp := now.Add(ttl)
	_, err := s.w.ExecContext(ctx, `INSERT INTO setup_tokens(token_hash, created_ms, expires_ms, note) VALUES(?, ?, ?, ?)`,
		hashToken(tok), now.UnixMilli(), exp.UnixMilli(), note)
	return tok, exp, err
}

func insertDevice(ctx context.Context, tx *sql.Tx, accountID string, d NewDevice, nowMs int64) (string, error) {
	id := NewID()
	_, err := tx.ExecContext(ctx, `INSERT INTO devices(id, account_id, name, platform, sign_pub, box_pub, cert, created_ms, last_seen_ms, enrolled_via)
		VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?)`, id, accountID, d.Name, d.Platform, d.SignPub, d.BoxPub, nonNil(d.Cert), nowMs, nowMs, d.Via)
	if err != nil {
		if isUniqueViolation(err) {
			return "", ErrDuplicateKey
		}
		return "", err
	}
	return id, nil
}

func nonNil(b []byte) []byte {
	if b == nil {
		return []byte{}
	}
	return b
}

// EnrollFirst consumes a setup token and creates the account with its first device.
func (s *Store) EnrollFirst(ctx context.Context, setupToken string, d NewDevice, kb KeyBundle) (accountID, deviceID string, err error) {
	now := s.nowMs()
	err = s.tx(ctx, func(tx *sql.Tx) error {
		var exp, used int64
		err := tx.QueryRowContext(ctx, `SELECT expires_ms, used_ms FROM setup_tokens WHERE token_hash = ?`, hashToken(setupToken)).Scan(&exp, &used)
		if errors.Is(err, sql.ErrNoRows) || (err == nil && (used != 0 || exp < now)) {
			return ErrInvalidToken
		}
		if err != nil {
			return err
		}
		accountID = NewID()
		if _, err := tx.ExecContext(ctx, `INSERT INTO accounts(id, created_ms, key_bundle, key_version, key_epoch, recovery_kdf, recovery_ops, recovery_mem, recovery_salt, recovery_auth_pub)
			VALUES(?, ?, ?, 1, ?, ?, ?, ?, ?, ?)`, accountID, now, kb.Bundle, kb.Epoch, kb.RecoveryKDF, int64(kb.RecoveryOps), int64(kb.RecoveryMem), kb.Salt, kb.AuthPub); err != nil {
			return err
		}
		d.Via = "setup_token"
		deviceID, err = insertDevice(ctx, tx, accountID, d, now)
		if err != nil {
			return err
		}
		_, err = tx.ExecContext(ctx, `UPDATE setup_tokens SET used_ms = ?, account_id = ? WHERE token_hash = ?`, now, accountID, hashToken(setupToken))
		return err
	})
	return accountID, deviceID, err
}

// AddDevice enrolls a further device (pairing approval or recovery).
func (s *Store) AddDevice(ctx context.Context, accountID string, d NewDevice) (string, error) {
	var id string
	err := s.tx(ctx, func(tx *sql.Tx) error {
		var one int
		if err := tx.QueryRowContext(ctx, `SELECT 1 FROM accounts WHERE id = ?`, accountID).Scan(&one); err != nil {
			if errors.Is(err, sql.ErrNoRows) {
				return ErrAccountMissing
			}
			return err
		}
		var err error
		id, err = insertDevice(ctx, tx, accountID, d, s.nowMs())
		return err
	})
	return id, err
}

const deviceCols = `id, account_id, name, platform, sign_pub, box_pub, cert, created_ms, last_seen_ms, revoked_ms, enrolled_via`

func scanDevice(sc interface{ Scan(...any) error }) (*Device, error) {
	d := &Device{}
	if err := sc.Scan(&d.ID, &d.AccountID, &d.Name, &d.Platform, &d.SignPub, &d.BoxPub, &d.Cert, &d.CreatedMs, &d.LastSeenMs, &d.RevokedMs, &d.EnrolledVia); err != nil {
		return nil, err
	}
	return d, nil
}

// GetDevice returns a device by ID (revoked devices included).
func (s *Store) GetDevice(ctx context.Context, id string) (*Device, error) {
	d, err := scanDevice(s.r.QueryRowContext(ctx, `SELECT `+deviceCols+` FROM devices WHERE id = ?`, id))
	if errors.Is(err, sql.ErrNoRows) {
		return nil, ErrNotFound
	}
	return d, err
}

// ListDevices returns the devices of an account (empty accountID: all accounts), oldest first.
func (s *Store) ListDevices(ctx context.Context, accountID string) ([]*Device, error) {
	q := `SELECT ` + deviceCols + ` FROM devices`
	args := []any{}
	if accountID != "" {
		q += ` WHERE account_id = ?`
		args = append(args, accountID)
	}
	rows, err := s.r.QueryContext(ctx, q+` ORDER BY created_ms, id`, args...)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	var out []*Device
	for rows.Next() {
		d, err := scanDevice(rows)
		if err != nil {
			return nil, err
		}
		out = append(out, d)
	}
	return out, rows.Err()
}

// RevokeDevice marks a device revoked and deletes its sealed keys (SYNC-027). Revoking an
// already revoked device is a no-op. accountID "" skips the account check (admin CLI).
func (s *Store) RevokeDevice(ctx context.Context, accountID, deviceID string) (*Device, error) {
	err := s.tx(ctx, func(tx *sql.Tx) error {
		var owner string
		err := tx.QueryRowContext(ctx, `SELECT account_id FROM devices WHERE id = ?`, deviceID).Scan(&owner)
		if errors.Is(err, sql.ErrNoRows) || (err == nil && accountID != "" && owner != accountID) {
			return ErrNotFound
		} else if err != nil {
			return err
		}
		if _, err := tx.ExecContext(ctx, `UPDATE devices SET revoked_ms = ? WHERE id = ? AND revoked_ms = 0`, s.nowMs(), deviceID); err != nil {
			return err
		}
		// Tokens stay until they expire so requests get "device_revoked" (not "unknown token");
		// every request checks the device's status.
		_, err = tx.ExecContext(ctx, `DELETE FROM sealed_keys WHERE device_id = ?`, deviceID)
		return err
	})
	if err != nil {
		return nil, err
	}
	return s.GetDevice(ctx, deviceID)
}

// SetCert stores a device certificate (SYNC_PROTOCOL §3.5).
func (s *Store) SetCert(ctx context.Context, deviceID string, cert []byte) error {
	_, err := s.w.ExecContext(ctx, `UPDATE devices SET cert = ? WHERE id = ?`, nonNil(cert), deviceID)
	return err
}

// TouchDevice records activity (minute granularity is enough; callers throttle).
func (s *Store) TouchDevice(ctx context.Context, deviceID string) error {
	now := s.nowMs() / 60000 * 60000
	_, err := s.w.ExecContext(ctx, `UPDATE devices SET last_seen_ms = ? WHERE id = ? AND last_seen_ms < ?`, now, deviceID, now)
	return err
}

// ---- access tokens (SYNC_PROTOCOL §8) ----

// CreateToken issues an access token for a device.
func (s *Store) CreateToken(ctx context.Context, deviceID string, ttl time.Duration) (string, time.Time, error) {
	tok := randomToken()
	exp := s.now().Add(ttl)
	_, err := s.w.ExecContext(ctx, `INSERT INTO tokens(token_hash, device_id, expires_ms) VALUES(?, ?, ?)`, hashToken(tok), deviceID, exp.UnixMilli())
	return tok, exp, err
}

// TokenInfo is the result of a token lookup.
type TokenInfo struct {
	Device    *Device
	ExpiresMs int64
}

// LookupToken resolves a bearer token. ErrNotFound if unknown; the caller checks expiry and revocation.
func (s *Store) LookupToken(ctx context.Context, token string) (*TokenInfo, error) {
	row := s.r.QueryRowContext(ctx, `SELECT t.expires_ms, d.id, d.account_id, d.name, d.platform, d.sign_pub, d.box_pub, d.cert, d.created_ms, d.last_seen_ms, d.revoked_ms, d.enrolled_via
		FROM tokens t JOIN devices d ON d.id = t.device_id WHERE t.token_hash = ?`, hashToken(token))
	ti := &TokenInfo{Device: &Device{}}
	d := ti.Device
	err := row.Scan(&ti.ExpiresMs, &d.ID, &d.AccountID, &d.Name, &d.Platform, &d.SignPub, &d.BoxPub, &d.Cert, &d.CreatedMs, &d.LastSeenMs, &d.RevokedMs, &d.EnrolledVia)
	if errors.Is(err, sql.ErrNoRows) {
		return nil, ErrNotFound
	}
	return ti, err
}

// ---- key bundles (SYNC_PROTOCOL §3.4) ----

// Keys is an account's key bundle and, if present, the ARK sealed for one device.
type Keys struct {
	Version uint64
	Bundle  []byte
	Epoch   uint32
	Sealed  []byte // for the asking device and the current epoch, or nil
}

func (s *Store) GetKeys(ctx context.Context, accountID, deviceID string) (*Keys, error) {
	k := &Keys{}
	var ver int64
	err := s.r.QueryRowContext(ctx, `SELECT key_version, key_bundle, key_epoch FROM accounts WHERE id = ?`, accountID).Scan(&ver, &k.Bundle, &k.Epoch)
	if errors.Is(err, sql.ErrNoRows) {
		return nil, ErrAccountMissing
	}
	if err != nil {
		return nil, err
	}
	k.Version = uint64(ver)
	err = s.r.QueryRowContext(ctx, `SELECT sealed FROM sealed_keys WHERE device_id = ? AND epoch = ?`, deviceID, k.Epoch).Scan(&k.Sealed)
	if err != nil && !errors.Is(err, sql.ErrNoRows) {
		return nil, err
	}
	return k, nil
}

// SealedKey is the ARK of one epoch sealed to one device.
type SealedKey struct {
	DeviceID string
	Epoch    uint32
	Sealed   []byte
}

// CurrentKeys is what PutKeys hands its check function: the stored slots the server verifies
// signatures with.
type CurrentKeys struct {
	Username        string // "" for setup-token accounts
	Login           LoginSlot
	RecoveryAuthPub []byte
}

// PutKeys replaces the key bundle if its version equals expected (compare-and-swap). check (may be nil)
// sees the stored slots inside the same transaction and can veto the write. Sealed keys for devices
// outside the account are ignored. Returns ErrConflict on a version mismatch.
func (s *Store) PutKeys(ctx context.Context, accountID string, expected uint64, kb KeyBundle, sealed []SealedKey, check func(*CurrentKeys) error) (uint64, error) {
	var newVer uint64
	err := s.tx(ctx, func(tx *sql.Tx) error {
		var cur, ops, mem int64
		var user sql.NullString
		ck := &CurrentKeys{}
		if err := tx.QueryRowContext(ctx, `SELECT key_version, username, login_kdf, login_ops, login_mem, login_salt, login_auth_pub, recovery_auth_pub FROM accounts WHERE id = ?`, accountID).
			Scan(&cur, &user, &ck.Login.KDF, &ops, &mem, &ck.Login.Salt, &ck.Login.AuthPub, &ck.RecoveryAuthPub); err != nil {
			if errors.Is(err, sql.ErrNoRows) {
				return ErrAccountMissing
			}
			return err
		}
		ck.Username, ck.Login.Ops, ck.Login.Mem = user.String, uint64(ops), uint64(mem)
		if uint64(cur) != expected {
			return ErrConflict
		}
		if check != nil {
			if err := check(ck); err != nil {
				return err
			}
		}
		newVer = expected + 1
		l := kb.Login
		if _, err := tx.ExecContext(ctx, `UPDATE accounts SET key_bundle = ?, key_version = ?, key_epoch = ?, recovery_kdf = ?, recovery_ops = ?, recovery_mem = ?, recovery_salt = ?, recovery_auth_pub = ?,
			login_kdf = ?, login_ops = ?, login_mem = ?, login_salt = ?, login_auth_pub = ? WHERE id = ?`,
			kb.Bundle, int64(newVer), kb.Epoch, kb.RecoveryKDF, int64(kb.RecoveryOps), int64(kb.RecoveryMem), kb.Salt, kb.AuthPub,
			l.KDF, int64(l.Ops), int64(l.Mem), nonNil(l.Salt), nonNil(l.AuthPub), accountID); err != nil {
			return err
		}
		for _, sk := range sealed {
			if _, err := tx.ExecContext(ctx, `INSERT OR REPLACE INTO sealed_keys(device_id, epoch, sealed)
				SELECT id, ?, ? FROM devices WHERE id = ? AND account_id = ? AND revoked_ms = 0`, sk.Epoch, sk.Sealed, sk.DeviceID, accountID); err != nil {
				return err
			}
		}
		return nil
	})
	return newVer, err
}

// GetRecoveryParams returns the public Argon2id parameters of an account.
func (s *Store) GetRecoveryParams(ctx context.Context, accountID string) (*RecoveryParams, []byte, error) {
	p := &RecoveryParams{}
	var ops, mem int64
	var authPub []byte
	err := s.r.QueryRowContext(ctx, `SELECT recovery_kdf, recovery_ops, recovery_mem, recovery_salt, recovery_auth_pub FROM accounts WHERE id = ?`, accountID).
		Scan(&p.KDF, &ops, &mem, &p.Salt, &authPub)
	if errors.Is(err, sql.ErrNoRows) {
		return nil, nil, ErrAccountMissing
	}
	p.Ops, p.Mem = uint64(ops), uint64(mem)
	return p, authPub, err
}

// Account summarizes one account (admin CLI).
type Account struct {
	ID        string
	Username  string
	CreatedMs int64
	Epoch     uint32
	Devices   int
	Records   int64
	Bytes     int64
}

func (s *Store) Accounts(ctx context.Context) ([]Account, error) {
	rows, err := s.r.QueryContext(ctx, `SELECT a.id, COALESCE(a.username, ''), a.created_ms, a.key_epoch,
		(SELECT COUNT(*) FROM devices d WHERE d.account_id = a.id AND d.revoked_ms = 0),
		(SELECT COALESCE(SUM(records), 0) FROM collections c WHERE c.account_id = a.id),
		(SELECT COALESCE(SUM(bytes), 0) FROM collections c WHERE c.account_id = a.id)
		FROM accounts a ORDER BY a.created_ms`)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	var out []Account
	for rows.Next() {
		var a Account
		if err := rows.Scan(&a.ID, &a.Username, &a.CreatedMs, &a.Epoch, &a.Devices, &a.Records, &a.Bytes); err != nil {
			return nil, err
		}
		out = append(out, a)
	}
	return out, rows.Err()
}

// DeleteAccount removes an account with all its devices and data (admin CLI).
func (s *Store) DeleteAccount(ctx context.Context, accountID string) error {
	return s.tx(ctx, func(tx *sql.Tx) error {
		if _, err := tx.ExecContext(ctx, `DELETE FROM records WHERE account_id = ?`, accountID); err != nil {
			return err
		}
		if _, err := tx.ExecContext(ctx, `DELETE FROM ops WHERE account_id = ?`, accountID); err != nil {
			return err
		}
		res, err := tx.ExecContext(ctx, `DELETE FROM accounts WHERE id = ?`, accountID)
		if err != nil {
			return err
		}
		if n, _ := res.RowsAffected(); n == 0 {
			return ErrAccountMissing
		}
		return nil
	})
}
