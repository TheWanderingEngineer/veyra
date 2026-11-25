package server

import (
	"crypto/ed25519"
	"crypto/rand"
	"encoding/hex"
	"errors"
	"net/http"
	"regexp"
	"strings"
	"sync"
	"time"

	"google.golang.org/protobuf/proto"

	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/internal/store"
	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/synccrypto"
	pb "github.com/TheWanderingEngineer/veyra/server/veyra-sync/syncpb"
)

var (
	idRe         = regexp.MustCompile(`^[A-Za-z0-9_-]{22}$`)
	recordIDRe   = regexp.MustCompile(`^[A-Za-z0-9_-]{1,64}$`)
	collectionRe = regexp.MustCompile(`^[a-z][a-z0-9_]{0,31}$`)
)

// ---- auth challenges (in memory, single use) ----

type challenge struct {
	subject string // device ID, or "recovery:" + account ID
	expires time.Time
}

type challenges struct {
	mu  sync.Mutex
	now func() time.Time
	m   map[string]challenge
}

func newChallenges(now func() time.Time) *challenges {
	return &challenges{now: now, m: map[string]challenge{}}
}

func (c *challenges) issue(subject string, ttl time.Duration) ([]byte, time.Time) {
	b := make([]byte, 32)
	if _, err := rand.Read(b); err != nil {
		panic(err)
	}
	exp := c.now().Add(ttl)
	c.mu.Lock()
	c.m[hex.EncodeToString(b)] = challenge{subject: subject, expires: exp}
	if len(c.m) > 100000 { // bounded memory under abuse
		for k := range c.m {
			delete(c.m, k)
			break
		}
	}
	c.mu.Unlock()
	return b, exp
}

// take consumes a challenge; true if it existed, was for subject and has not expired.
func (c *challenges) take(b []byte, subject string) bool {
	k := hex.EncodeToString(b)
	c.mu.Lock()
	defer c.mu.Unlock()
	ch, ok := c.m[k]
	delete(c.m, k)
	return ok && ch.subject == subject && c.now().Before(ch.expires)
}

func (c *challenges) prune() {
	c.mu.Lock()
	defer c.mu.Unlock()
	now := c.now()
	for k, ch := range c.m {
		if !now.Before(ch.expires) {
			delete(c.m, k)
		}
	}
}

// ---- validation ----

func validDeviceInfo(d *pb.DeviceInfo) error {
	if d == nil {
		return errBadRequest("device missing")
	}
	if len(d.SignPub) != ed25519.PublicKeySize || len(d.BoxPub) != 32 {
		return errBadRequest("device keys must be 32 bytes")
	}
	if n := len(d.Name); n == 0 || n > 64 || strings.ContainsAny(d.Name, "\x00\r\n") {
		return errBadRequest("device name must be 1-64 characters")
	}
	if len(d.Platform) > 32 {
		return errBadRequest("platform too long")
	}
	return nil
}

func validCert(c []byte) error {
	if len(c) != 0 && len(c) != 32 {
		return errBadRequest("certificate must be 32 bytes")
	}
	return nil
}

// bundleFields checks a key bundle and extracts what the server reads itself.
func bundleFields(b *pb.KeyBundle) (store.KeyBundle, error) {
	if b == nil || b.Recovery == nil {
		return store.KeyBundle{}, errBadRequest("key bundle with recovery wrap required")
	}
	rw := b.Recovery
	if b.Epoch < 1 || rw.Kdf != synccrypto.KDFArgon2id13 || len(rw.Salt) != synccrypto.SaltSize ||
		len(rw.AuthPub) != ed25519.PublicKeySize || rw.Opslimit < 1 || rw.Opslimit > 64 ||
		rw.Memlimit < 8192 || rw.Memlimit > 4<<30 || len(rw.WrappedArk) != 24+32+16 || len(b.KeyCheck) != 16 {
		return store.KeyBundle{}, errBadRequest("invalid key bundle")
	}
	raw, err := proto.Marshal(b)
	if err != nil || len(raw) > 16<<10 {
		return store.KeyBundle{}, errBadRequest("key bundle too large")
	}
	return store.KeyBundle{Bundle: raw, Epoch: b.Epoch, RecoveryKDF: rw.Kdf, RecoveryOps: rw.Opslimit, RecoveryMem: rw.Memlimit, Salt: rw.Salt, AuthPub: rw.AuthPub}, nil
}

