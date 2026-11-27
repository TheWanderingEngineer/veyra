package vaultstore

import (
	"bytes"
	"context"
	"os"
	"sync"
	"testing"
	"time"

	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/vaultcrypto"
)

func TestNodeCASAndReplay(t *testing.T) {
	e := newEnv(t, nil)
	op := createOp(id(), "", false, "")
	n := e.mustApply(op)
	if n.Version != 1 || n.Seq != 1 || n.CreatedBy != dev {
		t.Fatalf("created %+v", n)
	}
	// Same op again: replayed; same node ID with another op: node_exists.
	if r := e.one(op); r.Status != Applied || !r.Replayed {
		t.Fatalf("replay %+v", r)
	}
	op2 := op
	op2.OpID = opID()
	if r := e.one(op2); r.Status != Conflict || r.Error != "node_exists" || r.Current.Version != 1 {
		t.Fatalf("node_exists %+v", r)
	}
	up := update(n, nil)
	n2 := e.mustApply(up)
	if n2.Version != 2 || n2.Seq != 2 {
		t.Fatalf("updated %+v", n2)
	}
	if r := e.one(up); !r.Replayed {
		t.Fatal("update replay")
	}
	stale := update(n, nil) // expected version 1
	if r := e.one(stale); r.Status != Conflict || r.Error != "version_conflict" || r.Current.Version != 2 {
		t.Fatalf("stale %+v", r)
	}
	// Chained ops in one batch, and a failing op does not abort the others.
	a := update(n2, nil)
	b := update(n2, func(o *NodeOp) { o.ExpectedVersion = 3; o.OpID = opID() })
	bad := NodeOp{OpID: opID(), Kind: OpUpdate, NodeID: id(), ExpectedVersion: 1, NameTag: tag(), Meta: meta(1)}
	res := e.ops(a, bad, b)
	if res[0].Status != Applied || res[1].Error != "not_found" || res[2].Status != Applied || res[2].Node.Version != 4 {
		t.Fatalf("batch %+v", res)
	}
	// Meta checks.
	big := createOp(id(), "", false, "")
	big.Meta = make([]byte, vaultcrypto.MaxMetaBytes+1)
	big.Meta[0], big.Meta[4] = 1, 1
	if r := e.one(big); r.Error != "meta_too_large" {
		t.Fatalf("meta size %+v", r)
	}
	zero := createOp(id(), "", false, "")
	zero.Meta = meta(0)
	if r := e.one(zero); r.Error != "bad_request" {
		t.Fatal("gen 0 accepted")
	}
	f := createOp(id(), "", true, id())
	if r := e.one(f); r.Error != "bad_request" {
		t.Fatal("folder with content accepted")
	}
}

func TestConcurrentCAS(t *testing.T) {
	e := newEnv(t, nil)
	n := e.mustApply(createOp(id(), "", false, ""))
	var wg sync.WaitGroup
	var mu sync.Mutex
	applied := 0
	for i := 0; i < 16; i++ {
		wg.Add(1)
		go func() {
			defer wg.Done()
			res, _, err := e.s.ApplyNodeOps(ctx, acc, dev, []NodeOp{update(n, func(o *NodeOp) { o.NameTag = tag() })})
			if err != nil {
				t.Error(err)
				return
			}
			if res[0].Status == Applied {
				mu.Lock()
				applied++
				mu.Unlock()
			} else if res[0].Error != "version_conflict" {
				t.Errorf("unexpected %+v", res[0])
			}
		}()
	}
	wg.Wait()
	if applied != 1 || e.node(n.NodeID).Version != 2 {
		t.Fatalf("%d applied", applied)
	}
	// Concurrent creates of the same name in one folder: exactly one.
	name := tag()
	applied = 0
	for i := 0; i < 16; i++ {
		wg.Add(1)
		go func() {
			defer wg.Done()
			op := createOp(id(), "", false, "")
			op.NameTag = name
			res, _, err := e.s.ApplyNodeOps(ctx, acc, dev, []NodeOp{op})
			if err != nil {
				t.Error(err)
				return
			}
			if res[0].Status == Applied {
				mu.Lock()
				applied++
				mu.Unlock()
			} else if res[0].Error != "name_taken" || res[0].ExistingNodeID == "" {
				t.Errorf("unexpected %+v", res[0])
			}
		}()
	}
	wg.Wait()
	if applied != 1 {
		t.Fatalf("%d creates of one name applied", applied)
	}
}

