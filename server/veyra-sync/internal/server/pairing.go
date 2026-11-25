package server

import (
	"bytes"
	"crypto/rand"
	"crypto/sha256"
	"crypto/subtle"
	"encoding/base64"
	"errors"
	"net/http"
	"strings"
	"sync"
	"time"

	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/internal/store"
	pb "github.com/TheWanderingEngineer/veyra/server/veyra-sync/syncpb"
)

// Pairing sessions are a short-lived relay between an enrolled device (initiator) and a new device
// (joiner), kept in memory only (SYNC_PROTOCOL §7.2). The server cannot learn the ARK: the payload is
// boxed to the joiner's key, and both sides compare a SAS the server cannot steer.

const crockford = "0123456789ABCDEFGHJKMNPQRSTVWXYZ"

type pairingSession struct {
	id, code        string
	accountID       string
	initiatorDevice string
	initiatorPub    []byte
	joiner          *pb.DeviceInfo
	commit          []byte
	eNonce, nNonce  []byte
	sealed          []byte
	joinTokenHash   [32]byte
	state           pb.PairingState
	deviceID        string
	expires         time.Time
}

type pairings struct {
	mu     sync.Mutex
	now    func() time.Time
	byID   map[string]*pairingSession
	byCode map[string]*pairingSession
}

func newPairings(now func() time.Time) *pairings {
	return &pairings{now: now, byID: map[string]*pairingSession{}, byCode: map[string]*pairingSession{}}
}

func newCode() string {
	b := make([]byte, 5)
	if _, err := rand.Read(b); err != nil {
		panic(err)
	}
	var acc uint64
	for _, x := range b {
		acc = acc<<8 | uint64(x)
	}
	out := make([]byte, 8)
	for i := 7; i >= 0; i-- {
		out[i] = crockford[acc&31]
		acc >>= 5
	}
	return string(out)
}

// normalizeCode accepts "k7q2-9xmd", "K7Q2 9XMD", O/I/L confusions.
func normalizeCode(s string) string {
	var sb strings.Builder
	for _, r := range strings.ToUpper(s) {
		switch r {
		case ' ', '-':
			continue
		case 'O':
			r = '0'
		case 'I', 'L':
			r = '1'
		}
		sb.WriteRune(r)
	}
	return sb.String()
}

// live reports whether a session can still advance; it marks expired ones.
func (p *pairings) live(ps *pairingSession) bool {
	if ps.state == pb.PairingState_APPROVED || ps.state == pb.PairingState_CANCELLED || ps.state == pb.PairingState_EXPIRED {
		return false
	}
	if !p.now().Before(ps.expires) {
		ps.state = pb.PairingState_EXPIRED
		delete(p.byCode, ps.code)
		return false
	}
	return true
}

var errTooManyPairings = errors.New("too many open pairing sessions")

func (p *pairings) create(accountID, deviceID string, initiatorPub []byte, ttl time.Duration, maxOpen int) (*pairingSession, error) {
	p.mu.Lock()
	defer p.mu.Unlock()
	open := 0
	for _, ps := range p.byID {
		if ps.accountID == accountID && p.live(ps) {
			open++
		}
	}
	if open >= maxOpen {
		return nil, errTooManyPairings
	}
	code := newCode()
	for p.byCode[code] != nil {
		code = newCode()
	}
	ps := &pairingSession{id: store.NewID(), code: code, accountID: accountID, initiatorDevice: deviceID, initiatorPub: initiatorPub,
		state: pb.PairingState_WAITING_FOR_JOIN, expires: p.now().Add(ttl)}
	p.byID[ps.id] = ps
	p.byCode[code] = ps
	return ps, nil
}

func (p *pairings) prune() {
	p.mu.Lock()
	defer p.mu.Unlock()
	cut := p.now().Add(-5 * time.Minute) // finished sessions stay readable a little longer for the joiner's poll
	for id, ps := range p.byID {
		p.live(ps)
		if ps.expires.Before(cut) {
			delete(p.byID, id)
			delete(p.byCode, ps.code)
		}
	}
}

