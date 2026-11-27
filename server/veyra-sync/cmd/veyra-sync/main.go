// Command veyra-sync is the Veyra Sync server (docs/SYNC_PROTOCOL.md, ADR-0003).
//
//	veyra-sync serve                 run the server (configuration from VEYRA_SYNC_* environment variables)
//	veyra-sync admin <command> ...   administration on the same database (SRV-007)
//	veyra-sync healthcheck           exit 0 if /healthz answers (Docker HEALTHCHECK)
//	veyra-sync version
package main

import (
	"context"
	"crypto/tls"
	"errors"
	"fmt"
	"log/slog"
	"net"
	"net/http"
	"os"
	"os/signal"
	"path/filepath"
	"strconv"
	"strings"
	"sync"
	"syscall"
	"time"
	_ "time/tzdata"

	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/internal/server"
	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/internal/store"
	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/internal/vaultstore"
)

// version is set at build time: -ldflags "-X main.version=..."
var version = "dev"

type settings struct {
	listen     string
	dataDir    string
	dbPath     string
	backupDir  string
	backupKeep int
	backupAt   string
	tlsCert    string
	tlsKey     string
	logLevel   string
	register   string
}

func env(key, def string) string {
	if v, ok := os.LookupEnv(key); ok && v != "" {
		return v
	}
	return def
}

func loadSettings() settings {
	s := settings{
		listen:   env("VEYRA_SYNC_LISTEN", "127.0.0.1:8788"),
		dataDir:  env("VEYRA_SYNC_DATA", "/data"),
		backupAt: env("VEYRA_SYNC_BACKUP_AT", "03:30"),
		logLevel: env("VEYRA_SYNC_LOG_LEVEL", "info"),
		register: env("VEYRA_SYNC_REGISTRATION", server.RegistrationOpen),
	}
	s.dbPath = env("VEYRA_SYNC_DB", filepath.Join(s.dataDir, "sync.db"))
	s.backupDir = env("VEYRA_SYNC_BACKUP_DIR", filepath.Join(s.dataDir, "backups"))
	s.backupKeep, _ = strconv.Atoi(env("VEYRA_SYNC_BACKUP_KEEP", "30"))
	s.tlsCert = env("VEYRA_SYNC_TLS_CERT", filepath.Join(s.dataDir, "tls", "cert.pem"))
	s.tlsKey = env("VEYRA_SYNC_TLS_KEY", filepath.Join(s.dataDir, "tls", "key.pem"))
	return s
}

func newLogger(level string) *slog.Logger {
	var l slog.Level
	_ = l.UnmarshalText([]byte(level))
	return slog.New(slog.NewJSONHandler(os.Stdout, &slog.HandlerOptions{Level: l}))
}

func main() {
	if len(os.Args) < 2 {
		usage()
		os.Exit(2)
	}
	var err error
	switch os.Args[1] {
	case "serve":
		err = serve(loadSettings())
	case "admin":
		err = admin(loadSettings(), os.Args[2:])
	case "healthcheck":
		err = healthcheck(loadSettings())
	case "version":
		fmt.Println(version)
	default:
		usage()
		os.Exit(2)
	}
	if err != nil {
		fmt.Fprintln(os.Stderr, "error:", err)
		os.Exit(1)
	}
}

func usage() {
	fmt.Fprint(os.Stderr, `usage: veyra-sync serve | admin <command> | healthcheck | version

admin commands:
  setup-token [--ttl 24h] [--note text]   one-time token that creates one account (registration mode
                                          "token", or an account without username via /v1/enroll/first)
  accounts                                list accounts (username, created, epoch, devices, records, bytes)
  devices [account-id]                    list devices
  revoke <device-id>                      revoke a device now
  delete-account <username|account-id>    delete an account and all its data (frees the username)
  stats                                   counts and sizes
  compact                                 remove expired tombstones, op IDs and tokens
  vacuum                                  shrink the database file (after deleting accounts)
  backup [--dir path]                     write and verify a snapshot now
  backups                                 list snapshots
  verify [file]                           integrity check of the live database or a snapshot

admin vault commands (Veyra Vault and Stash, docs/VAULT_SPEC.md §10.6):
  vault stats                             accounts, nodes, contents per area/state, uploads, dead, damaged, disk
  vault usage <username|account-id>       one account's usage breakdown
  vault quota <username|account-id> <size|0|default>   per-account quota (0 = none)
  vault gc [--now]                        run every job once (--now: dead contents without the 7-day grace)
  vault scrub [--account X] [--sample N] [--rate B/s]  re-read contents and check every chunk hash
  vault backup | backups | verify [file]  vault.db snapshot (content files are not copied)
  vault reconcile [--fix]                 startup reconciliation on demand (report only unless --fix)
`)
}

// certReloader serves the newest certificate from disk (renewed Tailscale certificates take effect
// without a restart).
type certReloader struct {
	certPath, keyPath string
	mu                sync.Mutex
	cert              *tls.Certificate
	mod               time.Time
	checked           time.Time
}

func (c *certReloader) get(*tls.ClientHelloInfo) (*tls.Certificate, error) {
	c.mu.Lock()
	defer c.mu.Unlock()
	if c.cert != nil && time.Since(c.checked) < time.Minute {
		return c.cert, nil
	}
	c.checked = time.Now()
	fi, err := os.Stat(c.certPath)
	if err != nil {
		if c.cert != nil {
			return c.cert, nil
		}
		return nil, err
	}
	if c.cert != nil && fi.ModTime().Equal(c.mod) {
		return c.cert, nil
	}
	cert, err := tls.LoadX509KeyPair(c.certPath, c.keyPath)
	if err != nil {
		if c.cert != nil {
			return c.cert, nil
		}
		return nil, err
	}
	c.cert, c.mod = &cert, fi.ModTime()
	return c.cert, nil
}

