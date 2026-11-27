package integration

import (
	"bytes"
	"context"
	"crypto/rand"
	"io"
	"log/slog"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"testing"
	"time"

	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/internal/server"
	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/internal/store"
	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/internal/vaultstore"
	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/syncclient"
	vpb "github.com/TheWanderingEngineer/veyra/server/veyra-sync/syncpb/vaultpb"
	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/vaultclient"
)

// vharness is the integration harness with the Vault attached and its background jobs running on short
// timers (docs/VAULT_SPEC.md §15).
type vharness struct {
	*harness
	vs                 *vaultstore.Store
	vaultDir, stashDir string
}

func newVaultHarness(t *testing.T, tweak func(*server.Config), ltweak func(*vaultstore.Limits)) *vharness {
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
	h.cfg.AnonBurst = 100000
	if tweak != nil {
		tweak(&h.cfg)
	}
	h.srv = server.New(h.cfg, st, slog.New(slog.NewTextHandler(io.Discard, nil)))
	root := t.TempDir()
	vh := &vharness{harness: h, vaultDir: filepath.Join(root, "vault"), stashDir: filepath.Join(root, "stash")}
	lim := vaultstore.DefaultLimits()
	if ltweak != nil {
		ltweak(&lim)
	}
	vs, err := vaultstore.Open(vaultstore.Options{VaultDir: vh.vaultDir, StashDir: vh.stashDir, Limits: lim, Now: h.clock.Now, SkipSynchronousFull: true,
		DiskFree: func(string) (uint64, uint64, error) { return 1 << 40, 1 << 39, nil }})
	if err != nil {
		t.Fatal(err)
	}
	vh.vs = vs
	h.srv.AttachVault(vs)
	h.ts = httptest.NewUnstartedServer(h.srv.Handler())
	h.ts.Config.ReadHeaderTimeout = time.Second
	h.ts.Config.ReadTimeout = time.Second
	h.ts.Start()
	jctx, cancel := context.WithCancel(context.Background())
	jc := server.DefaultVaultJobs()
	jc.ExpiryEvery, jc.MaintainEvery, jc.CleanupEvery, jc.BackupDisabled = 100*time.Millisecond, 200*time.Millisecond, 200*time.Millisecond, true
	done := make(chan struct{})
	go func() { defer close(done); h.srv.RunVaultJobs(jctx, jc) }()
	t.Cleanup(func() {
		cancel()
		<-done
		h.srv.Close()
		h.ts.Close()
		vs.Close()
		st.Close()
	})
	return vh
}

// devices enrolls an account with two devices and their Vault clients (keyring ready on both).
func (h *vharness) devices() (*vaultclient.Client, *vaultclient.Client, *syncclient.Setup) {
	h.t.Helper()
	a, setup := h.firstDevice("A")
	b := h.pair(a, "B")
	va, vb := vaultclient.New(a, "PC"), vaultclient.New(b, "Mac")
	if err := va.EnsureKeyring(ctx(h.t)); err != nil {
		h.t.Fatal(err)
	}
	if err := vb.EnsureKeyring(ctx(h.t)); err != nil {
		h.t.Fatal(err)
	}
	return va, vb, setup
}

func randBytes(n int) []byte {
	b := make([]byte, n)
	_, _ = rand.Read(b)
	return b
}

// must(t)(v.One(...)) returns the applied node or fails the test.
func must(t *testing.T) func(*vpb.NodeOpResult, error) *vpb.Node {
	return func(r *vpb.NodeOpResult, err error) *vpb.Node {
		t.Helper()
		if err != nil {
			t.Fatal(err)
		}
		if r.Status != vpb.NodeOpResult_APPLIED {
			t.Fatalf("op %s: %s", r.Status, r.Error)
		}
		return r.Node
	}
}

func folder(name string) *vpb.VaultNodeMeta {
	return &vpb.VaultNodeMeta{Kind: vpb.VaultNodeMeta_FOLDER, Name: name, Source: "upload"}
}

func note(name, text string) *vpb.VaultNodeMeta {
	return &vpb.VaultNodeMeta{Kind: vpb.VaultNodeMeta_NOTE, Name: name, Note: &vpb.NoteBody{Text: text}, Source: "note"}
}

// tree reads the whole vault feed of a device and opens every live node's meta.
func tree(t *testing.T, v *vaultclient.Client) (map[string]*vpb.Node, map[string]*vpb.VaultNodeMeta) {
	t.Helper()
	nodes := map[string]*vpb.Node{}
	metas := map[string]*vpb.VaultNodeMeta{}
	_, err := v.ReadChanges(ctx(t), 0, 0, func(p *vpb.VaultChanges) error {
		for _, n := range p.Nodes {
			if n.Deleted {
				delete(nodes, n.NodeId)
				delete(metas, n.NodeId)
				continue
			}
			m, err := v.OpenNode(n)
			if err != nil {
				return err
			}
			nodes[n.NodeId], metas[n.NodeId] = n, m
		}
		return nil
	})
	if err != nil {
		t.Fatal(err)
	}
	return nodes, metas
}

func download(t *testing.T, v *vaultclient.Client, ref *vpb.ContentRef) []byte {
	t.Helper()
	var buf bytes.Buffer
	if err := v.Download(ctx(t), ref, &buf); err != nil {
		t.Fatal(err)
	}
	return buf.Bytes()
}

// rawReq sends a request with the device's token.
func rawReq(t *testing.T, v *vaultclient.Client, method, path string, body io.Reader, hdr map[string]string) *http.Response {
	t.Helper()
	tok, err := v.S.Token(ctx(t))
	if err != nil {
		t.Fatal(err)
	}
	r, _ := http.NewRequest(method, v.S.BaseURL+path, body)
	r.Header.Set("Authorization", "Bearer "+tok)
	for k, x := range hdr {
		r.Header.Set(k, x)
	}
	res, err := http.DefaultClient.Do(r)
	if err != nil {
		t.Fatal(err)
	}
	return res
}

// filesUnder lists the regular files below dir (relative paths).
func filesUnder(t *testing.T, dir string) []string {
	var out []string
	_ = filepath.Walk(dir, func(p string, fi os.FileInfo, err error) error {
		if err == nil && !fi.IsDir() {
			rel, _ := filepath.Rel(dir, p)
			out = append(out, rel)
		}
		return nil
	})
	return out
}

func eventually(t *testing.T, what string, cond func() bool) {
	t.Helper()
	deadline := time.Now().Add(10 * time.Second)
	for time.Now().Before(deadline) {
		if cond() {
			return
		}
		time.Sleep(50 * time.Millisecond)
	}
	t.Fatalf("timed out waiting for %s", what)
}