func (p *pairings) initiatorView(ps *pairingSession, serverID string) *pb.Pairing {
	return &pb.Pairing{PairingId: ps.id, State: ps.state, InitiatorPub: ps.initiatorPub, Joiner: ps.joiner, Commit: ps.commit,
		InitiatorNonce: ps.eNonce, JoinerNonce: ps.nNonce, DeviceId: ps.deviceID, ExpiresAtMs: ps.expires.UnixMilli(), ServerId: serverID}
}

func (p *pairings) joinerView(ps *pairingSession, serverID string) *pb.Pairing {
	v := &pb.Pairing{PairingId: ps.id, State: ps.state, InitiatorPub: ps.initiatorPub, InitiatorNonce: ps.eNonce, JoinerNonce: ps.nNonce,
		ExpiresAtMs: ps.expires.UnixMilli(), ServerId: serverID}
	if ps.state == pb.PairingState_APPROVED {
		v.SealedPayload, v.DeviceId, v.AccountId = ps.sealed, ps.deviceID, ps.accountID
	}
	return v
}

// ---- handlers ----

var errPairingState = errf(http.StatusConflict, "conflict", "pairing session is not in the right state (expired, cancelled or out of order)")

func (s *Server) notifyPairing(ps *pairingSession) {
	s.hub.publishDevice(ps.accountID, ps.initiatorDevice, event{name: "pairing", data: map[string]string{"pairing_id": ps.id, "state": ps.state.String()}})
}

func (s *Server) handleCreatePairing(w http.ResponseWriter, r *http.Request) {
	a := authFrom(r)
	var req pb.CreatePairingRequest
	if err := decode(w, r, &req, 4<<10); err != nil {
		writeErr(w, r, err)
		return
	}
	if len(req.InitiatorPub) != 32 {
		writeErr(w, r, errBadRequest("initiator_pub must be 32 bytes"))
		return
	}
	ps, err := s.pairings.create(a.accountID, a.deviceID, req.InitiatorPub, s.cfg.PairingTTL, s.cfg.PairingsPerAccount)
	if err != nil {
		writeErr(w, r, &apiError{status: http.StatusTooManyRequests, code: "rate_limited", msg: err.Error(), retryAfter: 60})
		return
	}
	s.log.Info("pairing started")
	writeMsg(w, r, http.StatusOK, &pb.CreatePairingResponse{PairingId: ps.id, Code: ps.code[:4] + "-" + ps.code[4:], ExpiresAtMs: ps.expires.UnixMilli()})
}

// initiatorSession returns the session if the caller's account started it.
func (s *Server) initiatorSession(w http.ResponseWriter, r *http.Request) *pairingSession {
	a := authFrom(r)
	ps := s.pairings.byID[r.PathValue("id")]
	if ps == nil || ps.accountID != a.accountID {
		writeErr(w, r, errNotFound)
		return nil
	}
	return ps
}

func (s *Server) handleGetPairing(w http.ResponseWriter, r *http.Request) {
	s.pairings.mu.Lock()
	defer s.pairings.mu.Unlock()
	ps := s.initiatorSession(w, r)
	if ps == nil {
		return
	}
	s.pairings.live(ps)
	writeMsg(w, r, http.StatusOK, s.pairings.initiatorView(ps, s.store.ServerID()))
}

func (s *Server) handlePairingNonce(w http.ResponseWriter, r *http.Request) {
	var req pb.PairingNonce
	if err := decode(w, r, &req, 4<<10); err != nil {
		writeErr(w, r, err)
		return
	}
	if len(req.Nonce) != 32 {
		writeErr(w, r, errBadRequest("nonce must be 32 bytes"))
		return
	}
	s.pairings.mu.Lock()
	defer s.pairings.mu.Unlock()
	ps := s.initiatorSession(w, r)
	if ps == nil {
		return
	}
	if !s.pairings.live(ps) || ps.state != pb.PairingState_JOINED {
		writeErr(w, r, errPairingState)
		return
	}
	ps.eNonce, ps.state = req.Nonce, pb.PairingState_INITIATOR_NONCE
	writeMsg(w, r, http.StatusOK, s.pairings.initiatorView(ps, s.store.ServerID()))
}