func TestNamesMovesCyclesDepth(t *testing.T) {
	e := newEnv(t, func(l *Limits) { l.MaxDepth = 5 })
	a := createOp(id(), "", true, "")
	b := createOp(id(), "", true, "")
	e.mustApply(a)
	nb := e.mustApply(b)
	x := createOp(id(), a.NodeID, false, "")
	nx := e.mustApply(x)
	y := createOp(id(), b.NodeID, false, "")
	y.NameTag = x.NameTag // same tag in another folder: fine
	ny := e.mustApply(y)
	// Moving y next to x collides.
	if r := e.one(update(ny, func(o *NodeOp) { o.ParentID = a.NodeID })); r.Error != "name_taken" || r.ExistingNodeID != x.NodeID {
		t.Fatalf("move collision %+v", r)
	}
	// Renaming x to y's tag in a: fine (y is in b).
	nx = e.mustApply(update(nx, func(o *NodeOp) { o.NameTag = y.NameTag }))
	// Parent checks.
	if r := e.one(createOp(id(), nx.NodeID, false, "")); r.Error != "parent_not_folder" {
		t.Fatalf("file parent %+v", r)
	}
	if r := e.one(createOp(id(), id(), false, "")); r.Error != "parent_not_found" {
		t.Fatalf("missing parent %+v", r)
	}
	// Cycle: move b into its own child.
	c := createOp(id(), b.NodeID, true, "")
	nc := e.mustApply(c)
	if r := e.one(update(nb, func(o *NodeOp) { o.ParentID = c.NodeID })); r.Error != "cycle" {
		t.Fatalf("cycle %+v", r)
	}
	if r := e.one(update(nb, func(o *NodeOp) { o.ParentID = b.NodeID })); r.Error != "cycle" {
		t.Fatalf("self parent %+v", r)
	}
	// Depth: b(1)/c(2)/d(3)/f(4)/g(5) ok; one more too deep.
	d := e.mustApply(createOp(id(), nc.NodeID, true, ""))
	f := e.mustApply(createOp(id(), d.NodeID, true, ""))
	g := e.mustApply(createOp(id(), f.NodeID, true, ""))
	if r := e.one(createOp(id(), g.NodeID, false, "")); r.Error != "too_deep" {
		t.Fatalf("depth %+v", r)
	}
	// Moving c (height 3) under a (depth 1): 1 + 1 + 3 = 5 ok; under a/z (depth 2) too deep.
	z := e.mustApply(createOp(id(), a.NodeID, true, ""))
	if r := e.one(update(nc, func(o *NodeOp) { o.ParentID = z.NodeID })); r.Error != "too_deep" {
		t.Fatalf("deep move %+v", r)
	}
	e.mustApply(update(nc, func(o *NodeOp) { o.ParentID = a.NodeID }))
}

