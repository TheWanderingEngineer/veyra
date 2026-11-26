package integration

import (
	"fmt"
	"testing"
	"time"

	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/internal/server"
	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/syncclient"
	pb "github.com/TheWanderingEngineer/veyra/server/veyra-sync/syncpb"
)

// Full reads of a collection bigger than one page after compaction (SYNC_PROTOCOL §6, §12.4): the
// later pages carry purged=<purged_seq of page 1> and must not get 410 unless something was compacted
// in between; incremental cursors below the purge horizon still get 410.
func TestFullReadAcrossPagesAfterCompaction(t *testing.T) {
	h := newHarness(t, func(c *server.Config) { c.DefaultPage = 2 })
	cx := ctx(t)
	a, _ := h.firstDevice("A")
	b := h.pair(a, "B")
	const coll = "settings"
	ra := syncclient.NewSettingsReplica(a)
	for i := 1; i <= 10; i++ {
		ra.Set(fmt.Sprintf("k%d", i), fmt.Sprint(i))
	}
	if err := ra.Sync(cx); err != nil {
		t.Fatal(err)
	}
	for i := 1; i <= 3; i++ {
		ra.Delete(fmt.Sprintf("k%d", i))
	}
	if err := ra.Sync(cx); err != nil {
		t.Fatal(err)
	}
	h.clock.Advance(121 * 24 * time.Hour)
	if st, err := h.st.Compact(cx, h.cfg.TombstoneRetention, h.cfg.OpRetention); err != nil || st.Tombstones != 3 {
		t.Fatalf("compact: %+v %v", st, err)
	}
	a.ForgetToken()
	b.ForgetToken()

	// Page 1 of a full read: two of the seven remaining records (seq ≤ 10), purged_seq 13 (the removed
	// tombstones), head 13.
	p1, err := b.ChangesPage(cx, coll, 0, 0, 2)
	if err != nil || len(p1.Records) != 2 || !p1.More || p1.PurgedSeq != 13 || p1.Seq != 13 || p1.NextSince >= 13 {
		t.Fatalf("page 1: %v %v", p1, err)
	}
	// Without the continuation parameter a cursor below purged_seq is still 410 (incremental read).
	if _, err := b.Changes(cx, coll, p1.NextSince, 2); !syncclient.IsCode(err, "resync_required") {
		t.Fatalf("incremental below purged_seq: %v", err)
	}
	// A wrong purged value is 410 too.
	if _, err := b.ChangesPage(cx, coll, p1.NextSince, 12, 2); !syncclient.IsCode(err, "resync_required") {
		t.Fatalf("wrong purged: %v", err)
	}
	// With purged=13 the full read completes; the last page's cursor jumps to the head (13), above the
	// last remaining record (10), so later incremental reads do not get 410.
	got := len(p1.Records)
	since := p1.NextSince
	for {
		p, err := b.ChangesPage(cx, coll, since, p1.PurgedSeq, 2)
		if err != nil {
			t.Fatalf("page after %d: %v", since, err)
		}
		got += len(p.Records)
		since = p.NextSince
		if !p.More {
			break
		}
	}
	if got != 7 || since != 13 {
		t.Fatalf("full read: %d records, cursor %d", got, since)
	}
	if p, err := b.Changes(cx, coll, since, 0); err != nil || len(p.Records) != 0 {
		t.Fatalf("incremental after the full read: %v %v", p, err)
	}

	// Compaction between two pages of a full read: the next page is 410 and the read restarts.
	p1, err = b.ChangesPage(cx, coll, 0, 0, 2)
	if err != nil {
		t.Fatal(err)
	}
	ra.Set("k11", "11")
	if err := ra.Sync(cx); err != nil {
		t.Fatal(err)
	}
	ra.Delete("k11")
	if err := ra.Sync(cx); err != nil {
		t.Fatal(err)
	}
	h.clock.Advance(121 * 24 * time.Hour)
	if st, err := h.st.Compact(cx, h.cfg.TombstoneRetention, h.cfg.OpRetention); err != nil || st.Tombstones != 1 {
		t.Fatalf("second compact: %+v %v", st, err)
	}
	a.ForgetToken()
	b.ForgetToken()
	if _, err := b.ChangesPage(cx, coll, p1.NextSince, p1.PurgedSeq, 2); !syncclient.IsCode(err, "resync_required") {
		t.Fatalf("page after a compaction during the read: %v", err)
	}
	n := 0
	next, err := b.FullRead(cx, coll, 2, func(p *pb.ChangesResponse) error { n += len(p.Records); return nil })
	if err != nil || n != 7 || next != 15 {
		t.Fatalf("restarted full read: %d records, cursor %d, %v", n, next, err)
	}

	// The reference replica (server default page 2) completes its first sync; before the fix it
	// looped on 410 forever.
	rb := syncclient.NewSettingsReplica(b)
	if err := rb.Sync(cx); err != nil {
		t.Fatal(err)
	}
	snap := rb.Snapshot()
	if len(snap) != 7 || snap["k4"] != "4" || snap["k10"] != "10" || snap["k1"] != "" {
		t.Fatalf("replica after full read: %v", snap)
	}
	if err := rb.Sync(cx); err != nil {
		t.Fatal(err)
	}
}