func (s *Server) handleApprovePairing(w http.ResponseWriter, r *http.Request) {
	var req pb.ApprovePairingRequest
	if err := decode(w, r, &req, 16<<10); err != nil {
		writeErr(w, r, err)
		return
	}
	if len(req.SealedPayload) < 24+16+32 || len(req.SealedPayload) > 4096 || len(req.Cert) != 32 {
		writeErr(w, r, errBadRequest("sealed_payload and a 32-byte cert are required"))
		return
	}
	s.pairings.mu.Lock()
	defer s.pairings.mu.Unlock()
	ps := s.initiatorSession(w, r)
	if ps == nil {
		return
	}
	if !s.pairings.live(ps) || ps.state != pb.PairingState_JOINER_NONCE || ps.initiatorDevice != authFrom(r).deviceID {
		writeErr(w, r, errPairingState)
		return
	}
	id, err := s.store.AddDevice(r.Context(), ps.accountID, newDevice(ps.joiner, req.Cert, "pairing"))
	if errors.Is(err, store.ErrDuplicateKey) {
		ps.state = pb.PairingState_CANCELLED
		writeErr(w, r, errf(http.StatusConflict, "conflict", "device key already enrolled"))
		return
	} else if err != nil {
		writeErr(w, r, errInternal)
		return
	}
	ps.sealed, ps.deviceID, ps.state = req.SealedPayload, id, pb.PairingState_APPROVED
	delete(s.pairings.byCode, ps.code)
	s.log.Info("device enrolled", "via", "pairing")
	s.hub.publish(ps.accountID, event{name: "devices", data: map[string]string{}})
	writeMsg(w, r, http.StatusOK, &pb.EnrollResponse{AccountId: ps.accountID, DeviceId: id})
}

// joinerSession checks the Veyra-Join-Token header.
func (s *Server) joinerSession(r *http.Request) *pairingSession {
	ps := s.pairings.byID[r.PathValue("id")]
	tok := r.Header.Get("Veyra-Join-Token")
	if ps == nil || tok == "" || ps.joiner == nil {
		return nil
	}
	h := sha256.Sum256([]byte(tok))
	if subtle.ConstantTimeCompare(h[:], ps.joinTokenHash[:]) != 1 {
		return nil
	}
	return ps
}

func (s *Server) handleCancelPairing(w http.ResponseWriter, r *http.Request) {
	s.pairings.mu.Lock()
	defer s.pairings.mu.Unlock()
	ps := s.joinerSession(r)
	if ps == nil {
		// Initiator: needs a bearer token.
		var allowed bool
		s.authenticated(http.HandlerFunc(func(w2 http.ResponseWriter, r2 *http.Request) {
			cand := s.pairings.byID[r.PathValue("id")]
			if cand != nil && cand.accountID == authFrom(r2).accountID {
				ps, allowed = cand, true
			}
		})).ServeHTTP(&discardWriter{h: http.Header{}}, r)
		if !allowed {
			writeErr(w, r, errNotFound)
			return
		}
	}
	if s.pairings.live(ps) {
		ps.state = pb.PairingState_CANCELLED
		delete(s.pairings.byCode, ps.code)
		s.notifyPairing(ps)
	}
	writeMsg(w, r, http.StatusOK, &pb.Pairing{PairingId: ps.id, State: ps.state})
}

// discardWriter swallows the auth middleware's error response when it is only used as a check.
type discardWriter struct{ h http.Header }

func (d *discardWriter) Header() http.Header         { return d.h }
func (d *discardWriter) Write(b []byte) (int, error) { return len(b), nil }
func (d *discardWriter) WriteHeader(int)             {}