func fileExists(p string) bool { _, err := os.Stat(p); return err == nil }

// listen retries until the address can be bound: at boot the Tailscale address may not exist yet.
func listen(ctx context.Context, addr string, log *slog.Logger) (net.Listener, error) {
	var last time.Time
	for {
		ln, err := net.Listen("tcp", addr)
		if err == nil {
			return ln, nil
		}
		if time.Since(last) > time.Minute {
			log.Warn("cannot listen yet, retrying", "addr", addr, "err", err)
			last = time.Now()
		}
		select {
		case <-ctx.Done():
			return nil, ctx.Err()
		case <-time.After(3 * time.Second):
		}
	}
}

func parseHM(s string) (int, int, error) {
	h, m, ok := strings.Cut(s, ":")
	hh, err1 := strconv.Atoi(h)
	mm, err2 := strconv.Atoi(m)
	if !ok || err1 != nil || err2 != nil || hh < 0 || hh > 23 || mm < 0 || mm > 59 {
		return 0, 0, fmt.Errorf("bad time %q (want HH:MM)", s)
	}
	return hh, mm, nil
}

func serve(s settings) error {
	log := newLogger(s.logLevel)
	hh, mm, err := parseHM(s.backupAt)
	if err != nil {
		return err
	}
	if !server.ValidRegistration(s.register) {
		return fmt.Errorf("VEYRA_SYNC_REGISTRATION must be open, token or closed, not %q", s.register)
	}
	st, err := store.Open(s.dbPath, store.Options{})
	if err != nil {
		return fmt.Errorf("open database: %w", err)
	}
	defer st.Close()

	cfg := server.Defaults()
	cfg.Version = version
	cfg.Registration = s.register
	srv := server.New(cfg, st, log)

	// Veyra Vault and Stash (docs/VAULT_SPEC.md §10): optional; if its folders are missing or not
	// writable, Sync keeps working and the Vault routes answer 503 vault_unavailable.
	vs, err := loadVaultSettings()
	if err != nil {
		return err
	}
	jobs, err := vs.jobs()
	if err != nil {
		return err
	}
	if vs.enabled {
		v, err := openVault(vs, false)
		if err != nil {
			log.Error("vault unavailable", "err", err)
		} else {
			defer v.Close()
			srv.AttachVault(v)
			r := v.ReconcileReport
			log.Info("vault ready", "schema", vaultstore.SchemaVersion(), "renamed", r.Renamed, "damaged", r.MarkedDamaged, "stray", r.StrayParts,
				"orphans", r.Orphans, "bad_refs", r.BadRefs, "backup_at_utc", vs.backupAt)
		}
	}

	ctx, stop := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM)
	defer stop()

	ln, err := listen(ctx, s.listen, log)
	if err != nil {
		return nil // stopped before the address appeared
	}
	hs := &http.Server{
		Handler:           srv.Handler(),
		ReadHeaderTimeout: 10 * time.Second,
		ReadTimeout:       2 * time.Minute,
		IdleTimeout:       2 * time.Minute,
		MaxHeaderBytes:    16 << 10,
		ErrorLog:          slog.NewLogLogger(log.Handler(), slog.LevelWarn),
	}
	useTLS := fileExists(s.tlsCert) && fileExists(s.tlsKey)
	if useTLS {
		cr := &certReloader{certPath: s.tlsCert, keyPath: s.tlsKey}
		if _, err := cr.get(nil); err != nil {
			return fmt.Errorf("tls certificate: %w", err)
		}
		hs.TLSConfig = &tls.Config{MinVersion: tls.VersionTLS13, GetCertificate: cr.get}
	}
	log.Info("veyra-sync started", "version", version, "listen", s.listen, "tls", useTLS, "schema", store.SchemaVersion(),
		"backup_at_utc", s.backupAt, "registration", s.register, "backup_keep", s.backupKeep)

	mctx, mcancel := context.WithCancel(ctx)
	defer mcancel()
	go srv.RunMaintenance(mctx, server.BackupConfig{Dir: s.backupDir, Keep: s.backupKeep, AtHour: hh, AtMinute: mm})
	go srv.RunVaultJobs(mctx, jobs)

	errc := make(chan error, 1)
	go func() {
		if useTLS {
			errc <- hs.ServeTLS(ln, "", "")
		} else {
			errc <- hs.Serve(ln)
		}
	}()
	select {
	case <-ctx.Done():
	case err := <-errc:
		if !errors.Is(err, http.ErrServerClosed) {
			return err
		}
	}
	log.Info("shutting down")
	srv.Close()
	sctx, cancel := context.WithTimeout(context.Background(), 15*time.Second)
	defer cancel()
	return hs.Shutdown(sctx)
}

func healthcheck(s settings) error {
	scheme := "http"
	if fileExists(s.tlsCert) && fileExists(s.tlsKey) {
		scheme = "https"
	}
	c := &http.Client{Timeout: 5 * time.Second, Transport: &http.Transport{
		// Liveness only: the certificate names the tailnet host, not the listen address.
		TLSClientConfig: &tls.Config{InsecureSkipVerify: true}, //nolint:gosec
	}}
	resp, err := c.Get(scheme + "://" + s.listen + "/healthz")
	if err != nil {
		return err
	}
	defer resp.Body.Close()
	if resp.StatusCode != http.StatusOK {
		return fmt.Errorf("healthz: %s", resp.Status)
	}
	return nil
}