func TestTrashRestorePurge(t *testing.T) {
	e := newEnv(t, nil)
	folder := createOp(id(), "", true, "")
	nf := e.mustApply(folder)
	blob := newBlob(1000)
	e.upload(blob, AreaVault)
	file := createOp(id(), folder.NodeID, false, blob.id)
	nfile := e.mustApply(file)
	sub := e.mustApply(createOp(id(), folder.NodeID, true, ""))
	inner := e.mustApply(createOp(id(), sub.NodeID, false, ""))
	if e.used() != int64(blob.cipher()) {
		t.Fatal("used before trash")
	}
	// Trash the folder: only it becomes a trash root; its subtree is in the trash with it.
	nf = e.mustApply(update(nf, func(o *NodeOp) { o.Trashed = true }))
	if nf.TrashedMs == 0 || nf.PurgeAtMs != nf.TrashedMs+e.s.lim.TrashRetention.Milliseconds() {
		t.Fatalf("trash root %+v", nf)
	}
	if r := e.one(update(nfile, nil)); r.Error != "in_trash" {
		t.Fatalf("write below trash root %+v", r)
	}
	if r := e.one(createOp(id(), sub.NodeID, false, "")); r.Error != "parent_trashed" {
		t.Fatalf("create in trash %+v", r)
	}
	if u, _ := e.s.Usage(ctx, acc); u.TrashBytes != blob.cipher() || u.VaultBytes != 0 {
		t.Fatalf("usage in trash %+v", u)
	}
	// The trashed folder's name is free: another folder takes it; restore then collides.
	other := createOp(id(), "", true, "")
	other.NameTag = folder.NameTag
	e.mustApply(other)
	if r := e.one(update(nf, func(o *NodeOp) { o.Trashed = false })); r.Error != "name_taken" {
		t.Fatalf("restore collision %+v", r)
	}
	nf = e.mustApply(update(nf, func(o *NodeOp) { o.Trashed = false; o.NameTag = tag() }))
	if e.node(nfile.NodeID).inTrash {
		t.Fatal("restored subtree still in trash")
	}
	e.mustApply(update(e.node(inner.NodeID), nil))
	// Purge needs a trash root.
	if r := e.one(NodeOp{OpID: opID(), Kind: OpPurge, NodeID: nf.NodeID, ExpectedVersion: nf.Version}); r.Error != "not_trashed" {
		t.Fatalf("purge live %+v", r)
	}
	// Nested trash root: trash the file first, then the folder; restore the folder keeps the file trashed.
	nfile = e.mustApply(update(e.node(nfile.NodeID), func(o *NodeOp) { o.Trashed = true }))
	nf = e.mustApply(update(nf, func(o *NodeOp) { o.Trashed = true }))
	nf = e.mustApply(update(nf, func(o *NodeOp) { o.Trashed = false }))
	if !e.node(nfile.NodeID).inTrash || e.node(inner.NodeID).inTrash {
		t.Fatal("nested trash root not kept")
	}
	nf = e.mustApply(update(nf, func(o *NodeOp) { o.Trashed = true }))
	purge := NodeOp{OpID: opID(), Kind: OpPurge, NodeID: nf.NodeID, ExpectedVersion: nf.Version}
	r := e.one(purge)
	if r.Status != Applied || r.PurgedNodes != 4 || !r.Node.Deleted {
		t.Fatalf("purge %+v", r)
	}
	if r := e.one(purge); !r.Replayed {
		t.Fatal("purge replay")
	}
	for _, id := range []string{nf.NodeID, nfile.NodeID, sub.NodeID, inner.NodeID} {
		if n := e.node(id); !n.Deleted || n.Seq == 0 {
			t.Fatalf("not a tombstone: %+v", n)
		}
	}
	if e.used() != 0 || e.content(blob.id).Refs != 0 {
		t.Fatal("purged contents still referenced")
	}
	// Empty trash and the 30-day purge.
	t1 := e.mustApply(createOp(id(), "", false, ""))
	e.mustApply(update(t1, func(o *NodeOp) { o.Trashed = true }))
	t2 := e.mustApply(createOp(id(), "", false, ""))
	e.mustApply(update(t2, func(o *NodeOp) { o.Trashed = true }))
	e.clock.advance(31 * 24 * time.Hour)
	t3 := e.mustApply(createOp(id(), "", false, ""))
	e.mustApply(update(t3, func(o *NodeOp) { o.Trashed = true }))
	if _, n, err := e.s.PurgeOldTrash(ctx); err != nil || n != 2 {
		t.Fatalf("30-day purge %d %v", n, err)
	}
	if roots, _, _, err := e.s.EmptyTrash(ctx, acc, dev); err != nil || roots != 1 {
		t.Fatalf("empty trash %d %v", roots, err)
	}
}

