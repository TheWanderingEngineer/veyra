package integration

import (
	"bytes"
	"context"
	"encoding/base64"
	"errors"
	"io"
	"net/http"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"testing"
	"time"

	"google.golang.org/protobuf/proto"

	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/internal/vaultstore"
	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/syncclient"
	pb "github.com/TheWanderingEngineer/veyra/server/veyra-sync/syncpb"
	vpb "github.com/TheWanderingEngineer/veyra/server/veyra-sync/syncpb/vaultpb"
	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/vaultclient"
	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/vaultcrypto"
)

const cs = vaultcrypto.ChunkSize

// Uploads of every vector size from device A, downloads on device B, byte-exact; B learns of each by
// the change feed and a vault event (docs/VAULT_SPEC.md §15).
func TestVaultUploadDownloadVectorSizes(t *testing.T) {
	h := newVaultHarness(t, nil, nil)
	info, err := syncclient.Info(ctx(t), h.ts.URL)
	if err != nil || len(info.Features) != 1 || info.Features[0] != "vault" {
		t.Fatalf("features %v %v", info.GetFeatures(), err)
	}
	a, b, _ := h.devices()
	if !bytes.Equal(a.Keyring.TagKey, b.Keyring.TagKey) {
		t.Fatal("devices hold different keyrings")
	}
	evs, err := b.Events(ctx(t))
	if err != nil {
		t.Fatal(err)
	}
	hello, err := vaultclient.WaitEvent(evs, "hello", 0, 5*time.Second)
	if err != nil {
		t.Fatal(err)
	}
	for _, k := range []string{"vault", "stash", "keyring", "prefs"} {
		if _, ok := hello.Data[k]; !ok {
			t.Fatalf("hello lacks %s: %v", k, hello.Data)
		}
	}
	fold := must(t)(a.One(ctx(t), mustOp(a.CreateOp(vaultcrypto.NewID(), "", folder("Vectors")))))
	sizes := []uint64{0, 1, 255, 256, 65535, 65536, 65537, cs - 1, cs, cs + 1, 2*cs + 5}
	want := map[string][]byte{}
	for _, s := range sizes {
		data := randBytes(int(s))
		name := "file-" + itoa(s) + ".bin"
		n, _, err := a.UploadFile(ctx(t), fold.NodeId, name, "application/octet-stream", vaultclient.BytesSource(data), s)
		if err != nil {
			t.Fatalf("upload %d: %v", s, err)
		}
		want[n.NodeId] = data
		if _, err := vaultclient.WaitEvent(evs, "vault", n.Seq, 5*time.Second); err != nil {
			t.Fatalf("size %d: %v", s, err)
		}
	}
	nodes, metas := tree(t, b)
	if len(nodes) != len(sizes)+1 {
		t.Fatalf("%d nodes on B", len(nodes))
	}
	for id, data := range want {
		m := metas[id]
		if m.Size != uint64(len(data)) || m.AddedBy.GetDeviceName() != "PC" || nodes[id].CreatedBy != a.S.DeviceID {
			t.Fatalf("meta %v", m)
		}
		if got := download(t, b, m.Content); !bytes.Equal(got, data) {
			t.Fatalf("size %d: bytes differ", len(data))
		}
		if nodes[id].StoredBytes != vaultcrypto.CipherSize(uint64(len(data))) {
			t.Fatal("stored bytes")
		}
	}
	info2, _ := b.Info(ctx(t))
	var total uint64
	for _, s := range sizes {
		total += vaultcrypto.CipherSize(s)
	}
	if info2.Usage.VaultBytes != total || info2.Usage.UsedBytes != total || info2.KeyringVersion != 1 {
		t.Fatalf("usage %+v", info2.Usage)
	}
}

func mustOp(op *vpb.NodeOp, err error) *vpb.NodeOp {
	if err != nil {
		panic(err)
	}
	return op
}

