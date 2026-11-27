package integration

import (
	"bytes"
	"os"
	"path/filepath"
	"testing"
	"time"

	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/internal/vaultstore"
	vpb "github.com/TheWanderingEngineer/veyra/server/veyra-sync/syncpb/vaultpb"
	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/vaultclient"
	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/vaultcrypto"
)

// Stash end to end (§9): items from A appear on B with events; move to Vault keeps the content (no
// upload) and the file is relocated from /stash to /vault; a lifetime change and the expiry timer delete
// items and their files on time.
func TestStashEndToEnd(t *testing.T) {
	h := newVaultHarness(t, nil, func(l *vaultstore.Limits) { l.StashMinTTL = time.Second })
	a, b, _ := h.devices()
	evs, err := b.Events(ctx(t))
	if err != nil {
		t.Fatal(err)
	}
	if _, err := vaultclient.WaitEvent(evs, "hello", 0, 5*time.Second); err != nil {
		t.Fatal(err)
	}
	text, err := a.StashText(ctx(t), "meeting notes for friday")
	if err != nil {
		t.Fatal(err)
	}
	img := randBytes(cs + 99)
	file, up, err := a.StashFile(ctx(t), "IMG_2041.jpg", "image/jpeg", img)
	if err != nil {
		t.Fatal(err)
	}
	if _, err := vaultclient.WaitEvent(evs, "stash", file.Seq, 5*time.Second); err != nil {
		t.Fatal(err)
	}
	ch, err := b.StashChanges(ctx(t), 0)
	if err != nil || len(ch.Items) != 2 || ch.TtlSeconds != 86400 {
		t.Fatalf("stash feed %v %v", ch, err)
	}
	var fileItem *vpb.StashItem
	for _, it := range ch.Items {
		m, err := b.OpenStash(it)
		if err != nil {
			t.Fatal(err)
		}
		if it.ExpiresAtMs != it.CreatedAtMs+86400_000 {
			t.Fatal("expires_at_ms")
		}
		if m.Kind == vpb.StashItemMeta_IMAGE {
			fileItem = it
			if !bytes.Equal(download(t, b, m.Content), img) || m.AddedBy.GetDeviceName() != "PC" {
				t.Fatal("stash image")
			}
		}
	}
	if !h.contentFile(up.ContentID, vaultstore.AreaStash) {
		t.Fatal("stash content not under /stash")
	}
	// Move to Vault from B: same content ID, nothing uploaded.
	before, _ := b.Info(ctx(t))
	r, err := b.MoveToVault(ctx(t), fileItem, "")
	if err != nil || r.Status != vpb.NodeOpResult_APPLIED || r.Node.ContentId != up.ContentID {
		t.Fatalf("to-vault %v %v", r, err)
	}
	after, _ := b.Info(ctx(t))
	if after.Usage.UsedBytes != before.Usage.UsedBytes || after.Usage.VaultBytes != vaultcrypto.CipherSize(uint64(len(img))) || after.Usage.UploadsBytes != 0 {
		t.Fatalf("usage moved %v -> %v", before.Usage, after.Usage)
	}
	eventually(t, "relocation to /vault", func() bool {
		return h.contentFile(up.ContentID, vaultstore.AreaVault) && !h.contentFile(up.ContentID, vaultstore.AreaStash)
	})
	_, metas := tree(t, a)
	if m := metas[r.Node.NodeId]; m == nil || m.Name != "IMG_2041.jpg" || !bytes.Equal(download(t, a, m.Content), img) {
		t.Fatal("moved file on A")
	}
	if _, err := vaultclient.WaitEvent(evs, "vault", r.Node.Seq, 5*time.Second); err != nil {
		t.Fatal(err)
	}
	// Text → note.
	r2, err := a.MoveToVault(ctx(t), text, "")
	if err != nil || r2.Status != vpb.NodeOpResult_APPLIED {
		t.Fatalf("text to vault %v %v", r2, err)
	}
	// Lifetime: shortest; an item older than that goes at once (settings PUT runs the expiry), a new one
	// goes when its time is up (expiry timer), with its file.
	old, err := a.StashText(ctx(t), "old")
	if err != nil {
		t.Fatal(err)
	}
	h.clock.Advance(5 * time.Second)
	st, err := a.SetStashTTL(ctx(t), 1)
	if err != nil || st.TtlSeconds != 1 || st.MinTtlSeconds != 1 {
		t.Fatalf("ttl %v %v", st, err)
	}
	ev, err := vaultclient.WaitEvent(evs, "stash", old.Seq+1, 5*time.Second)
	if err != nil || ev.Data["ttl_seconds"] != float64(1) {
		t.Fatalf("ttl event %v %v", ev, err)
	}
	ch, _ = b.StashChanges(ctx(t), old.Seq)
	if len(ch.Items) != 1 || !ch.Items[0].Deleted || ch.TtlSeconds != 1 {
		t.Fatalf("old item not expired at once: %v", ch)
	}
	young, yu, err := a.StashFile(ctx(t), "doc.pdf", "application/pdf", randBytes(3000))
	if err != nil {
		t.Fatal(err)
	}
	h.clock.Advance(2 * time.Second)
	if _, err := vaultclient.WaitEvent(evs, "stash", young.Seq+1, 5*time.Second); err != nil {
		t.Fatalf("expiry event: %v", err)
	}
	if h.contentFile(yu.ContentID, vaultstore.AreaStash) {
		t.Fatal("expired item's file kept")
	}
	if _, err := b.GetChunk(ctx(t), yu.ContentID, 0); !vaultclient.IsCode(err, "not_found") {
		t.Fatalf("expired content served: %v", err)
	}
	if _, err := a.SetStashTTL(ctx(t), 31*24*3600); !vaultclient.IsCode(err, "bad_request") {
		t.Fatal("ttl above 30 days accepted")
	}
	// Clear.
	if _, err := a.StashText(ctx(t), "c1"); err != nil {
		t.Fatal(err)
	}
	if cr, err := b.ClearStash(ctx(t)); err != nil || cr.Deleted != 1 {
		t.Fatalf("clear %v %v", cr, err)
	}
}

// contentFile reports whether a committed content's file is in the Vault or Stash folder.
func (h *vharness) contentFile(contentID string, area int) bool {
	dir := h.vaultDir
	if area == vaultstore.AreaStash {
		dir = h.stashDir
	}
	hx := vaultcrypto.IDHex(contentID)
	_, err := os.Stat(filepath.Join(dir, "content", hx[0:2], hx[2:4], hx))
	return err == nil
}
