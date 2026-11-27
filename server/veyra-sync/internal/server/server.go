// Package server implements the Veyra Sync HTTP API v1 (docs/SYNC_PROTOCOL.md §9) on top of the store.
package server

import (
	"context"
	"log/slog"
	"net"
	"net/http"
	"strings"
	"sync"
	"time"

	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/internal/store"
	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/internal/vaultstore"
)

// Config holds the protocol limits and timings (SYNC_PROTOCOL §11). Defaults() gives production values.
type Config struct {
	Version            string
	AccessTokenTTL     time.Duration
	ChallengeTTL       time.Duration
	PairingTTL         time.Duration
	MaxRequestBytes    int64
	MaxBatchOps        int
	MaxRecordBytes     int
	DefaultPage        int
	MaxPage            int
	MaxCollections     int
	QuotaBytes         int64
	QuotaRecords       int64
	TombstoneRetention time.Duration
	OpRetention        time.Duration
	DeviceRate         float64
	DeviceBurst        int
	AnonPerMinute      float64
	AnonBurst          int
	AuthFreeFailures   int
	AuthMaxLockout     time.Duration
	JoinFailPerAddr    int
	JoinFailTotal      int
	JoinFailWindow     time.Duration
	// Accounts with username and password (§7.0, §7.5).
	Registration       string // RegistrationOpen, RegistrationToken or RegistrationClosed
	LoginFailPerUser   int    // failed sign-ins / recoveries by username per window and username
	LoginFailPerAddr   int    // ... and per client address
	LoginFailWindow    time.Duration
	RegisterPerAddr    int // registrations (and username_taken answers) per window and address
	RegisterWindow     time.Duration
	PairingsPerAccount int
	StreamsPerDevice   int
	PingInterval       time.Duration
	CompactEvery       time.Duration
	// Vault and Stash (docs/VAULT_SPEC.md §6.1).
	MaxNodeOps              int           // ops per nodes/batch
	ChunkTimeout            time.Duration // read/write deadline of chunk PUT/GET
	ChunkTransfersPerDevice int           // concurrent chunk PUT/GET per device (429 above)
	ChunkWritesTotal        int           // concurrent chunk writes server-wide (others wait)
	Now                     func() time.Time
}

func Defaults() Config {
	return Config{
		Version:                 "dev",
		AccessTokenTTL:          time.Hour,
		ChallengeTTL:            60 * time.Second,
		PairingTTL:              10 * time.Minute,
		MaxRequestBytes:         8 << 20,
		MaxBatchOps:             500,
		MaxRecordBytes:          256 << 10,
		DefaultPage:             500,
		MaxPage:                 1000,
		MaxCollections:          256,
		QuotaBytes:              2 << 30,
		QuotaRecords:            1_000_000,
		TombstoneRetention:      120 * 24 * time.Hour,
		OpRetention:             30 * 24 * time.Hour,
		DeviceRate:              50,
		DeviceBurst:             200,
		AnonPerMinute:           60,
		AnonBurst:               30,
		AuthFreeFailures:        5,
		AuthMaxLockout:          15 * time.Minute,
		JoinFailPerAddr:         10,
		JoinFailTotal:           50,
		JoinFailWindow:          10 * time.Minute,
		Registration:            RegistrationOpen,
		LoginFailPerUser:        10,
		LoginFailPerAddr:        30,
		LoginFailWindow:         15 * time.Minute,
		RegisterPerAddr:         10,
		RegisterWindow:          time.Hour,
		PairingsPerAccount:      3,
		StreamsPerDevice:        4,
		PingInterval:            25 * time.Second,
		CompactEvery:            6 * time.Hour,
		MaxNodeOps:              200,
		ChunkTimeout:            10 * time.Minute,
		ChunkTransfersPerDevice: 6,
		ChunkWritesTotal:        32,
		Now:                     time.Now,
	}
}

// Server is the HTTP API. Create with New, serve Handler(), call Close on shutdown.
type Server struct {
	cfg      Config
	store    *store.Store
	log      *slog.Logger
	hub      *hub
	pairings *pairings
	chals    *challenges

	deviceRate *bucketLimiter
	anonRate   *bucketLimiter
	authLock   *lockout
	joinAddr   *windowCounter
	joinTotal  *windowCounter
	loginUser  *windowCounter
	loginAddr  *windowCounter
	regAddr    *windowCounter
	dummyPub   []byte // verify target for unknown usernames (uniform work, §7.5)

	touchMu   sync.Mutex
	lastTouch map[string]time.Time

	vault       *vaultstore.Store // nil = Vault off (routes answer 503)
	chunks      chunkSlots
	chunkWrites chan struct{}
	relocKick   chan struct{}
	cleanupKick chan struct{}

	shutdown     chan struct{}
	shutdownOnce sync.Once
}