func (s *Server) handleJoinPairing(w http.ResponseWriter, r *http.Request) {
	var req pb.JoinPairingRequest
	if err := decode(w, r, &req, 8<<10); err != nil {
		writeErr(w, r, err)
		return
	}
	addr := clientAddr(r)
	if ex, retry := s.joinAddr.exceeded(addr); ex {
		writeErr(w, r, &apiError{status: http.StatusTooManyRequests, code: "locked_out", msg: "too many wrong pairing codes", retryAfter: retry})
		return
	}
	if ex, retry := s.joinTotal.exceeded("all"); ex {
		writeErr(w, r, &apiError{status: http.StatusTooManyRequests, code: "locked_out", msg: "too many wrong pairing codes", retryAfter: retry})
		return
	}
	if err := validDeviceInfo(req.Device); err != nil {
		writeErr(w, r, err)
		return
	}
	if len(req.Commit) != 32 {
		writeErr(w, r, errBadRequest("commit must be 32 bytes"))
		return
	}
	s.pairings.mu.Lock()
	defer s.pairings.mu.Unlock()
	ps := s.pairings.byCode[normalizeCode(req.Code)]
	if ps == nil || !s.pairings.live(ps) || ps.state != pb.PairingState_WAITING_FOR_JOIN {
		s.joinAddr.add(addr)
		s.joinTotal.add("all")
		s.log.Info("pairing join with unknown code")
		writeErr(w, r, errf(http.StatusNotFound, "not_found", "unknown or expired pairing code"))
		return
	}
	if bytes.Equal(req.Device.BoxPub, ps.initiatorPub) {
		writeErr(w, r, errBadRequest("joiner key equals initiator key"))
		return
	}
	tb := make([]byte, 32)
	if _, err := rand.Read(tb); err != nil {
		panic(err)
	}
	tok := base64.RawURLEncoding.EncodeToString(tb)
	ps.joinTokenHash = sha256.Sum256([]byte(tok))
	ps.joiner, ps.commit, ps.state = req.Device, req.Commit, pb.PairingState_JOINED
	delete(s.pairings.byCode, ps.code) // single use
	s.notifyPairing(ps)
	writeMsg(w, r, http.StatusOK, &pb.JoinPairingResponse{PairingId: ps.id, JoinToken: tok, InitiatorPub: ps.initiatorPub,
		ExpiresAtMs: ps.expires.UnixMilli(), ServerId: s.store.ServerID()})
}

func (s *Server) handlePollPairing(w http.ResponseWriter, r *http.Request) {
	s.pairings.mu.Lock()
	defer s.pairings.mu.Unlock()
	ps := s.joinerSession(r)
	if ps == nil {
		writeErr(w, r, errNotFound)
		return
	}
	s.pairings.live(ps)
	writeMsg(w, r, http.StatusOK, s.pairings.joinerView(ps, s.store.ServerID()))
}

func (s *Server) handleRevealPairing(w http.ResponseWriter, r *http.Request) {
	var req pb.PairingNonce
	if err := decode(w, r, &req, 4<<10); err != nil {
		writeErr(w, r, err)
		return
	}
	if len(req.Nonce) != 32 {
		writeErr(w, r, errBadRequest("nonce must be 32 bytes"))
		return
	}
	s.pairings.mu.Lock()
	defer s.pairings.mu.Unlock()
	ps := s.joinerSession(r)
	if ps == nil {
		writeErr(w, r, errNotFound)
		return
	}
	if !s.pairings.live(ps) || ps.state != pb.PairingState_INITIATOR_NONCE {
		writeErr(w, r, errPairingState)
		return
	}
	ps.nNonce, ps.state = req.Nonce, pb.PairingState_JOINER_NONCE
	s.notifyPairing(ps)
	writeMsg(w, r, http.StatusOK, s.pairings.joinerView(ps, s.store.ServerID()))
}