func TestVersionsKeepExpireRestore(t *testing.T) {
	e := newEnv(t, func(l *Limits) { l.MaxVersions = 3 })
	var blobs []*blob
	for i := 0; i < 6; i++ {
		b := newBlob(100 + uint64(i))
		e.upload(b, AreaVault)
		blobs = append(blobs, b)
	}
	n := e.mustApply(createOp(id(), "", false, blobs[0].id))
	for i := 1; i < 6; i++ {
		n = e.mustApply(update(n, func(o *NodeOp) { o.ContentID = blobs[i].id }))
	}
	vs, err := e.s.Versions(ctx, acc, n.NodeID)
	if err != nil || len(vs) != 3 || vs[0].Version != 5 || vs[0].ContentID != blobs[4].id || n.Versions != 3 {
		t.Fatalf("versions %+v %v", vs, err)
	}
	// Oldest dropped: blobs 0..1 unreferenced now.
	if e.content(blobs[0].id).Refs != 0 || e.content(blobs[1].id).Refs != 0 || e.content(blobs[2].id).Refs != 1 {
		t.Fatal("refs after version drop")
	}
	if u, _ := e.s.Usage(ctx, acc); u.VersionsBytes != blobs[2].cipher()+blobs[3].cipher()+blobs[4].cipher() {
		t.Fatalf("versions bytes %+v", u)
	}
	// Restore = an update with the old content.
	n = e.mustApply(update(n, func(o *NodeOp) { o.ContentID = vs[1].ContentID }))
	if n.ContentID != blobs[3].id {
		t.Fatal("restore")
	}
	// Expiry after 30 days.
	e.clock.advance(31 * 24 * time.Hour)
	if k, err := e.s.ExpireVersions(ctx); err != nil || k != 3 {
		t.Fatalf("expired %d %v", k, err)
	}
	if vs, _ := e.s.Versions(ctx, acc, n.NodeID); len(vs) != 0 {
		t.Fatal("versions left")
	}
}

func TestFeedPagingAndCompaction(t *testing.T) {
	e := newEnv(t, nil)
	var ids []string
	for i := 0; i < 5; i++ {
		n := e.mustApply(createOp(id(), "", false, ""))
		ids = append(ids, n.NodeID)
	}
	nodes, pg, err := e.s.VaultChanges(ctx, acc, 0, 0, 2)
	if err != nil || len(nodes) != 2 || !pg.More || pg.NextSince != 2 || pg.Head != 5 {
		t.Fatalf("page 1 %+v %v", pg, err)
	}
	nodes, pg, _ = e.s.VaultChanges(ctx, acc, 4, 0, 10)
	if len(nodes) != 1 || pg.More || pg.NextSince != 5 {
		t.Fatalf("last page %+v", pg)
	}
	// Purge two (tombstones seq 8, 9 after the trash updates 6, 7), compact after 121 days.
	for _, x := range ids[:2] {
		n := e.mustApply(update(e.node(x), func(o *NodeOp) { o.Trashed = true }))
		e.mustApply(NodeOp{OpID: opID(), Kind: OpPurge, NodeID: x, ExpectedVersion: n.Version})
	}
	e.clock.advance(121 * 24 * time.Hour)
	if k, err := e.s.CompactTombstones(ctx); err != nil || k != 2 {
		t.Fatalf("compacted %d %v", k, err)
	}
	if _, _, err := e.s.VaultChanges(ctx, acc, 3, 0, 10); err != ErrResync {
		t.Fatalf("since below purged: %v", err)
	}
	nodes, pg, err = e.s.VaultChanges(ctx, acc, 0, 0, 2)
	if err != nil || pg.Purged != 9 {
		t.Fatalf("full read page 1 %+v %v", pg, err)
	}
	if _, _, err := e.s.VaultChanges(ctx, acc, pg.NextSince, pg.Purged, 2); err != nil {
		t.Fatalf("continuation: %v", err)
	}
}

