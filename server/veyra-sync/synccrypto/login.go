package synccrypto

import (
	"crypto/ed25519"
	"errors"
	"fmt"
	"regexp"
	"strings"
	"unicode/utf8"

	"golang.org/x/crypto/argon2"
	"golang.org/x/text/unicode/norm"
)

// Accounts with username and password (SYNC_PROTOCOL §3.1, §3.7, §7.0, §7.5–§7.7).

const (
	// LoginOpsLimit / LoginMemLimit are the Argon2id limits v1 writes for the password slot (same as
	// the recovery slot: crypto_pwhash_OPSLIMIT_MODERATE / MEMLIMIT_MODERATE).
	LoginOpsLimit = RecoveryOpsLimit
	LoginMemLimit = RecoveryMemLimit
	// MinPasswordLength is counted in Unicode code points after NFC normalization.
	MinPasswordLength = 10

	LoginWrapLabel = "veyra-sync/v1/login-wrap"
)

var (
	ErrUsername = errors.New("synccrypto: username must be 3-32 characters of a-z 0-9 . _ - and start with a letter or digit")
	ErrPassword = errors.New("synccrypto: password too short or equal to the username")

	usernameRe = regexp.MustCompile(`^[a-z0-9][a-z0-9._-]{2,31}$`)
)

// NormalizeUsername lowercases ASCII letters and checks the format [a-z0-9][a-z0-9._-]{2,31}.
func NormalizeUsername(s string) (string, error) {
	b := []byte(s)
	for i, c := range b {
		if c >= 'A' && c <= 'Z' {
			b[i] = c + ('a' - 'A')
		}
	}
	u := string(b)
	if !usernameRe.MatchString(u) {
		return "", ErrUsername
	}
	return u, nil
}

// ValidUsername reports whether s is already a normalized, well-formed username (server check).
func ValidUsername(s string) bool { return usernameRe.MatchString(s) }

// NormalizePassword returns the Argon2id input of a password: its Unicode NFC form as UTF-8 bytes.
func NormalizePassword(password string) ([]byte, error) {
	if !utf8.ValidString(password) {
		return nil, ErrPassword
	}
	return []byte(norm.NFC.String(password)), nil
}

// CheckPassword applies the minimal rules every client enforces: at least 10 code points after NFC and
// not equal to the username (case-insensitively). The Veyra client adds a strength estimate.
func CheckPassword(password, username string) error {
	p, err := NormalizePassword(password)
	if err != nil {
		return err
	}
	if utf8.RuneCount(p) < MinPasswordLength || strings.EqualFold(string(p), username) {
		return ErrPassword
	}
	return nil
}

// LoginKeys are derived from the account password and the login salt.
type LoginKeys struct {
	Master   []byte
	WrapKey  []byte
	AuthSeed []byte
	AuthPriv ed25519.PrivateKey
	AuthPub  ed25519.PublicKey
}

// DeriveLogin runs Argon2id (crypto_pwhash ALG_ARGON2ID13, parallelism 1) on the NFC password:
// L = Argon2id(pw, salt), wrap key = KDF(L, "veyra-sync/v1/login/wrap"), auth key pair from the seed
// KDF(L, "veyra-sync/v1/login/auth").
func DeriveLogin(password string, salt []byte, opslimit, memlimit uint64) (*LoginKeys, error) {
	pw, err := NormalizePassword(password)
	if err != nil {
		return nil, err
	}
	if len(salt) != SaltSize || opslimit < 1 || opslimit > 64 || memlimit < 8192 || memlimit > 4<<30 {
		return nil, fmt.Errorf("synccrypto: bad login parameters")
	}
	m := argon2.IDKey(pw, salt, uint32(opslimit), uint32(memlimit/1024), 1, KeySize)
	seed := KDF(m, "veyra-sync/v1/login/auth")
	priv := ed25519.NewKeyFromSeed(seed)
	return &LoginKeys{Master: m, WrapKey: KDF(m, "veyra-sync/v1/login/wrap"), AuthSeed: seed, AuthPriv: priv, AuthPub: priv.Public().(ed25519.PublicKey)}, nil
}

// VaultWrapKey is KDF(ARK, "veyra-sync/v1/vault-wrap"): it wraps the vault key in KeyBundle.vault_wrap
// (label VaultWrapLabel).
func VaultWrapKey(ark []byte) []byte { return KDF(ark, "veyra-sync/v1/vault-wrap") }

// UsesVaultKey reports whether a wire collection's keys derive from the vault key instead of the ARK
// (the password collections "passwords_<sync id>", SYNC_PROTOCOL §3.1, §13).
func UsesVaultKey(collection string) bool {
	return collection == "passwords" || strings.HasPrefix(collection, "passwords_")
}

// ---- signed messages (SYNC_PROTOCOL §3.7) ----

// LoginEnrollMessage is what the login auth key signs to enroll a device (sign in, §7.5).
func LoginEnrollMessage(serverID, username string, challenge, signPub, boxPub []byte) []byte {
	return cat([]byte("veyra-sync/v1/login-enroll"), LP([]byte(serverID)), LP([]byte(username)), LP(challenge), LP(signPub), LP(boxPub))
}

// RecoveryEnrollUsernameMessage is what the recovery auth key signs to enroll a device by username (§7.3).
func RecoveryEnrollUsernameMessage(serverID, username string, challenge, signPub, boxPub []byte) []byte {
	return cat([]byte("veyra-sync/v1/recovery-enroll-username"), LP([]byte(serverID)), LP([]byte(username)), LP(challenge), LP(signPub), LP(boxPub))
}

// LoginChangeMessage is signed by the current login auth key to replace the password slot (§7.6).
func LoginChangeMessage(serverID, accountID string, newAuthPub []byte) []byte {
	return cat([]byte("veyra-sync/v1/login-change"), LP([]byte(serverID)), LP([]byte(accountID)), LP(newAuthPub))
}

// LoginResetMessage is signed by the recovery auth key to replace the password slot (forgot password).
func LoginResetMessage(serverID, accountID string, newAuthPub []byte) []byte {
	return cat([]byte("veyra-sync/v1/login-reset"), LP([]byte(serverID)), LP([]byte(accountID)), LP(newAuthPub))
}

// AccountDeleteMessage is signed by the login (or recovery) auth key to delete the account (§7.7).
func AccountDeleteMessage(serverID, accountID string) []byte {
	return cat([]byte("veyra-sync/v1/account-delete"), LP([]byte(serverID)), LP([]byte(accountID)))
}