func New(cfg Config, st *store.Store, log *slog.Logger) *Server {
	if cfg.Now == nil {
		cfg.Now = time.Now
	}
	s := &Server{
		cfg:         cfg,
		store:       st,
		log:         log,
		hub:         newHub(),
		pairings:    newPairings(cfg.Now),
		chals:       newChallenges(cfg.Now),
		deviceRate:  newBucketLimiter(cfg.DeviceRate, cfg.DeviceBurst, cfg.Now),
		anonRate:    newBucketLimiter(cfg.AnonPerMinute/60, cfg.AnonBurst, cfg.Now),
		authLock:    newLockout(cfg.AuthFreeFailures, cfg.AuthMaxLockout, cfg.Now),
		joinAddr:    newWindowCounter(cfg.JoinFailPerAddr, cfg.JoinFailWindow, cfg.Now),
		joinTotal:   newWindowCounter(cfg.JoinFailTotal, cfg.JoinFailWindow, cfg.Now),
		loginUser:   newWindowCounter(cfg.LoginFailPerUser, cfg.LoginFailWindow, cfg.Now),
		loginAddr:   newWindowCounter(cfg.LoginFailPerAddr, cfg.LoginFailWindow, cfg.Now),
		regAddr:     newWindowCounter(cfg.RegisterPerAddr, cfg.RegisterWindow, cfg.Now),
		dummyPub:    newDummyPub(),
		lastTouch:   map[string]time.Time{},
		shutdown:    make(chan struct{}),
		relocKick:   make(chan struct{}, 1),
		cleanupKick: make(chan struct{}, 1),
		chunkWrites: make(chan struct{}, max(1, cfg.ChunkWritesTotal)),
	}
	return s
}

// Close ends event streams (call before http.Server.Shutdown).
func (s *Server) Close() { s.shutdownOnce.Do(func() { close(s.shutdown) }) }

// Handler returns the routed API with logging and limits.
func (s *Server) Handler() http.Handler {
	mux := http.NewServeMux()
	anon := func(h http.HandlerFunc) http.Handler { return s.anonymous(h) }
	auth := func(h http.HandlerFunc) http.Handler { return s.authenticated(h) }

	mux.HandleFunc("GET /healthz", s.handleHealth)
	mux.Handle("GET /v1/info", anon(s.handleInfo))
	mux.Handle("POST /v1/enroll/first", anon(s.handleEnrollFirst))
	mux.Handle("POST /v1/accounts/register", anon(s.handleRegister))
	mux.Handle("GET /v1/login/params", anon(s.handleLoginParams))
	mux.Handle("POST /v1/enroll/login/challenge", anon(s.handleLoginChallenge))
	mux.Handle("POST /v1/enroll/login", anon(s.handleEnrollLogin))
	mux.Handle("DELETE /v1/account", auth(s.handleDeleteAccount))
	mux.Handle("POST /v1/auth/challenge", anon(s.handleChallenge))
	mux.Handle("POST /v1/auth/token", anon(s.handleToken))
	mux.Handle("GET /v1/recovery/params", anon(s.handleRecoveryParams))
	mux.Handle("POST /v1/enroll/recovery/challenge", anon(s.handleRecoveryChallenge))
	mux.Handle("POST /v1/enroll/recovery", anon(s.handleEnrollRecovery))

	mux.Handle("POST /v1/pairing", auth(s.handleCreatePairing))
	mux.Handle("GET /v1/pairing/{id}", auth(s.handleGetPairing))
	mux.Handle("POST /v1/pairing/{id}/nonce", auth(s.handlePairingNonce))
	mux.Handle("POST /v1/pairing/{id}/approve", auth(s.handleApprovePairing))
	mux.Handle("POST /v1/pairing/{id}/cancel", anon(s.handleCancelPairing))
	mux.Handle("POST /v1/pairing/join", anon(s.handleJoinPairing))
	mux.Handle("POST /v1/pairing/{id}/poll", anon(s.handlePollPairing))
	mux.Handle("POST /v1/pairing/{id}/reveal", anon(s.handleRevealPairing))

	mux.Handle("GET /v1/devices", auth(s.handleDevices))
	mux.Handle("DELETE /v1/devices/{id}", auth(s.handleRevoke))
	mux.Handle("PUT /v1/devices/self/cert", auth(s.handleSetCert))
	mux.Handle("GET /v1/keys", auth(s.handleGetKeys))
	mux.Handle("PUT /v1/keys", auth(s.handlePutKeys))

	mux.Handle("GET /v1/collections", auth(s.handleCollections))
	mux.Handle("GET /v1/collections/{c}/changes", auth(s.handleChanges))
	mux.Handle("POST /v1/collections/{c}/batch", auth(s.handleBatch))
	mux.Handle("DELETE /v1/collections/{c}", auth(s.handleResetCollection))
	mux.Handle("GET /v1/events", auth(s.handleEvents))
	s.vaultRoutes(mux)

	mux.HandleFunc("/", func(w http.ResponseWriter, r *http.Request) { writeErr(w, r, errNotFound) })
	return s.logged(s.protocolCheck(mux))
}