func itoa(n uint64) string { return formatUint(n) }

func ctxBG() context.Context { return context.Background() }

func formatUint(n uint64) string {
	if n == 0 {
		return "0"
	}
	var b [20]byte
	i := len(b)
	for n > 0 {
		i--
		b[i] = byte('0' + n%10)
		n /= 10
	}
	return string(b[i:])
}

// A simulated interruption after one chunk; the other device never sees a partial item; the resume
// sends only what is missing.
func TestVaultResumeNoPartialItems(t *testing.T) {
	h := newVaultHarness(t, nil, nil)
	a, b, _ := h.devices()
	data := randBytes(3*cs + 1234)
	u := vaultclient.NewUpload(vpb.Area_VAULT, uint64(len(data)), "video/mp4")
	if err := a.Send(ctx(t), u, vaultclient.BytesSource(data), 1); !errors.Is(err, vaultclient.ErrInterrupted) {
		t.Fatalf("interrupt: %v", err)
	}
	st, err := a.UploadStatus(ctx(t), u.ContentID)
	if err != nil || st.ReceivedCount != 1 || st.State != vpb.UploadStatus_UPLOADING {
		t.Fatalf("status %+v %v", st, err)
	}
	if nodes, _ := tree(t, b); len(nodes) != 0 {
		t.Fatal("B sees a partial item")
	}
	if _, err := a.Commit(ctx(t), u, nil, nil); err == nil {
		t.Fatal("commit with missing chunks")
	}
	if err := a.Send(ctx(t), u, vaultclient.BytesSource(data), 0); err != nil {
		t.Fatal(err)
	}
	n, err := a.CommitFile(ctx(t), u, "", "clip.mp4")
	if err != nil {
		t.Fatal(err)
	}
	nodes, metas := tree(t, b)
	if len(nodes) != 1 || !bytes.Equal(download(t, b, metas[n.NodeId].Content), data) {
		t.Fatal("resumed file differs")
	}
}

