// Package integration runs the real server (store + HTTP API on a real TCP listener) against the
// reference client (syncclient), end to end.
package integration

import (
	"context"
	"io"
	"log/slog"
	"net/http/httptest"
	"path/filepath"
	"sync"
	"testing"
	"time"

	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/internal/server"
	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/internal/store"
	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/syncclient"
)

// fakeClock lets tests move time forward (tombstone expiry, token expiry).
type fakeClock struct {
	mu  sync.Mutex
	off time.Duration
}

func (c *fakeClock) Now() time.Time { c.mu.Lock(); defer c.mu.Unlock(); return time.Now().Add(c.off) }
func (c *fakeClock) Advance(d time.Duration) {
	c.mu.Lock()
	c.off += d
	c.mu.Unlock()
}

type harness struct {
	t      *testing.T
	ts     *httptest.Server
	st     *store.Store
	srv    *server.Server
	clock  *fakeClock
	dbPath string
	cfg    server.Config
}

// cheap Argon2id limits keep tests fast; production uses the moderate limits.
var testLimits = syncclient.RecoveryLimits{Ops: 1, Mem: 64 * 1024}

func newHarness(t *testing.T, tweak func(*server.Config)) *harness {
	t.Helper()
	h := &harness{t: t, clock: &fakeClock{}, dbPath: filepath.Join(t.TempDir(), "sync.db")}
	st, err := store.Open(h.dbPath, store.Options{Now: h.clock.Now, SkipSynchronousFull: true})
	if err != nil {
		t.Fatal(err)
	}
	h.st = st
	h.cfg = server.Defaults()
	h.cfg.Now = h.clock.Now
	h.cfg.PingInterval = 200 * time.Millisecond
	if tweak != nil {
		tweak(&h.cfg)
	}
	h.srv = server.New(h.cfg, st, slog.New(slog.NewTextHandler(io.Discard, nil)))
	h.ts = httptest.NewUnstartedServer(h.srv.Handler())
	// Production timeouts, shortened: event streams must outlive ReadTimeout.
	h.ts.Config.ReadHeaderTimeout = time.Second
	h.ts.Config.ReadTimeout = time.Second
	h.ts.Start()
	t.Cleanup(func() {
		h.srv.Close()
		h.ts.Close()
		h.st.Close()
	})
	return h
}

func (h *harness) setupToken() string {
	tok, _, err := h.st.CreateSetupToken(context.Background(), time.Hour, "test")
	if err != nil {
		h.t.Fatal(err)
	}
	return tok
}

// firstDevice enrolls a new account.
func (h *harness) firstDevice(name string) (*syncclient.Client, *syncclient.Setup) {
	h.t.Helper()
	c, s, err := syncclient.EnrollFirst(ctx(h.t), h.ts.URL, h.setupToken(), name, "windows-x64", testLimits)
	if err != nil {
		h.t.Fatal(err)
	}
	return c, s
}

// pair enrolls a second device by pairing with c and checks both SAS strings match.
func (h *harness) pair(c *syncclient.Client, name string) *syncclient.Client {
	h.t.Helper()
	cx := ctx(h.t)
	in, err := c.StartPairing(cx)
	if err != nil {
		h.t.Fatal(err)
	}
	j, err := syncclient.JoinPairing(cx, h.ts.URL, in.Code, name, "macos-arm64")
	if err != nil {
		h.t.Fatal(err)
	}
	var jsas string
	var jerr error
	done := make(chan struct{})
	go func() { defer close(done); jsas, jerr = j.Exchange(cx) }()
	isas, _, err := in.Exchange(cx)
	if err != nil {
		h.t.Fatal(err)
	}
	<-done
	if jerr != nil {
		h.t.Fatal(jerr)
	}
	if isas != jsas {
		h.t.Fatalf("SAS differ: %s vs %s", isas, jsas)
	}
	if _, err := in.Approve(cx); err != nil {
		h.t.Fatal(err)
	}
	nc, err := j.Wait(cx)
	if err != nil {
		h.t.Fatal(err)
	}
	return nc
}

func ctx(t *testing.T) context.Context {
	c, cancel := context.WithTimeout(context.Background(), 30*time.Second)
	t.Cleanup(cancel)
	return c
}