func TestStashLifecycle(t *testing.T) {
	e := newEnv(t, func(l *Limits) { l.MaxStashItems = 3 })
	text := &StashCreate{OpID: opID(), ItemID: id(), Meta: meta(1)}
	it, head, err := e.s.CreateStashItem(ctx, acc, dev, text)
	if err != nil || it.Version != 1 || head != 1 || it.ExpiresMs != it.CreatedMs+86400_000 {
		t.Fatalf("text item %+v %v", it, err)
	}
	if again, _, err := e.s.CreateStashItem(ctx, acc, dev, text); err != nil || again.Seq != 1 {
		t.Fatalf("replay %v", err)
	}
	dup := *text
	dup.OpID = opID()
	if _, _, err := e.s.CreateStashItem(ctx, acc, dev, &dup); CodeOf(err) != "item_exists" {
		t.Fatalf("dup %v", err)
	}
	// A file item: content area stash.
	b := newBlob(5000)
	e.create(b, AreaStash)
	e.putAll(b)
	file := &StashCreate{OpID: opID(), ItemID: id(), Meta: meta(1), ContentID: b.id}
	res, err := e.s.Commit(ctx, acc, dev, b.id, b.manifest(), nil, file)
	if err != nil || res.StashError != "" || res.StashItem.ContentID != b.id || res.StashSeq != 2 {
		t.Fatalf("commit with item %+v %v", res, err)
	}
	if !exists(e.s.finalPath(AreaStash, b.id)) {
		t.Fatal("stash content not in /stash")
	}
	// A vault node cannot reference a stash content.
	if r := e.one(createOp(id(), "", false, b.id)); r.Error != "content_wrong_area" {
		t.Fatalf("wrong area %+v", r)
	}
	// Thumbnail PATCH with CAS.
	th := newBlob(200)
	e.upload(th, AreaStash)
	if _, _, err := e.s.UpdateStashItem(ctx, acc, file.ItemID, opID(), 7, meta(1), th.id); CodeOf(err) != "version_conflict" {
		t.Fatalf("patch cas %v", err)
	}
	it, _, err = e.s.UpdateStashItem(ctx, acc, file.ItemID, opID(), 1, meta(1), th.id)
	if err != nil || it.Version != 2 || it.ThumbID != th.id {
		t.Fatalf("patch %+v %v", it, err)
	}
	// Lifetime: 1 hour; the text item is 2 hours old → expires, its file goes at once.
	e.clock.advance(2 * time.Hour)
	b2 := newBlob(10)
	e.create(b2, AreaStash)
	e.putAll(b2)
	young := &StashCreate{OpID: opID(), ItemID: id(), Meta: meta(1), ContentID: b2.id}
	if _, err := e.s.Commit(ctx, acc, dev, b2.id, b2.manifest(), nil, young); err != nil {
		t.Fatal(err)
	}
	if _, _, err := e.s.CreateStashItem(ctx, acc, dev, &StashCreate{OpID: opID(), ItemID: id(), Meta: meta(1)}); CodeOf(err) != "stash_full" {
		t.Fatalf("item limit %v", err)
	}
	if _, _, err := e.s.PutStashSettings(ctx, acc, 30); CodeOf(err) != "bad_request" {
		t.Fatal("ttl below minimum accepted")
	}
	st, _, err := e.s.PutStashSettings(ctx, acc, 3600)
	if err != nil || st.TTLSeconds != 3600 {
		t.Fatal(err)
	}
	moved, n, err := e.s.ExpireStash(ctx, nil)
	if err != nil || n != 2 || len(moved) != 1 || moved[0].StashTTL != 3600 {
		t.Fatalf("expiry %d %+v %v", n, moved, err)
	}
	if exists(e.s.finalPath(AreaStash, b.id)) || exists(e.s.finalPath(AreaStash, th.id)) || e.content(b.id) != nil {
		t.Fatal("expired item's files kept")
	}
	if !exists(e.s.finalPath(AreaStash, b2.id)) {
		t.Fatal("young item's file deleted")
	}
	items, pg, err := e.s.StashChanges(ctx, acc, 0, 0, 100)
	if err != nil || pg.TTLSeconds != 3600 || len(items) != 3 {
		t.Fatalf("feed %+v %v", pg, err)
	}
	live := 0
	for _, it := range items {
		if !it.Deleted {
			live++
			if it.ExpiresMs != it.CreatedMs+3600_000 {
				t.Fatal("expires_at uses the current lifetime")
			}
		}
	}
	if live != 1 {
		t.Fatalf("%d live", live)
	}
	// Delete is idempotent; clear removes the rest.
	if _, _, changed, err := e.s.DeleteStashItem(ctx, acc, text.ItemID); err != nil || changed {
		t.Fatal("delete of a tombstone")
	}
	if n, _, err := e.s.ClearStash(ctx, acc); err != nil || n != 1 || exists(e.s.finalPath(AreaStash, b2.id)) {
		t.Fatalf("clear %d %v", n, err)
	}
	if e.used() != 0 {
		t.Fatalf("used %d after the stash emptied", e.used())
	}
}