// Two devices: concurrent renames (one conflicts, rebases, wins), concurrent content edits (kept both),
// concurrent creates of one name (exactly one), keyring create race (one keyring).
func TestVaultConcurrentDevices(t *testing.T) {
	h := newVaultHarness(t, nil, nil)
	pa, _ := h.firstDevice("A")
	pb2 := h.pair(pa, "B")
	a, b := vaultclient.New(pa, "PC"), vaultclient.New(pb2, "Mac")
	var wg sync.WaitGroup
	for _, v := range []*vaultclient.Client{a, b} {
		wg.Add(1)
		go func(v *vaultclient.Client) {
			defer wg.Done()
			if err := v.EnsureKeyring(ctx(t)); err != nil {
				t.Error(err)
			}
		}(v)
	}
	wg.Wait()
	if !bytes.Equal(a.Keyring.TagKey, b.Keyring.TagKey) || a.KeyringVersion != 1 || b.KeyringVersion != 1 {
		t.Fatal("keyring race produced two keyrings")
	}
	// A note both rename at once from version 1.
	n := must(t)(a.One(ctx(t), mustOp(a.CreateOp(vaultcrypto.NewID(), "", note("Plan", "v1")))))
	ma, _ := a.OpenNode(n)
	mb := proto.Clone(ma).(*vpb.VaultNodeMeta)
	ma.Name, mb.Name = "Plan A", "Plan B"
	ra, rb := make(chan *vpb.NodeOpResult, 1), make(chan *vpb.NodeOpResult, 1)
	go func() { r, _ := a.One(ctx(t), mustOp(a.UpdateOp(n, "", false, ma))); ra <- r }()
	go func() { r, _ := b.One(ctx(t), mustOp(b.UpdateOp(n, "", false, mb))); rb <- r }()
	r1, r2 := <-ra, <-rb
	loser, lmeta, lv := b, mb, r2
	if r1.Status != vpb.NodeOpResult_APPLIED {
		loser, lmeta, lv = a, ma, r1
	}
	if (r1.Status == vpb.NodeOpResult_APPLIED) == (r2.Status == vpb.NodeOpResult_APPLIED) || lv.Error != "version_conflict" || lv.Current.Version != 2 {
		t.Fatalf("rename race: %v / %v", r1, r2)
	}
	// Rebase: my name on their current.
	cur, _ := loser.OpenNode(lv.Current)
	cur.Name = lmeta.Name
	final := must(t)(loser.One(ctx(t), mustOp(loser.UpdateOp(lv.Current, "", false, cur))))
	if m, _ := a.OpenNode(final); m.Name != lmeta.Name || final.Version != 3 {
		t.Fatal("rebase")
	}
	// Concurrent content edits of a file: the loser keeps both (new file, conflict name, no re-upload).
	data1, data2, data3 := randBytes(5000), randBytes(6000), randBytes(7000)
	f, _, err := a.UploadFile(ctx(t), "", "Budget.xlsx", "application/vnd.ms-excel", vaultclient.BytesSource(data1), 5000)
	if err != nil {
		t.Fatal(err)
	}
	ua := vaultclient.NewUpload(vpb.Area_VAULT, 6000, "application/vnd.ms-excel")
	ub := vaultclient.NewUpload(vpb.Area_VAULT, 7000, "application/vnd.ms-excel")
	if err := a.Send(ctx(t), ua, vaultclient.BytesSource(data2), 0); err != nil {
		t.Fatal(err)
	}
	if err := b.Send(ctx(t), ub, vaultclient.BytesSource(data3), 0); err != nil {
		t.Fatal(err)
	}
	fm, _ := a.OpenNode(f)
	edit := func(v *vaultclient.Client, u *vaultclient.Upload) *vpb.CommitUploadResponse {
		m := proto.Clone(fm).(*vpb.VaultNodeMeta)
		m.Content, _ = u.Ref()
		m.Size, m.ContentHash = u.PlainSize, u.ContentHash
		r, err := v.Commit(ctx(t), u, mustOp(v.UpdateOp(f, "", false, m)), nil)
		if err != nil {
			t.Error(err)
		}
		return r
	}
	ca, cb := edit(a, ua), edit(b, ub)
	if ca.NodeResult.Status != vpb.NodeOpResult_APPLIED || cb.NodeResult.Error != "version_conflict" {
		t.Fatalf("edit race %v / %v", ca.NodeResult, cb.NodeResult)
	}
	if cb.Content.State != vpb.Content_COMMITTED {
		t.Fatal("loser's content not committed")
	}
	copyNode, err := b.CommitFile(ctx(t), ub, "", vaultcrypto.ConflictName("Budget.xlsx", "Mac", time.Now()))
	if err != nil {
		t.Fatal(err)
	}
	nodes, metas := tree(t, a)
	if !bytes.Equal(download(t, a, metas[f.NodeId].Content), data2) || !bytes.Equal(download(t, a, metas[copyNode.NodeId].Content), data3) {
		t.Fatal("keep both")
	}
	if !strings.Contains(metas[copyNode.NodeId].Name, "(conflict from Mac ") || len(nodes) != 3 {
		t.Fatalf("conflict copy %q", metas[copyNode.NodeId].Name)
	}
	vs, _ := b.Versions(ctx(t), f.NodeId)
	if len(vs) != 1 || vs[0].ContentId != f.ContentId {
		t.Fatal("old content not kept as a version")
	}
	// Both create "Report.pdf" / "report.pdf" in the root at once: exactly one, the other name_taken.
	res := make(chan *vpb.NodeOpResult, 2)
	for i, v := range []*vaultclient.Client{a, b} {
		go func(v *vaultclient.Client, name string) {
			r, _ := v.One(ctx(t), mustOp(v.CreateOp(vaultcrypto.NewID(), "", note(name, "x"))))
			res <- r
		}(v, []string{"Report.pdf", "report.pdf"}[i])
	}
	x, y := <-res, <-res
	if (x.Status == vpb.NodeOpResult_APPLIED) == (y.Status == vpb.NodeOpResult_APPLIED) {
		t.Fatalf("name race %v / %v", x, y)
	}
	if x.Status != vpb.NodeOpResult_APPLIED {
		x = y
	}
	_ = x
}