// ---- middleware ----

type statusWriter struct {
	http.ResponseWriter
	status int
	bytes  int
}

func (w *statusWriter) WriteHeader(code int) { w.status = code; w.ResponseWriter.WriteHeader(code) }
func (w *statusWriter) Write(b []byte) (int, error) {
	if w.status == 0 {
		w.status = http.StatusOK
	}
	n, err := w.ResponseWriter.Write(b)
	w.bytes += n
	return n, err
}
func (w *statusWriter) Flush() {
	if f, ok := w.ResponseWriter.(http.Flusher); ok {
		f.Flush()
	}
}
func (w *statusWriter) Unwrap() http.ResponseWriter { return w.ResponseWriter }

// logged writes one line per request: method, route pattern, status, duration, bytes. No client
// addresses, tokens, IDs or bodies (SRV-006).
func (s *Server) logged(next http.Handler) http.Handler {
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		start := time.Now()
		sw := &statusWriter{ResponseWriter: w}
		rc := http.NewResponseController(sw)
		if r.URL.Path != "/v1/events" {
			_ = rc.SetWriteDeadline(time.Now().Add(60 * time.Second))
		}
		next.ServeHTTP(sw, r)
		if r.URL.Path == "/healthz" && sw.status == http.StatusOK {
			return
		}
		pattern := r.Pattern
		if pattern == "" {
			pattern = r.Method + " (unmatched)"
		}
		lvl := slog.LevelInfo
		if sw.status >= 500 {
			lvl = slog.LevelError
		}
		s.log.Log(r.Context(), lvl, "request", "route", pattern, "status", sw.status, "ms", time.Since(start).Milliseconds(), "bytes", sw.bytes)
	})
}

// protocolCheck rejects clients that announce an unsupported protocol version (SYNC-047).
func (s *Server) protocolCheck(next http.Handler) http.Handler {
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if v := r.Header.Get("Veyra-Sync-Protocol"); v != "" && v != "1" {
			writeErr(w, r, errf(http.StatusBadRequest, "unsupported_protocol", "this server speaks protocol 1"))
			return
		}
		w.Header().Set("Veyra-Sync-Protocol", "1")
		w.Header().Set("Cache-Control", "no-store")
		next.ServeHTTP(w, r)
	})
}

func clientAddr(r *http.Request) string {
	host, _, err := net.SplitHostPort(r.RemoteAddr)
	if err != nil {
		return r.RemoteAddr
	}
	return host
}

func (s *Server) anonymous(h http.HandlerFunc) http.Handler {
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if ok, retry := s.anonRate.allow(clientAddr(r)); !ok {
			writeErr(w, r, &apiError{status: http.StatusTooManyRequests, code: "rate_limited", msg: "too many requests", retryAfter: retry})
			return
		}
		h(w, r)
	})
}

type authInfo struct {
	accountID      string
	deviceID       string
	tokenExpiresMs int64
}

type authKey struct{}

func authFrom(r *http.Request) *authInfo { a, _ := r.Context().Value(authKey{}).(*authInfo); return a }