func TestStashToVaultAndRelocation(t *testing.T) {
	e := newEnv(t, nil)
	b := newBlob(vaultcrypto.ChunkSize + 3000)
	e.create(b, AreaStash)
	e.putAll(b)
	item := &StashCreate{OpID: opID(), ItemID: id(), Meta: meta(1), ContentID: b.id}
	if _, err := e.s.Commit(ctx, acc, dev, b.id, b.manifest(), nil, item); err != nil {
		t.Fatal(err)
	}
	used := e.used()
	bad := createOp(id(), "", false, id())
	if r, _, _, err := e.s.StashToVault(ctx, acc, dev, item.ItemID, &bad); err != nil || r.Error != "bad_request" {
		t.Fatalf("other content %+v %v", r, err)
	}
	op := createOp(id(), "", false, b.id)
	r, vh, sh, err := e.s.StashToVault(ctx, acc, dev, item.ItemID, &op)
	if err != nil || r.Status != Applied || r.Node.ContentID != b.id || vh != 1 || sh != 2 {
		t.Fatalf("to-vault %+v %v", r, err)
	}
	if again, _, _, err := e.s.StashToVault(ctx, acc, dev, item.ItemID, &op); err != nil || !again.Replayed {
		t.Fatalf("to-vault replay %+v %v", again, err)
	}
	c := e.content(b.id)
	if c.Area != AreaVault || c.FileArea != AreaStash || c.Refs != 1 || e.used() != used {
		t.Fatalf("content after move %+v used %d/%d", c, e.used(), used)
	}
	// Readable before, during (after each crash point) and after the relocation.
	want := b.bytes()
	if !bytes.Equal(e.readAll(b), want) {
		t.Fatal("read before relocation")
	}
	for _, p := range []string{"reloc.copy", "reloc.rename", "reloc.tx", "reloc.unlink"} {
		e.fail.set(p, errCrash)
		if _, err := e.s.Relocate(ctx); err != errCrash {
			t.Fatalf("%s: %v", p, err)
		}
		if !bytes.Equal(e.readAll(b), want) {
			t.Fatalf("read after crash at %s", p)
		}
		e.reopen()
		if !bytes.Equal(e.readAll(b), want) {
			t.Fatalf("read after restart at %s", p)
		}
		if p == "reloc.unlink" {
			break // the row was switched: nothing left to relocate but the stash file
		}
	}
	if n, err := e.s.Relocate(ctx); err != nil || n != 0 && n != 1 {
		t.Fatalf("relocate %d %v", n, err)
	}
	c = e.content(b.id)
	if c.FileArea != AreaVault || !exists(e.s.finalPath(AreaVault, b.id)) {
		t.Fatalf("not relocated %+v", c)
	}
	// The stash copy left by the crash before unlink is an orphan the reconcile reports.
	if exists(e.s.finalPath(AreaStash, b.id)) {
		if rep, _ := e.s.Reconcile(ctx, true); rep.Orphans != 1 || exists(e.s.finalPath(AreaStash, b.id)) {
			t.Fatalf("stash leftover %+v", rep)
		}
	}
	if !bytes.Equal(e.readAll(b), want) {
		t.Fatal("read after relocation")
	}
	// A clean relocation removes the stash file itself.
	b2 := newBlob(100)
	e.create(b2, AreaStash)
	e.putAll(b2)
	item2 := &StashCreate{OpID: opID(), ItemID: id(), Meta: meta(1), ContentID: b2.id}
	e.s.Commit(ctx, acc, dev, b2.id, b2.manifest(), nil, item2)
	op2 := createOp(id(), "", false, b2.id)
	e.s.StashToVault(ctx, acc, dev, item2.ItemID, &op2)
	if n, err := e.s.Relocate(ctx); err != nil || n != 1 || exists(e.s.finalPath(AreaStash, b2.id)) || !exists(e.s.finalPath(AreaVault, b2.id)) {
		t.Fatalf("clean relocation %d %v", n, err)
	}
	// A corrupted source is not copied: the content is marked damaged.
	b3 := newBlob(100)
	e.create(b3, AreaStash)
	e.putAll(b3)
	item3 := &StashCreate{OpID: opID(), ItemID: id(), Meta: meta(1), ContentID: b3.id}
	e.s.Commit(ctx, acc, dev, b3.id, b3.manifest(), nil, item3)
	op3 := createOp(id(), "", false, b3.id)
	e.s.StashToVault(ctx, acc, dev, item3.ItemID, &op3)
	f, _ := os.OpenFile(e.s.finalPath(AreaStash, b3.id), os.O_RDWR, 0)
	f.WriteAt([]byte{0xff, 0xff}, 5)
	f.Close()
	e.s.Relocate(ctx)
	if e.content(b3.id).State != StateDamaged || exists(e.s.finalPath(AreaVault, b3.id)) {
		t.Fatal("corrupted relocation not flagged")
	}
}