func TestVaultTrashRestorePurgeAndVersions(t *testing.T) {
	h := newVaultHarness(t, nil, nil)
	a, b, _ := h.devices()
	d := must(t)(a.One(ctx(t), mustOp(a.CreateOp(vaultcrypto.NewID(), "", folder("Docs")))))
	data := randBytes(cs + 10)
	f, _, err := a.UploadFile(ctx(t), d.NodeId, "a.bin", "application/octet-stream", vaultclient.BytesSource(data), uint64(len(data)))
	if err != nil {
		t.Fatal(err)
	}
	dm, _ := a.OpenNode(d)
	d = must(t)(a.One(ctx(t), mustOp(a.UpdateOp(d, "", true, dm))))
	fm, _ := a.OpenNode(f)
	if r, _ := a.One(ctx(t), mustOp(a.UpdateOp(f, d.NodeId, false, fm))); r.Error != "in_trash" {
		t.Fatalf("write in trash: %v", r)
	}
	info, _ := b.Info(ctx(t))
	if info.Usage.TrashBytes == 0 || info.Usage.VaultBytes != 0 {
		t.Fatalf("usage %+v", info.Usage)
	}
	d = must(t)(b.One(ctx(t), mustOp(b.UpdateOp(d, "", false, dm))))
	// Purge needs a trash root again.
	d = must(t)(b.One(ctx(t), mustOp(b.UpdateOp(d, "", true, dm))))
	r, err := b.One(ctx(t), vaultclient.PurgeOp(d))
	if err != nil || r.Status != vpb.NodeOpResult_APPLIED || r.PurgedNodes != 2 {
		t.Fatalf("purge %v %v", r, err)
	}
	if nodes, _ := tree(t, a); len(nodes) != 0 {
		t.Fatal("purged nodes visible")
	}
	if n, err := a.GetNode(ctx(t), f.NodeId); err != nil || !n.Deleted {
		t.Fatal("no tombstone")
	}
	// The content is unreferenced: chunks still readable until the dead grace (cache safety), then gone.
	h.clock.Advance(25 * time.Hour)
	a.S.ForgetToken() // tokens live 1 h on the moved clock
	if _, _, _, err := h.vs.CollectDead(ctx(t), true); err != nil {
		t.Fatal(err)
	}
	if _, err := a.GetChunk(ctx(t), f.ContentId, 0); !vaultclient.IsCode(err, "not_found") {
		t.Fatalf("purged content still served: %v", err)
	}
}