func newDevice(d *pb.DeviceInfo, cert []byte, via string) store.NewDevice {
	return store.NewDevice{Name: d.Name, Platform: d.Platform, SignPub: d.SignPub, BoxPub: d.BoxPub, Cert: cert, Via: via}
}

func (s *Server) lockedOut(w http.ResponseWriter, r *http.Request, keys ...string) bool {
	for _, k := range keys {
		if locked, retry := s.authLock.locked(k); locked {
			writeErr(w, r, &apiError{status: http.StatusTooManyRequests, code: "locked_out", msg: "too many failed attempts", retryAfter: retry})
			return true
		}
	}
	return false
}

// ---- handlers ----

func (s *Server) handleHealth(w http.ResponseWriter, r *http.Request) {
	if err := s.store.Ping(r.Context()); err != nil {
		http.Error(w, "database unavailable", http.StatusServiceUnavailable)
		return
	}
	w.Header().Set("Content-Type", "text/plain")
	_, _ = w.Write([]byte("ok\n"))
}

func (s *Server) handleInfo(w http.ResponseWriter, r *http.Request) {
	c := s.cfg
	writeMsg(w, r, http.StatusOK, &pb.ServerInfo{
		ServerId:         s.store.ServerID(),
		ProtocolVersions: []uint32{1},
		ServerVersion:    c.Version,
		Limits: &pb.Limits{
			MaxBatchOps: uint32(c.MaxBatchOps), MaxRecordBytes: uint32(c.MaxRecordBytes), MaxRequestBytes: uint32(c.MaxRequestBytes),
			MaxPageRecords: uint32(c.MaxPage), TombstoneRetentionSeconds: uint64(c.TombstoneRetention.Seconds()),
			AccountQuotaBytes: uint64(c.QuotaBytes), AccessTokenTtlSeconds: uint32(c.AccessTokenTTL.Seconds()), AccountQuotaRecords: uint64(c.QuotaRecords),
		},
	})
}

func (s *Server) handleEnrollFirst(w http.ResponseWriter, r *http.Request) {
	var req pb.EnrollFirstRequest
	if err := decode(w, r, &req, 64<<10); err != nil {
		writeErr(w, r, err)
		return
	}
	addr := "addr:" + clientAddr(r)
	if s.lockedOut(w, r, addr) {
		return
	}
	if err := validDeviceInfo(req.Device); err != nil {
		writeErr(w, r, err)
		return
	}
	if err := validCert(req.Cert); err != nil {
		writeErr(w, r, err)
		return
	}
	kb, err := bundleFields(req.Bundle)
	if err != nil {
		writeErr(w, r, err)
		return
	}
	acc, dev, err := s.store.EnrollFirst(r.Context(), req.SetupToken, newDevice(req.Device, req.Cert, "setup_token"), kb)
	switch {
	case errors.Is(err, store.ErrInvalidToken):
		s.authLock.fail(addr)
		writeErr(w, r, errf(http.StatusUnauthorized, "unauthorized", "setup token unknown, used or expired"))
		return
	case errors.Is(err, store.ErrDuplicateKey):
		writeErr(w, r, errf(http.StatusConflict, "conflict", "device key already enrolled"))
		return
	case err != nil:
		s.log.Error("enroll first failed", "err", err)
		writeErr(w, r, errInternal)
		return
	}
	s.authLock.success(addr)
	s.log.Info("account created", "via", "setup_token")
	writeMsg(w, r, http.StatusOK, &pb.EnrollResponse{AccountId: acc, DeviceId: dev})
}

