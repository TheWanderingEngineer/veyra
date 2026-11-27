package server

import (
	"crypto/ed25519"
	"crypto/hmac"
	"crypto/rand"
	"crypto/sha256"
	"errors"
	"net/http"

	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/internal/store"
	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/synccrypto"
	pb "github.com/TheWanderingEngineer/veyra/server/veyra-sync/syncpb"
)

// Accounts with username and password (SYNC_PROTOCOL §7.0, §7.3 by username, §7.5–§7.7).

// Registration modes (VEYRA_SYNC_REGISTRATION).
const (
	RegistrationOpen   = "open"
	RegistrationToken  = "token"
	RegistrationClosed = "closed"
)

// ValidRegistration reports whether m is a known registration mode.
func ValidRegistration(m string) bool {
	return m == RegistrationOpen || m == RegistrationToken || m == RegistrationClosed
}

const (
	fakeLoginLabel    = "veyra-sync/v1/fake-login-salt"
	fakeRecoveryLabel = "veyra-sync/v1/fake-recovery-salt"
)

var (
	errLoginFailed    = errf(http.StatusUnauthorized, "login_failed", "username or password wrong")
	errInvalidUser    = errf(http.StatusBadRequest, "invalid_username", "username must be 3-32 characters of a-z 0-9 . _ - starting with a letter or digit")
	errBadSignature   = errf(http.StatusUnauthorized, "bad_signature", "challenge or signature invalid")
	errLoginSigNeeded = errf(http.StatusForbidden, "forbidden", "changing the password needs a valid login_change_sig or recovery_change_sig")
)

// newDummyPub returns a random Ed25519 public key nobody holds the private key of. Unknown usernames
// are verified against it so a failed sign-in costs the same work whether the username exists or not.
func newDummyPub() []byte {
	pub, _, err := ed25519.GenerateKey(rand.Reader)
	if err != nil {
		panic(err)
	}
	return pub
}

// fakeSalt is the deterministic salt served for usernames without an account: the first 16 bytes of
// HMAC-SHA256(server secret, label || username). Stable across restarts (the secret is in the database).
func (s *Server) fakeSalt(label, username string) []byte {
	m := hmac.New(sha256.New, s.store.Secret())
	m.Write([]byte(label))
	m.Write([]byte(username))
	return m.Sum(nil)[:synccrypto.SaltSize]
}

// verify is ed25519.Verify that never panics on a malformed key.
func verify(pub, msg, sig []byte) bool {
	return len(pub) == ed25519.PublicKeySize && len(sig) == ed25519.SignatureSize && ed25519.Verify(pub, msg, sig)
}

// usernameLimited answers 429 locked_out if the username or the client address had too many failed
// sign-ins in the window.
func (s *Server) usernameLimited(w http.ResponseWriter, r *http.Request, userKey, addrKey string) bool {
	for _, x := range []struct {
		c *windowCounter
		k string
	}{{s.loginUser, userKey}, {s.loginAddr, addrKey}} {
		if over, retry := x.c.exceeded(x.k); over {
			writeErr(w, r, &apiError{status: http.StatusTooManyRequests, code: "locked_out", msg: "too many failed sign-ins; try again later", retryAfter: max(retry, 1)})
			return true
		}
	}
	return false
}

func (s *Server) usernameFailed(userKey, addrKey string) {
	s.loginUser.add(userKey)
	s.loginAddr.add(addrKey)
}