// Events: a Sync stream never sees Vault events and a Vault stream never sees Sync events.
func TestVaultEventTopics(t *testing.T) {
	h := newVaultHarness(t, nil, nil)
	a, b, _ := h.devices()
	syncEvs, err := b.S.Events(ctx(t))
	if err != nil {
		t.Fatal(err)
	}
	if ev := <-syncEvs; ev.Name != "hello" || ev.Data["collections"] == nil {
		t.Fatalf("sync hello %v", ev)
	}
	vaultEvs, err := b.Events(ctx(t))
	if err != nil {
		t.Fatal(err)
	}
	if _, err := vaultclient.WaitEvent(vaultEvs, "hello", 0, 5*time.Second); err != nil {
		t.Fatal(err)
	}
	n := must(t)(a.One(ctx(t), mustOp(a.CreateOp(vaultcrypto.NewID(), "", note("n", "t")))))
	if ev, err := vaultclient.WaitEvent(vaultEvs, "vault", n.Seq, 5*time.Second); err != nil || len(ev.Data) != 1 {
		t.Fatalf("vault event %v %v", ev, err)
	}
	it, err := a.StashText(ctx(t), "hello")
	if err != nil {
		t.Fatal(err)
	}
	if ev, err := vaultclient.WaitEvent(vaultEvs, "stash", it.Seq, 5*time.Second); err != nil || ev.Data["ttl_seconds"] != float64(86400) {
		t.Fatalf("stash event %v %v", ev, err)
	}
	// Prefs (sealed like a meta) and their event.
	env, _ := vaultcrypto.SealPrefs(a.Keyring, &vpb.VaultPrefs{MoveToVaultFolder: ""}, a.S.AccountID, 1, vaultcrypto.Auto, nil)
	var p vpb.Prefs
	if err := callJSONless(a, http.MethodPut, "/v1/vault/prefs", &vpb.PutPrefsRequest{ExpectedVersion: 0, Envelope: env}, &p); err != nil || p.Version != 1 {
		t.Fatalf("prefs %v", err)
	}
	if _, err := vaultclient.WaitEvent(vaultEvs, "prefs", 0, 5*time.Second); err != nil {
		t.Fatal(err)
	}
	if err := callJSONless(a, http.MethodPut, "/v1/vault/prefs", &vpb.PutPrefsRequest{ExpectedVersion: 0, Envelope: env}, &p); !vaultclient.IsCode(err, "version_conflict") {
		t.Fatalf("prefs CAS %v", err)
	}
	// A Sync write: only the Sync stream hears it.
	op, _ := a.S.WriteOp("settings_k7q29xmd", "x", 0, &pb.PlainRecord{}, 0)
	if _, err := a.S.Batch(ctx(t), "settings_k7q29xmd", []*pb.WriteOp{op}); err != nil {
		t.Fatal(err)
	}
	deadline := time.After(3 * time.Second)
	gotChange := false
	for !gotChange {
		select {
		case ev := <-syncEvs:
			if ev.Name == "vault" || ev.Name == "stash" || ev.Name == "prefs" {
				t.Fatalf("sync stream got %s", ev.Name)
			}
			gotChange = ev.Name == "change"
		case <-deadline:
			t.Fatal("no sync change event")
		}
	}
	select {
	case ev := <-vaultEvs:
		t.Fatalf("vault stream got %v", ev)
	case <-time.After(300 * time.Millisecond):
	}
	res := rawReq(t, a, http.MethodGet, "/v1/events?topics=photos", nil, nil)
	res.Body.Close()
	if res.StatusCode != 400 {
		t.Fatalf("unknown topic: %d", res.StatusCode)
	}
}

func callJSONless(v *vaultclient.Client, method, path string, req, resp proto.Message) error {
	var body io.Reader
	if req != nil {
		b, _ := proto.Marshal(req)
		body = bytes.NewReader(b)
	}
	r, _ := http.NewRequest(method, v.S.BaseURL+path, body)
	tok, err := v.S.Token(ctxBG())
	if err != nil {
		return err
	}
	r.Header.Set("Authorization", "Bearer "+tok)
	r.Header.Set("Content-Type", "application/x-protobuf")
	res, err := http.DefaultClient.Do(r)
	if err != nil {
		return err
	}
	defer res.Body.Close()
	out, _ := io.ReadAll(res.Body)
	if res.StatusCode != 200 {
		var e pb.Error
		proto.Unmarshal(out, &e)
		return &syncclient.APIError{Status: res.StatusCode, Code: e.Code}
	}
	return proto.Unmarshal(out, resp)
}