func (s *Server) authenticated(h http.HandlerFunc) http.Handler {
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		tok, ok := strings.CutPrefix(r.Header.Get("Authorization"), "Bearer ")
		if !ok || tok == "" || len(tok) > 128 {
			writeErr(w, r, errUnauthorized)
			return
		}
		ti, err := s.store.LookupToken(r.Context(), tok)
		if err != nil {
			if ok, retry := s.anonRate.allow(clientAddr(r)); !ok {
				writeErr(w, r, &apiError{status: http.StatusTooManyRequests, code: "rate_limited", msg: "too many requests", retryAfter: retry})
				return
			}
			writeErr(w, r, errUnauthorized)
			return
		}
		if ti.Device.Revoked() {
			writeErr(w, r, errf(http.StatusUnauthorized, "device_revoked", "this device was removed from sync"))
			return
		}
		if ti.ExpiresMs <= s.cfg.Now().UnixMilli() {
			writeErr(w, r, errf(http.StatusUnauthorized, "token_expired", "access token expired"))
			return
		}
		if ok, retry := s.deviceRate.allow(ti.Device.ID); !ok {
			writeErr(w, r, &apiError{status: http.StatusTooManyRequests, code: "rate_limited", msg: "too many requests", retryAfter: retry})
			return
		}
		s.touch(r.Context(), ti.Device.ID)
		a := &authInfo{accountID: ti.Device.AccountID, deviceID: ti.Device.ID, tokenExpiresMs: ti.ExpiresMs}
		h(w, r.WithContext(context.WithValue(r.Context(), authKey{}, a)))
	})
}

// touch updates last_seen at most once a minute per device.
func (s *Server) touch(ctx context.Context, deviceID string) {
	now := s.cfg.Now()
	s.touchMu.Lock()
	last := s.lastTouch[deviceID]
	if now.Sub(last) < time.Minute {
		s.touchMu.Unlock()
		return
	}
	s.lastTouch[deviceID] = now
	s.touchMu.Unlock()
	if err := s.store.TouchDevice(ctx, deviceID); err != nil {
		s.log.Warn("touch device failed", "err", err)
	}
}

// ---- background maintenance ----

// BackupConfig controls the daily snapshot (SRV-014).
type BackupConfig struct {
	Dir      string
	Keep     int
	AtHour   int // UTC
	AtMinute int
	Disabled bool
}

// RunMaintenance runs compaction, limiter pruning and daily backups until ctx ends.
func (s *Server) RunMaintenance(ctx context.Context, bc BackupConfig) {
	compact := time.NewTicker(s.cfg.CompactEvery)
	defer compact.Stop()
	prune := time.NewTicker(5 * time.Minute)
	defer prune.Stop()
	nextBackup := nextAt(s.cfg.Now(), bc.AtHour, bc.AtMinute)
	backupTimer := time.NewTimer(time.Until(nextBackup))
	defer backupTimer.Stop()
	s.compactOnce(ctx)
	for {
		select {
		case <-ctx.Done():
			return
		case <-compact.C:
			s.compactOnce(ctx)
		case <-prune.C:
			s.deviceRate.prune()
			s.anonRate.prune()
			s.authLock.prune()
			s.joinAddr.prune()
			s.joinTotal.prune()
			s.loginUser.prune()
			s.loginAddr.prune()
			s.regAddr.prune()
			s.pairings.prune()
			s.chals.prune()
		case <-backupTimer.C:
			if !bc.Disabled {
				if path, err := s.store.Backup(ctx, bc.Dir, bc.Keep); err != nil {
					s.log.Error("daily backup failed", "err", err)
				} else {
					s.log.Info("daily backup written", "file", path)
				}
			}
			nextBackup = nextAt(s.cfg.Now(), bc.AtHour, bc.AtMinute)
			backupTimer.Reset(time.Until(nextBackup))
		}
	}
}

func (s *Server) compactOnce(ctx context.Context) {
	st, err := s.store.Compact(ctx, s.cfg.TombstoneRetention, s.cfg.OpRetention)
	if err != nil {
		s.log.Error("compaction failed", "err", err)
		return
	}
	if st.Tombstones+st.Ops+st.Tokens+st.SetupTokens > 0 {
		s.log.Info("compaction", "records", st.Tombstones, "ops", st.Ops, "tokens", st.Tokens, "setup_tokens", st.SetupTokens)
	}
}

func nextAt(now time.Time, hour, minute int) time.Time {
	u := now.UTC()
	t := time.Date(u.Year(), u.Month(), u.Day(), hour, minute, 0, 0, time.UTC)
	if !t.After(u) {
		t = t.Add(24 * time.Hour)
	}
	return t
}