func (s *Server) handleRegister(w http.ResponseWriter, r *http.Request) {
	if s.cfg.Registration == RegistrationClosed {
		writeErr(w, r, errf(http.StatusForbidden, "registration_closed", "this server does not accept new accounts"))
		return
	}
	var req pb.RegisterRequest
	if err := decode(w, r, &req, 64<<10); err != nil {
		writeErr(w, r, err)
		return
	}
	addr := "addr:" + clientAddr(r)
	needToken := s.cfg.Registration == RegistrationToken
	if needToken && s.lockedOut(w, r, addr) {
		return
	}
	if over, retry := s.regAddr.exceeded(addr); over {
		writeErr(w, r, &apiError{status: http.StatusTooManyRequests, code: "rate_limited", msg: "too many registrations from this address", retryAfter: max(retry, 1)})
		return
	}
	if !synccrypto.ValidUsername(req.Username) {
		writeErr(w, r, errInvalidUser)
		return
	}
	if err := validDeviceInfo(req.Device); err != nil {
		writeErr(w, r, err)
		return
	}
	if len(req.Cert) != 32 {
		writeErr(w, r, errBadRequest("the device certificate (32 bytes) is required"))
		return
	}
	kb, err := bundleFields(req.Bundle)
	if err != nil {
		writeErr(w, r, err)
		return
	}
	if !kb.Login.Present() || len(req.Bundle.VaultWrap) != vaultWrapSize {
		writeErr(w, r, errBadRequest("registration needs a key bundle with login and vault_wrap"))
		return
	}
	acc, dev, err := s.store.Register(r.Context(), req.Username, needToken, req.SetupToken, newDevice(req.Device, req.Cert, "register"), kb)
	switch {
	case errors.Is(err, store.ErrInvalidToken):
		s.authLock.fail(addr)
		writeErr(w, r, errf(http.StatusUnauthorized, "unauthorized", "setup token unknown, used or expired"))
		return
	case errors.Is(err, store.ErrUsernameTaken):
		s.regAddr.add(addr)
		writeErr(w, r, errf(http.StatusConflict, "username_taken", "this username is taken"))
		return
	case errors.Is(err, store.ErrDuplicateKey):
		writeErr(w, r, errf(http.StatusConflict, "conflict", "device key already enrolled"))
		return
	case err != nil:
		s.log.Error("register failed", "err", err)
		writeErr(w, r, errInternal)
		return
	}
	s.regAddr.add(addr)
	if needToken {
		s.authLock.success(addr)
	}
	s.log.Info("account created", "via", "register")
	writeMsg(w, r, http.StatusOK, &pb.EnrollResponse{AccountId: acc, DeviceId: dev, Username: req.Username})
}

func (s *Server) handleLoginParams(w http.ResponseWriter, r *http.Request) {
	user := r.URL.Query().Get("username")
	if !synccrypto.ValidUsername(user) {
		writeErr(w, r, errInvalidUser)
		return
	}
	p := &pb.LoginParams{Kdf: synccrypto.KDFArgon2id13, Opslimit: synccrypto.LoginOpsLimit, Memlimit: synccrypto.LoginMemLimit, Salt: s.fakeSalt(fakeLoginLabel, user)}
	a, err := s.store.LoginByUsername(r.Context(), user)
	if err == nil && a.Login.Present() {
		p = &pb.LoginParams{Kdf: a.Login.KDF, Opslimit: a.Login.Ops, Memlimit: a.Login.Mem, Salt: a.Login.Salt}
	} else if err != nil && !errors.Is(err, store.ErrAccountMissing) {
		writeErr(w, r, errInternal)
		return
	}
	writeMsg(w, r, http.StatusOK, p)
}

func (s *Server) handleLoginChallenge(w http.ResponseWriter, r *http.Request) {
	var req pb.LoginChallengeRequest
	if err := decode(w, r, &req, 4<<10); err != nil {
		writeErr(w, r, err)
		return
	}
	if !synccrypto.ValidUsername(req.Username) {
		writeErr(w, r, errInvalidUser)
		return
	}
	if s.usernameLimited(w, r, "user:"+req.Username, "addr:"+clientAddr(r)) {
		return
	}
	// Issued for every well-formed username, so the endpoint does not reveal which exist.
	c, exp := s.chals.issue("login:"+req.Username, s.cfg.ChallengeTTL)
	writeMsg(w, r, http.StatusOK, &pb.ChallengeResponse{Challenge: c, ExpiresAtMs: exp.UnixMilli()})
}