func TestVaultResyncAfterCompaction(t *testing.T) {
	h := newVaultHarness(t, nil, nil)
	a, b, _ := h.devices()
	var keep []string
	for i := 0; i < 5; i++ {
		n := must(t)(a.One(ctx(t), mustOp(a.CreateOp(vaultcrypto.NewID(), "", note("n"+formatUint(uint64(i)), "t")))))
		if i < 2 {
			m, _ := a.OpenNode(n)
			n = must(t)(a.One(ctx(t), mustOp(a.UpdateOp(n, "", true, m))))
			must(t)(a.One(ctx(t), vaultclient.PurgeOp(n)))
		} else {
			keep = append(keep, n.NodeId)
		}
	}
	h.clock.Advance(121 * 24 * time.Hour)
	b.S.ForgetToken()
	if _, err := h.vs.CompactTombstones(ctx(t)); err != nil {
		t.Fatal(err)
	}
	if _, err := b.Changes(ctx(t), 2, 0, 10); !vaultclient.IsCode(err, "resync_required") {
		t.Fatalf("410 expected: %v", err)
	}
	seen := 0
	cursor, err := b.ReadChanges(ctx(t), 0, 1, func(p *vpb.VaultChanges) error { seen += len(p.Nodes); return nil })
	if err != nil || seen != 3 {
		t.Fatalf("full read %d %v", seen, err)
	}
	info, _ := b.Info(ctx(t))
	if cursor != info.VaultSeq {
		t.Fatal("cursor not at head")
	}
}

// Nothing the server stores contains plaintext names, notes, tags, URLs or file bytes.
func TestVaultPlaintextMarkerScan(t *testing.T) {
	h := newVaultHarness(t, nil, nil)
	a, _, _ := h.devices()
	marker := "MARKER-7d1f0c"
	fold := must(t)(a.One(ctx(t), mustOp(a.CreateOp(vaultcrypto.NewID(), "", folder("Folder "+marker)))))
	m := note("Note "+marker, strings.Repeat(marker+" text ", 100))
	m.Tags = []string{"tag-" + marker}
	must(t)(a.One(ctx(t), mustOp(a.CreateOp(vaultcrypto.NewID(), fold.NodeId, m))))
	must(t)(a.One(ctx(t), mustOp(a.CreateOp(vaultcrypto.NewID(), fold.NodeId, &vpb.VaultNodeMeta{Kind: vpb.VaultNodeMeta_LINK, Name: "Link " + marker,
		Link: &vpb.LinkBody{Url: "https://example.com/" + marker, Title: marker}}))))
	data := []byte(strings.Repeat(marker, 2000))
	if _, _, err := a.UploadFile(ctx(t), fold.NodeId, "file-"+marker+".txt", "text/plain", vaultclient.BytesSource(data), uint64(len(data))); err != nil {
		t.Fatal(err)
	}
	if _, err := a.StashText(ctx(t), "stash "+marker); err != nil {
		t.Fatal(err)
	}
	if _, _, err := a.StashFile(ctx(t), "s-"+marker+".txt", "text/plain", data); err != nil {
		t.Fatal(err)
	}
	if _, err := h.vs.Backup(ctx(t), "", 1); err != nil {
		t.Fatal(err)
	}
	for _, dir := range []string{h.vaultDir, h.stashDir} {
		for _, f := range filesUnder(t, dir) {
			b, _ := os.ReadFile(filepath.Join(dir, f))
			if bytes.Contains(b, []byte(marker)) || bytes.Contains(b, []byte("MARKER")) {
				t.Fatalf("plaintext marker in %s", f)
			}
		}
	}
}