func (s *Server) handleChallenge(w http.ResponseWriter, r *http.Request) {
	var req pb.ChallengeRequest
	if err := decode(w, r, &req, 4<<10); err != nil {
		writeErr(w, r, err)
		return
	}
	if !idRe.MatchString(req.DeviceId) {
		writeErr(w, r, errBadRequest("invalid device id"))
		return
	}
	if s.lockedOut(w, r, "dev:"+req.DeviceId, "addr:"+clientAddr(r)) {
		return
	}
	// Issued for unknown devices too, so the endpoint does not reveal which IDs exist.
	c, exp := s.chals.issue(req.DeviceId, s.cfg.ChallengeTTL)
	writeMsg(w, r, http.StatusOK, &pb.ChallengeResponse{Challenge: c, ExpiresAtMs: exp.UnixMilli()})
}

func (s *Server) handleToken(w http.ResponseWriter, r *http.Request) {
	var req pb.TokenRequest
	if err := decode(w, r, &req, 4<<10); err != nil {
		writeErr(w, r, err)
		return
	}
	devKey, addrKey := "dev:"+req.DeviceId, "addr:"+clientAddr(r)
	if s.lockedOut(w, r, devKey, addrKey) {
		return
	}
	fail := func() {
		s.authLock.fail(devKey)
		s.authLock.fail(addrKey)
		s.log.Info("auth failed")
		writeErr(w, r, errf(http.StatusUnauthorized, "bad_signature", "challenge or signature invalid"))
	}
	if !idRe.MatchString(req.DeviceId) || !s.chals.take(req.Challenge, req.DeviceId) {
		fail()
		return
	}
	d, err := s.store.GetDevice(r.Context(), req.DeviceId)
	if errors.Is(err, store.ErrNotFound) {
		fail()
		return
	} else if err != nil {
		writeErr(w, r, errInternal)
		return
	}
	if !ed25519.Verify(d.SignPub, synccrypto.AuthMessage(s.store.ServerID(), d.ID, req.Challenge), req.Signature) {
		fail()
		return
	}
	if d.Revoked() {
		writeErr(w, r, errf(http.StatusUnauthorized, "device_revoked", "this device was removed from sync"))
		return
	}
	s.authLock.success(devKey)
	s.authLock.success(addrKey)
	tok, exp, err := s.store.CreateToken(r.Context(), d.ID, s.cfg.AccessTokenTTL)
	if err != nil {
		writeErr(w, r, errInternal)
		return
	}
	s.touch(r.Context(), d.ID)
	writeMsg(w, r, http.StatusOK, &pb.TokenResponse{AccessToken: tok, ExpiresAtMs: exp.UnixMilli(), AccountId: d.AccountID})
}

func (s *Server) handleRecoveryParams(w http.ResponseWriter, r *http.Request) {
	acc := r.URL.Query().Get("account_id")
	if !idRe.MatchString(acc) {
		writeErr(w, r, errBadRequest("invalid account id"))
		return
	}
	p, _, err := s.store.GetRecoveryParams(r.Context(), acc)
	if errors.Is(err, store.ErrAccountMissing) {
		writeErr(w, r, errNotFound)
		return
	} else if err != nil {
		writeErr(w, r, errInternal)
		return
	}
	writeMsg(w, r, http.StatusOK, &pb.RecoveryParams{Kdf: p.KDF, Opslimit: p.Ops, Memlimit: p.Mem, Salt: p.Salt})
}

func (s *Server) handleRecoveryChallenge(w http.ResponseWriter, r *http.Request) {
	var req pb.RecoveryChallengeRequest
	if err := decode(w, r, &req, 4<<10); err != nil {
		writeErr(w, r, err)
		return
	}
	if !idRe.MatchString(req.AccountId) {
		writeErr(w, r, errBadRequest("invalid account id"))
		return
	}
	if s.lockedOut(w, r, "rec:"+req.AccountId, "addr:"+clientAddr(r)) {
		return
	}
	c, exp := s.chals.issue("recovery:"+req.AccountId, s.cfg.ChallengeTTL)
	writeMsg(w, r, http.StatusOK, &pb.ChallengeResponse{Challenge: c, ExpiresAtMs: exp.UnixMilli()})
}

