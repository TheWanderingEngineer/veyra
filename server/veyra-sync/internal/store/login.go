package store

import (
	"context"
	"database/sql"
	"errors"
)

// Accounts with username and password (SYNC_PROTOCOL §7.0, §7.5–§7.7).

// Register creates an account with a username, its password slot and its first device. With
// requireToken the setup token must be valid and is consumed in the same transaction. Returns
// ErrInvalidToken, ErrUsernameTaken or ErrDuplicateKey.
func (s *Store) Register(ctx context.Context, username string, requireToken bool, setupToken string, d NewDevice, kb KeyBundle) (accountID, deviceID string, err error) {
	now := s.nowMs()
	err = s.tx(ctx, func(tx *sql.Tx) error {
		if requireToken {
			var exp, used int64
			err := tx.QueryRowContext(ctx, `SELECT expires_ms, used_ms FROM setup_tokens WHERE token_hash = ?`, hashToken(setupToken)).Scan(&exp, &used)
			if errors.Is(err, sql.ErrNoRows) || (err == nil && (used != 0 || exp < now)) {
				return ErrInvalidToken
			}
			if err != nil {
				return err
			}
		}
		var one int
		err := tx.QueryRowContext(ctx, `SELECT 1 FROM accounts WHERE username = ?`, username).Scan(&one)
		if err == nil {
			return ErrUsernameTaken
		} else if !errors.Is(err, sql.ErrNoRows) {
			return err
		}
		accountID = NewID()
		l := kb.Login
		if _, err := tx.ExecContext(ctx, `INSERT INTO accounts(id, created_ms, key_bundle, key_version, key_epoch, recovery_kdf, recovery_ops, recovery_mem, recovery_salt, recovery_auth_pub,
			username, login_kdf, login_ops, login_mem, login_salt, login_auth_pub)
			VALUES(?, ?, ?, 1, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)`, accountID, now, kb.Bundle, kb.Epoch, kb.RecoveryKDF, int64(kb.RecoveryOps), int64(kb.RecoveryMem), kb.Salt, kb.AuthPub,
			username, l.KDF, int64(l.Ops), int64(l.Mem), nonNil(l.Salt), nonNil(l.AuthPub)); err != nil {
			if isUniqueViolation(err) {
				return ErrUsernameTaken
			}
			return err
		}
		d.Via = "register"
		deviceID, err = insertDevice(ctx, tx, accountID, d, now)
		if err != nil {
			return err
		}
		if requireToken {
			_, err = tx.ExecContext(ctx, `UPDATE setup_tokens SET used_ms = ?, account_id = ? WHERE token_hash = ?`, now, accountID, hashToken(setupToken))
		}
		return err
	})
	return accountID, deviceID, err
}

// AccountLogin is what the server needs to sign a user in or enroll by username.
type AccountLogin struct {
	AccountID       string
	Login           LoginSlot
	Recovery        RecoveryParams
	RecoveryAuthPub []byte
}

// LoginByUsername looks an account up by username. ErrAccountMissing if there is none.
func (s *Store) LoginByUsername(ctx context.Context, username string) (*AccountLogin, error) {
	a := &AccountLogin{}
	var lops, lmem, rops, rmem int64
	err := s.r.QueryRowContext(ctx, `SELECT id, login_kdf, login_ops, login_mem, login_salt, login_auth_pub, recovery_kdf, recovery_ops, recovery_mem, recovery_salt, recovery_auth_pub
		FROM accounts WHERE username = ?`, username).
		Scan(&a.AccountID, &a.Login.KDF, &lops, &lmem, &a.Login.Salt, &a.Login.AuthPub, &a.Recovery.KDF, &rops, &rmem, &a.Recovery.Salt, &a.RecoveryAuthPub)
	if errors.Is(err, sql.ErrNoRows) {
		return nil, ErrAccountMissing
	}
	if err != nil {
		return nil, err
	}
	a.Login.Ops, a.Login.Mem, a.Recovery.Ops, a.Recovery.Mem = uint64(lops), uint64(lmem), uint64(rops), uint64(rmem)
	return a, nil
}

// AccountAuth returns the username and the auth public keys of an account (account deletion).
func (s *Store) AccountAuth(ctx context.Context, accountID string) (username string, loginPub, recoveryPub []byte, err error) {
	var u sql.NullString
	err = s.r.QueryRowContext(ctx, `SELECT username, login_auth_pub, recovery_auth_pub FROM accounts WHERE id = ?`, accountID).Scan(&u, &loginPub, &recoveryPub)
	if errors.Is(err, sql.ErrNoRows) {
		return "", nil, nil, ErrAccountMissing
	}
	return u.String, loginPub, recoveryPub, err
}

// Username returns the account's username ("" if it has none).
func (s *Store) Username(ctx context.Context, accountID string) (string, error) {
	u, _, _, err := s.AccountAuth(ctx, accountID)
	return u, err
}

// FindAccount resolves a username or an account ID (admin CLI). ErrAmbiguous if the text is the
// username of one account and the ID of another.
func (s *Store) FindAccount(ctx context.Context, usernameOrID string) (string, error) {
	var byName, byID string
	err := s.r.QueryRowContext(ctx, `SELECT id FROM accounts WHERE username = ?`, usernameOrID).Scan(&byName)
	if err != nil && !errors.Is(err, sql.ErrNoRows) {
		return "", err
	}
	err = s.r.QueryRowContext(ctx, `SELECT id FROM accounts WHERE id = ?`, usernameOrID).Scan(&byID)
	if err != nil && !errors.Is(err, sql.ErrNoRows) {
		return "", err
	}
	switch {
	case byName != "" && byID != "" && byName != byID:
		return "", ErrAmbiguous
	case byName != "":
		return byName, nil
	case byID != "":
		return byID, nil
	}
	return "", ErrAccountMissing
}