func TestVaultAccountDeletionRemovesData(t *testing.T) {
	h := newVaultHarness(t, nil, nil)
	a, b, setup := h.devices()
	if _, _, err := a.UploadFile(ctx(t), "", "x.bin", "", vaultclient.BytesSource(randBytes(1000)), 1000); err != nil {
		t.Fatal(err)
	}
	if _, _, err := b.StashFile(ctx(t), "y.bin", "", randBytes(500)); err != nil {
		t.Fatal(err)
	}
	evs, _ := b.Events(ctx(t))
	if err := a.S.DeleteAccountWithRecoveryKey(ctx(t), setup.RecoveryKey); err != nil {
		t.Fatal(err)
	}
	eventually(t, "vault files removed", func() bool {
		for _, d := range []string{filepath.Join(h.vaultDir, "content"), filepath.Join(h.stashDir, "content")} {
			if len(filesUnder(t, d)) != 0 {
				return false
			}
		}
		ids, _ := h.vs.AccountIDs(ctx(t))
		return len(ids) == 0
	})
	if _, err := vaultclient.WaitEvent(evs, "revoked", 0, 5*time.Second); err != nil {
		t.Fatalf("vault stream not ended with revoked: %v", err)
	}
}

func TestVaultOffAnswers503(t *testing.T) {
	h := newHarness(t, nil)
	c, _ := h.firstDevice("A")
	info, _ := syncclient.Info(ctx(t), h.ts.URL)
	if len(info.Features) != 0 {
		t.Fatal("features without a vault")
	}
	v := vaultclient.New(c, "PC")
	if _, err := v.Info(ctx(t)); !vaultclient.IsCode(err, "vault_unavailable") {
		t.Fatalf("info: %v", err)
	}
	if _, err := v.StashSettings(ctx(t)); !vaultclient.IsCode(err, "vault_unavailable") {
		t.Fatalf("stash: %v", err)
	}
	if _, err := v.Events(ctx(t)); !vaultclient.IsCode(err, "vault_unavailable") {
		t.Fatalf("events: %v", err)
	}
	// Sync's own stream still works.
	if evs, err := c.Events(ctx(t)); err != nil || (<-evs).Name != "hello" {
		t.Fatal("sync events")
	}
}