func (s *Server) handleEnrollRecovery(w http.ResponseWriter, r *http.Request) {
	var req pb.EnrollRecoveryRequest
	if err := decode(w, r, &req, 8<<10); err != nil {
		writeErr(w, r, err)
		return
	}
	recKey, addrKey := "rec:"+req.AccountId, "addr:"+clientAddr(r)
	if s.lockedOut(w, r, recKey, addrKey) {
		return
	}
	if err := validDeviceInfo(req.Device); err != nil {
		writeErr(w, r, err)
		return
	}
	fail := func() {
		s.authLock.fail(recKey)
		s.authLock.fail(addrKey)
		s.log.Info("recovery enrollment failed")
		writeErr(w, r, errf(http.StatusUnauthorized, "bad_signature", "challenge or signature invalid"))
	}
	if !idRe.MatchString(req.AccountId) || !s.chals.take(req.Challenge, "recovery:"+req.AccountId) {
		fail()
		return
	}
	_, authPub, err := s.store.GetRecoveryParams(r.Context(), req.AccountId)
	if errors.Is(err, store.ErrAccountMissing) {
		fail()
		return
	} else if err != nil {
		writeErr(w, r, errInternal)
		return
	}
	msg := synccrypto.RecoveryEnrollMessage(s.store.ServerID(), req.AccountId, req.Challenge, req.Device.SignPub, req.Device.BoxPub)
	if !ed25519.Verify(authPub, msg, req.Signature) {
		fail()
		return
	}
	s.authLock.success(recKey)
	id, err := s.store.AddDevice(r.Context(), req.AccountId, newDevice(req.Device, nil, "recovery"))
	if errors.Is(err, store.ErrDuplicateKey) {
		writeErr(w, r, errf(http.StatusConflict, "conflict", "device key already enrolled"))
		return
	} else if err != nil {
		writeErr(w, r, errInternal)
		return
	}
	s.log.Info("device enrolled", "via", "recovery")
	s.hub.publish(req.AccountId, event{name: "devices", data: map[string]string{}})
	writeMsg(w, r, http.StatusOK, &pb.EnrollResponse{AccountId: req.AccountId, DeviceId: id})
}

// ---- devices and keys ----

func deviceMsg(d *store.Device, current string) *pb.Device {
	return &pb.Device{DeviceId: d.ID, Name: d.Name, Platform: d.Platform, SignPub: d.SignPub, BoxPub: d.BoxPub, Cert: d.Cert,
		CreatedAtMs: d.CreatedMs, LastSeenMs: d.LastSeenMs, Revoked: d.Revoked(), RevokedAtMs: d.RevokedMs, EnrolledVia: d.EnrolledVia, Current: d.ID == current}
}

func (s *Server) handleDevices(w http.ResponseWriter, r *http.Request) {
	a := authFrom(r)
	ds, err := s.store.ListDevices(r.Context(), a.accountID)
	if err != nil {
		writeErr(w, r, errInternal)
		return
	}
	resp := &pb.DevicesResponse{}
	for _, d := range ds {
		resp.Devices = append(resp.Devices, deviceMsg(d, a.deviceID))
	}
	writeMsg(w, r, http.StatusOK, resp)
}