func TestAccountDeletionCleanup(t *testing.T) {
	e := newEnv(t, nil)
	b := newBlob(100)
	e.upload(b, AreaVault)
	e.mustApply(createOp(id(), "", false, b.id))
	s := newBlob(100)
	e.create(s, AreaStash)
	e.putAll(s)
	e.s.Commit(ctx, acc, dev, s.id, s.manifest(), nil, &StashCreate{OpID: opID(), ItemID: id(), Meta: meta(1), ContentID: s.id})
	open := newBlob(100)
	e.create(open, AreaVault)
	if err := e.s.MarkAccountDeleting(ctx, acc); err != nil {
		t.Fatal(err)
	}
	if _, _, err := e.s.ApplyNodeOps(ctx, acc, dev, []NodeOp{createOp(id(), "", false, "")}); err == nil {
		t.Fatal("writes to a deleting account")
	}
	if n, err := e.s.CleanupAccounts(ctx, nil); err != nil || n != 1 {
		t.Fatalf("cleanup %d %v", n, err)
	}
	for _, p := range []string{e.s.finalPath(AreaVault, b.id), e.s.finalPath(AreaStash, s.id), e.s.partPath(AreaVault, open.id)} {
		if exists(p) {
			t.Fatalf("%s left", p)
		}
	}
	if ids, _ := e.s.AccountIDs(ctx); len(ids) != 0 {
		t.Fatal("account row left")
	}
	// Accounts missing from sync.db are cleaned up too.
	e.mustApply(createOp(id(), "", false, ""))
	if n, err := e.s.CleanupAccounts(ctx, func(_ context.Context, a string) (bool, error) { return a != acc, nil }); err != nil || n != 1 {
		t.Fatalf("cleanup of a vanished account %d %v", n, err)
	}
}