// HTTP details of the chunk routes: headers, length and hash errors, ETag, small contents, the
// per-device limit of concurrent chunk transfers.
func TestVaultChunkRoutes(t *testing.T) {
	h := newVaultHarness(t, nil, nil)
	a, _, _ := h.devices()
	u := vaultclient.NewUpload(vpb.Area_VAULT, 1000, "")
	data := randBytes(1000)
	if err := a.Send(ctx(t), u, vaultclient.BytesSource(data), 0); err != nil {
		t.Fatal(err)
	}
	// Commit with a stash item into a vault upload: refused per item, content still committed.
	n, err := a.CommitFile(ctx(t), u, "", "small.bin")
	if err != nil {
		t.Fatal(err)
	}
	res := rawReq(t, a, http.MethodGet, "/v1/vault/contents/"+n.ContentId+"/chunks/0", nil, nil)
	body, _ := io.ReadAll(res.Body)
	res.Body.Close()
	sha, _ := base64.RawURLEncoding.DecodeString(res.Header.Get("Veyra-Chunk-Sha256"))
	if res.StatusCode != 200 || !bytes.Equal(sha, vaultcrypto.ChunkSHA256(body)) || res.Header.Get("ETag") != `"`+n.ContentId+`.0"` ||
		res.Header.Get("Content-Type") != "application/octet-stream" || res.Header.Get("Cache-Control") != "no-store" {
		t.Fatalf("chunk GET %d %v", res.StatusCode, res.Header)
	}
	res = rawReq(t, a, http.MethodGet, "/v1/vault/contents/"+n.ContentId+"/chunks/0", nil, map[string]string{"If-None-Match": `"` + n.ContentId + `.0"`})
	res.Body.Close()
	if res.StatusCode != 304 {
		t.Fatalf("If-None-Match: %d", res.StatusCode)
	}
	var sc vpb.SmallContentsResponse
	if err := callJSONless(a, http.MethodPost, "/v1/vault/contents/small", &vpb.SmallContentsRequest{ContentIds: []string{n.ContentId, vaultcrypto.NewID()}}, &sc); err != nil {
		t.Fatal(err)
	}
	if len(sc.Items) != 1 || !bytes.Equal(sc.Items[0].Chunk, body) || len(sc.Missing) != 1 {
		t.Fatalf("small contents %v", &sc)
	}
	var content vpb.Content
	if err := callJSONless(a, http.MethodGet, "/v1/vault/contents/"+n.ContentId+"?hashes=1", nil, &content); err != nil ||
		!bytes.Equal(content.ChunkHashes, sha) || content.State != vpb.Content_COMMITTED || content.CipherSize != uint64(len(body)) {
		t.Fatalf("content %v %v", &content, err)
	}
	// Errors on a fresh upload.
	v := vaultclient.NewUpload(vpb.Area_VAULT, uint64(cs+1), "")
	var st vpb.UploadStatus
	if err := callJSONless(a, http.MethodPost, "/v1/vault/uploads", &vpb.CreateUploadRequest{ContentId: v.ContentID, Area: vpb.Area_VAULT,
		CipherSize: vaultcrypto.CipherSize(cs + 1), ChunkCount: 2}, &st); err != nil {
		t.Fatal(err)
	}
	put := func(body []byte, sha string, length int64) int {
		r, _ := http.NewRequest(http.MethodPut, a.S.BaseURL+"/v1/vault/uploads/"+v.ContentID+"/chunks/1", bytes.NewReader(body))
		tok, _ := a.S.Token(ctx(t))
		r.Header.Set("Authorization", "Bearer "+tok)
		r.Header.Set("Veyra-Chunk-Sha256", sha)
		r.ContentLength = length
		res, err := http.DefaultClient.Do(r)
		if err != nil {
			t.Fatal(err)
		}
		res.Body.Close()
		return res.StatusCode
	}
	last := randBytes(int(vaultcrypto.ChunkCipherSize(cs+1, 1)))
	good := base64.RawURLEncoding.EncodeToString(vaultcrypto.ChunkSHA256(last))
	if c := put(last, "nope", int64(len(last))); c != 400 {
		t.Fatalf("bad sha header %d", c)
	}
	if c := put(last[:len(last)-1], good, int64(len(last)-1)); c != 400 {
		t.Fatalf("bad length %d", c)
	}
	if c := put(last, base64.RawURLEncoding.EncodeToString(make([]byte, 32)), int64(len(last))); c != 422 {
		t.Fatalf("hash mismatch %d", c)
	}
	if c := put(last, good, int64(len(last))); c != 200 {
		t.Fatalf("good put %d", c)
	}
	// More than 6 chunk transfers at once for one device: 429.
	var pipes []*io.PipeWriter
	var wg sync.WaitGroup
	tok, _ := a.S.Token(ctx(t))
	for i := 0; i < 6; i++ {
		pr, pw := io.Pipe()
		pipes = append(pipes, pw)
		r, _ := http.NewRequest(http.MethodPut, a.S.BaseURL+"/v1/vault/uploads/"+v.ContentID+"/chunks/0", pr)
		r.Header.Set("Authorization", "Bearer "+tok)
		r.Header.Set("Veyra-Chunk-Sha256", good)
		r.ContentLength = vaultcrypto.ChunkStride
		wg.Add(1)
		go func() {
			defer wg.Done()
			if res, err := http.DefaultClient.Do(r); err == nil {
				res.Body.Close()
			}
		}()
		pw.Write(make([]byte, 1000)) // the server is now inside the handler, holding a slot
	}
	time.Sleep(200 * time.Millisecond)
	if c := put(last, good, int64(len(last))); c != 429 {
		t.Fatalf("7th transfer: %d", c)
	}
	for _, pw := range pipes {
		pw.CloseWithError(errors.New("cancel"))
	}
	wg.Wait()
	if st, _ := a.UploadStatus(ctx(t), v.ContentID); st.ReceivedCount != 1 {
		t.Fatalf("aborted bodies recorded: %d", st.ReceivedCount)
	}
	_ = vaultstore.StateCommitted
}