func (s *Server) handleEnrollLogin(w http.ResponseWriter, r *http.Request) {
	var req pb.EnrollLoginRequest
	if err := decode(w, r, &req, 8<<10); err != nil {
		writeErr(w, r, err)
		return
	}
	if !synccrypto.ValidUsername(req.Username) {
		writeErr(w, r, errInvalidUser)
		return
	}
	userKey, addrKey := "user:"+req.Username, "addr:"+clientAddr(r)
	if s.usernameLimited(w, r, userKey, addrKey) {
		return
	}
	if err := validDeviceInfo(req.Device); err != nil {
		writeErr(w, r, err)
		return
	}
	chalOK := s.chals.take(req.Challenge, "login:"+req.Username)
	a, err := s.store.LoginByUsername(r.Context(), req.Username)
	if err != nil && !errors.Is(err, store.ErrAccountMissing) {
		writeErr(w, r, errInternal)
		return
	}
	known := err == nil && a.Login.Present()
	pub := s.dummyPub
	if known {
		pub = a.Login.AuthPub
	}
	// Always verify (against the dummy key for unknown usernames): same work on every path.
	sigOK := verify(pub, synccrypto.LoginEnrollMessage(s.store.ServerID(), req.Username, req.Challenge, req.Device.SignPub, req.Device.BoxPub), req.Signature)
	if !(chalOK && sigOK && known) {
		s.usernameFailed(userKey, addrKey)
		s.log.Info("sign-in failed")
		writeErr(w, r, errLoginFailed)
		return
	}
	id, err := s.store.AddDevice(r.Context(), a.AccountID, newDevice(req.Device, nil, "login"))
	if errors.Is(err, store.ErrDuplicateKey) {
		writeErr(w, r, errf(http.StatusConflict, "conflict", "device key already enrolled"))
		return
	} else if errors.Is(err, store.ErrAccountMissing) { // deleted in between
		writeErr(w, r, errLoginFailed)
		return
	} else if err != nil {
		writeErr(w, r, errInternal)
		return
	}
	s.loginUser.reset(userKey)
	s.log.Info("device enrolled", "via", "login")
	s.hub.publish(a.AccountID, event{name: "devices", data: map[string]string{}})
	writeMsg(w, r, http.StatusOK, &pb.EnrollResponse{AccountId: a.AccountID, DeviceId: id, Username: req.Username})
}

func (s *Server) handleDeleteAccount(w http.ResponseWriter, r *http.Request) {
	a := authFrom(r)
	var req pb.DeleteAccountRequest
	if err := decode(w, r, &req, 4<<10); err != nil {
		writeErr(w, r, err)
		return
	}
	key := "del:" + a.accountID
	if s.lockedOut(w, r, key) {
		return
	}
	_, loginPub, recPub, err := s.store.AccountAuth(r.Context(), a.accountID)
	if err != nil {
		writeErr(w, r, errInternal)
		return
	}
	msg := synccrypto.AccountDeleteMessage(s.store.ServerID(), a.accountID)
	okLogin := len(req.Signature) != 0 && verify(loginPub, msg, req.Signature)
	okRec := len(req.RecoverySignature) != 0 && verify(recPub, msg, req.RecoverySignature)
	if !okLogin && !okRec {
		s.authLock.fail(key)
		s.log.Info("account deletion refused")
		writeErr(w, r, errBadSignature)
		return
	}
	if err := s.store.DeleteAccount(r.Context(), a.accountID); err != nil && !errors.Is(err, store.ErrAccountMissing) {
		s.log.Error("delete account failed", "err", err)
		writeErr(w, r, errInternal)
		return
	}
	s.authLock.success(key)
	s.DeleteVaultAccount(r.Context(), a.accountID)
	s.hub.closeAccount(a.accountID)
	s.log.Info("account deleted", "by", "device")
	writeMsg(w, r, http.StatusOK, &pb.DeleteAccountResponse{AccountId: a.accountID})
}

// loginChangeCheck enforces §7.6 inside the PutKeys transaction: a changed password slot needs a
// signature by the stored login key (change) or the stored recovery key (reset).
func (s *Server) loginChangeCheck(accountID string, kb store.KeyBundle, req *pb.PutKeysRequest) func(*store.CurrentKeys) error {
	return func(cur *store.CurrentKeys) error {
		next := kb.Login
		switch {
		case cur.Login.Present() && !next.Present():
			return errBadRequest("the key bundle must keep the login slot")
		case !next.Present():
			return nil
		case cur.Username == "":
			return errBadRequest("this account has no username; a login slot cannot be added")
		case cur.Login.Equal(next):
			return nil // e.g. rotation: same password slot, new wrapped ARK
		}
		sid := s.store.ServerID()
		okChange := cur.Login.Present() && verify(cur.Login.AuthPub, synccrypto.LoginChangeMessage(sid, accountID, next.AuthPub), req.LoginChangeSig)
		okReset := verify(cur.RecoveryAuthPub, synccrypto.LoginResetMessage(sid, accountID, next.AuthPub), req.RecoveryChangeSig)
		if !okChange && !okReset {
			return errLoginSigNeeded
		}
		return nil
	}
}