func (s *Server) handleRevoke(w http.ResponseWriter, r *http.Request) {
	a := authFrom(r)
	id := r.PathValue("id")
	if id == "self" {
		id = a.deviceID
	}
	if !idRe.MatchString(id) {
		writeErr(w, r, errBadRequest("invalid device id"))
		return
	}
	d, err := s.store.RevokeDevice(r.Context(), a.accountID, id)
	if errors.Is(err, store.ErrNotFound) {
		writeErr(w, r, errNotFound)
		return
	} else if err != nil {
		writeErr(w, r, errInternal)
		return
	}
	s.log.Info("device revoked", "by", "device")
	s.hub.closeDevice(a.accountID, id)
	s.hub.publish(a.accountID, event{name: "devices", data: map[string]string{}})
	writeMsg(w, r, http.StatusOK, deviceMsg(d, a.deviceID))
}

func (s *Server) handleSetCert(w http.ResponseWriter, r *http.Request) {
	a := authFrom(r)
	var req pb.SetCertRequest
	if err := decode(w, r, &req, 4<<10); err != nil {
		writeErr(w, r, err)
		return
	}
	if len(req.Cert) != 32 {
		writeErr(w, r, errBadRequest("certificate must be 32 bytes"))
		return
	}
	if err := s.store.SetCert(r.Context(), a.deviceID, req.Cert); err != nil {
		writeErr(w, r, errInternal)
		return
	}
	d, err := s.store.GetDevice(r.Context(), a.deviceID)
	if err != nil {
		writeErr(w, r, errInternal)
		return
	}
	s.hub.publish(a.accountID, event{name: "devices", data: map[string]string{}})
	writeMsg(w, r, http.StatusOK, deviceMsg(d, a.deviceID))
}

func (s *Server) keysResponse(r *http.Request, a *authInfo) (*pb.GetKeysResponse, error) {
	k, err := s.store.GetKeys(r.Context(), a.accountID, a.deviceID)
	if err != nil {
		return nil, err
	}
	var kb pb.KeyBundle
	if err := proto.Unmarshal(k.Bundle, &kb); err != nil {
		return nil, err
	}
	resp := &pb.GetKeysResponse{Version: k.Version, Bundle: &kb}
	if k.Sealed != nil {
		resp.SealedForMe = &pb.SealedKey{DeviceId: a.deviceID, Epoch: k.Epoch, Sealed: k.Sealed}
	}
	return resp, nil
}

func (s *Server) handleGetKeys(w http.ResponseWriter, r *http.Request) {
	resp, err := s.keysResponse(r, authFrom(r))
	if err != nil {
		writeErr(w, r, errInternal)
		return
	}
	writeMsg(w, r, http.StatusOK, resp)
}

func (s *Server) handlePutKeys(w http.ResponseWriter, r *http.Request) {
	a := authFrom(r)
	var req pb.PutKeysRequest
	if err := decode(w, r, &req, 256<<10); err != nil {
		writeErr(w, r, err)
		return
	}
	kb, err := bundleFields(req.Bundle)
	if err != nil {
		writeErr(w, r, err)
		return
	}
	if len(req.Sealed) > 100 {
		writeErr(w, r, errBadRequest("too many sealed keys"))
		return
	}
	var sealed []store.SealedKey
	for _, sk := range req.Sealed {
		if !idRe.MatchString(sk.DeviceId) || len(sk.Sealed) != 32+48 || sk.Epoch != kb.Epoch {
			writeErr(w, r, errBadRequest("invalid sealed key"))
			return
		}
		sealed = append(sealed, store.SealedKey{DeviceID: sk.DeviceId, Epoch: sk.Epoch, Sealed: sk.Sealed})
	}
	ver, err := s.store.PutKeys(r.Context(), a.accountID, req.ExpectedVersion, kb, sealed)
	if errors.Is(err, store.ErrConflict) {
		writeErr(w, r, errf(http.StatusConflict, "conflict", "key bundle changed; fetch it again"))
		return
	} else if err != nil {
		writeErr(w, r, errInternal)
		return
	}
	s.log.Info("key bundle updated", "epoch", kb.Epoch)
	s.hub.publish(a.accountID, event{name: "keys", data: map[string]uint64{"version": ver}})
	writeMsg(w, r, http.StatusOK, &pb.PutKeysResponse{Version: ver})
}
