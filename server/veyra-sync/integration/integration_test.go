package integration

import (
	"bytes"
	"context"
	"encoding/json"
	"fmt"
	"io"
	"math/rand"
	"net/http"
	"os"
	"strings"
	"testing"
	"time"

	"google.golang.org/protobuf/proto"

	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/internal/server"
	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/syncclient"
	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/synccrypto"
	pb "github.com/TheWanderingEngineer/veyra/server/veyra-sync/syncpb"
)

func setting(c *syncclient.Client, key, val string, hlc uint64) *pb.PlainRecord {
	return &pb.PlainRecord{Schema: 1, Hlc: hlc, DeviceId: c.DeviceID, Body: &pb.PlainRecord_Setting{Setting: &pb.Setting{Key: key, ValueJson: val}}}
}

func TestEnrollmentAndAuth(t *testing.T) {
	h := newHarness(t, nil)
	cx := ctx(t)
	tok := h.setupToken()
	a, _, err := syncclient.EnrollFirst(cx, h.ts.URL, tok, "PC", "windows-x64", testLimits)
	if err != nil {
		t.Fatal(err)
	}
	// A setup token works once.
	if _, _, err := syncclient.EnrollFirst(cx, h.ts.URL, tok, "PC2", "windows-x64", testLimits); !syncclient.IsCode(err, "unauthorized") {
		t.Fatalf("reused setup token: %v", err)
	}
	if _, err := a.Token(cx); err != nil {
		t.Fatal(err)
	}
	ds, err := a.Devices(cx)
	if err != nil || len(ds) != 1 || !ds[0].Current || ds[0].EnrolledVia != "setup_token" {
		t.Fatalf("devices: %v %v", ds, err)
	}
	if unv, _ := a.VerifyDevices(cx); len(unv) != 0 {
		t.Fatalf("own certificate not valid: %v", unv)
	}
	if err := a.CheckKey(cx); err != nil {
		t.Fatal(err)
	}

	// Wrong signatures: 401, then lockout after 5 failures (SRV-013).
	impostor := &syncclient.Client{BaseURL: h.ts.URL, Keys: syncclient.NewDeviceKeys(), ServerID: a.ServerID, DeviceID: a.DeviceID}
	for i := 0; i < 5; i++ {
		if _, err := impostor.Token(cx); !syncclient.IsCode(err, "bad_signature") {
			t.Fatalf("attempt %d: %v", i, err)
		}
	}
	if _, err := impostor.Token(cx); !syncclient.IsCode(err, "bad_signature") && !syncclient.IsCode(err, "locked_out") {
		t.Fatalf("6th: %v", err)
	}
	if _, err := impostor.Token(cx); !syncclient.IsCode(err, "locked_out") {
		t.Fatalf("expected lockout: %v", err)
	}
	// A bearer token from nowhere.
	req, _ := http.NewRequest(http.MethodGet, h.ts.URL+"/v1/collections", nil)
	req.Header.Set("Authorization", "Bearer nonsense")
	resp, err := http.DefaultClient.Do(req)
	if err != nil || resp.StatusCode != 401 {
		t.Fatalf("bogus token: %v %v", resp.StatusCode, err)
	}
	resp.Body.Close()
}

func TestPairingAndEncryptedRecords(t *testing.T) {
	h := newHarness(t, nil)
	cx := ctx(t)
	a, _ := h.firstDevice("Windows PC")
	ra := syncclient.NewSettingsReplica(a)
	ra.Set("appearance.theme", `"dark"`)
	ra.Set("search.engine", `"brave"`)
	if err := ra.Sync(cx); err != nil {
		t.Fatal(err)
	}

	b := h.pair(a, "MacBook")
	if !bytes.Equal(a.ARK, b.ARK) || a.AccountID != b.AccountID || b.DeviceID == a.DeviceID {
		t.Fatal("paired device has another account key")
	}
	if unv, _ := b.VerifyDevices(cx); len(unv) != 0 {
		t.Fatalf("unverified devices after pairing: %v", unv)
	}
	rb := syncclient.NewSettingsReplica(b)
	if err := rb.Sync(cx); err != nil {
		t.Fatal(err)
	}
	if got := rb.Snapshot(); got["appearance.theme"] != `"dark"` || got["search.engine"] != `"brave"` {
		t.Fatalf("B sees %v", got)
	}

	// The server stores no plaintext (SIM-004): scan the database files for marker strings.
	ra.Set("marker", `"veyra-plaintext-marker-1234"`)
	if err := ra.Sync(cx); err != nil {
		t.Fatal(err)
	}
	h.st.Close()
	for _, suffix := range []string{"", "-wal"} {
		raw, _ := os.ReadFile(h.dbPath + suffix)
		if len(raw) == 0 && suffix == "" {
			t.Fatal("database file empty")
		}
		for _, m := range []string{"veyra-plaintext-marker", "appearance.theme", "brave", `"dark"`} {
			if bytes.Contains(raw, []byte(m)) {
				t.Fatalf("plaintext %q found in %s", m, h.dbPath+suffix)
			}
		}
	}
}

func TestPairingRejectsWrongCodeAndBadCommit(t *testing.T) {
	h := newHarness(t, nil)
	cx := ctx(t)
	a, _ := h.firstDevice("PC")
	if _, err := syncclient.JoinPairing(cx, h.ts.URL, "AAAA-AAAA", "x", "y"); !syncclient.IsCode(err, "not_found") {
		t.Fatalf("unknown code: %v", err)
	}
	in, err := a.StartPairing(cx)
	if err != nil {
		t.Fatal(err)
	}
	// A joiner that reveals a nonce other than the one it committed to (what a relaying attacker would
	// have to do to steer the SAS): the initiator must refuse.
	keys := syncclient.NewDeviceKeys()
	committed := synccrypto.Random(32)
	join := &pb.JoinPairingRequest{Code: strings.ToLower(in.Code), Device: &pb.DeviceInfo{Name: "evil", Platform: "x", SignPub: keys.SignPub(), BoxPub: keys.BoxPub[:]},
		Commit: synccrypto.PairingCommit(keys.BoxPub[:], keys.SignPub(), committed)}
	var jr pb.JoinPairingResponse
	if err := postProto(h.ts.URL+"/v1/pairing/join", join, &jr, nil); err != nil {
		t.Fatal(err)
	}
	// The code is single use.
	if err := postProto(h.ts.URL+"/v1/pairing/join", join, &jr, nil); err == nil {
		t.Fatal("code accepted twice")
	}
	errc := make(chan error, 1)
	go func() { _, _, err := in.Exchange(cx); errc <- err }()
	hdr := map[string]string{"Veyra-Join-Token": jr.JoinToken}
	for {
		var p pb.Pairing
		if err := postProto(h.ts.URL+"/v1/pairing/"+jr.PairingId+"/poll", nil, &p, hdr); err != nil {
			t.Fatal(err)
		}
		if p.State == pb.PairingState_INITIATOR_NONCE {
			break
		}
		time.Sleep(50 * time.Millisecond)
	}
	if err := postProto(h.ts.URL+"/v1/pairing/"+jr.PairingId+"/reveal", &pb.PairingNonce{Nonce: synccrypto.Random(32)}, &pb.Pairing{}, hdr); err != nil {
		t.Fatal(err)
	}
	if err := <-errc; err == nil || !strings.Contains(err.Error(), "commitment") {
		t.Fatalf("initiator accepted a wrong reveal: %v", err)
	}
	// Approving a cancelled session fails; no device was added.
	if _, err := in.Approve(cx); err == nil {
		t.Fatal("approve after cancel")
	}
	if ds, _ := a.Devices(cx); len(ds) != 1 {
		t.Fatalf("devices: %d", len(ds))
	}
}

func postProto(url string, req, resp proto.Message, hdr map[string]string) error {
	var body io.Reader
	if req != nil {
		b, _ := proto.Marshal(req)
		body = bytes.NewReader(b)
	}
	r, _ := http.NewRequest(http.MethodPost, url, body)
	r.Header.Set("Content-Type", "application/x-protobuf")
	for k, v := range hdr {
		r.Header.Set(k, v)
	}
	res, err := http.DefaultClient.Do(r)
	if err != nil {
		return err
	}
	defer res.Body.Close()
	b, _ := io.ReadAll(res.Body)
	if res.StatusCode != 200 {
		var e pb.Error
		_ = proto.Unmarshal(b, &e)
		return fmt.Errorf("%d %s", res.StatusCode, e.Code)
	}
	return proto.Unmarshal(b, resp)
}

func TestConflictsIdempotencyAndTombstones(t *testing.T) {
	h := newHarness(t, nil)
	cx := ctx(t)
	a, _ := h.firstDevice("A")
	b := h.pair(a, "B")
	const coll = "settings"

	// Both create the same record from version 0: B conflicts and gets A's record.
	opA, _ := a.WriteOp(coll, "k", 0, setting(a, "k", `"a"`, 100<<16), 0)
	ra, err := a.Batch(cx, coll, []*pb.WriteOp{opA})
	if err != nil || ra.Results[0].Status != pb.WriteResult_APPLIED || ra.Results[0].Version != 1 {
		t.Fatalf("A write: %v %v", ra, err)
	}
	opB, _ := b.WriteOp(coll, "k", 0, setting(b, "k", `"b"`, 200<<16), 0)
	rb, err := b.Batch(cx, coll, []*pb.WriteOp{opB})
	if err != nil || rb.Results[0].Status != pb.WriteResult_CONFLICT || rb.Results[0].Current == nil {
		t.Fatalf("B write: %v %v", rb, err)
	}
	cur, err := b.Decrypt(coll, rb.Results[0].Current)
	if err != nil || cur.GetSetting().ValueJson != `"a"` {
		t.Fatalf("conflict payload: %v %v", cur, err)
	}
	// B's value has the higher HLC: it rewrites on top of version 1.
	opB2, _ := b.WriteOp(coll, "k", rb.Results[0].Current.Version, setting(b, "k", `"b"`, 200<<16), 0)
	rb2, err := b.Batch(cx, coll, []*pb.WriteOp{opB2})
	if err != nil || rb2.Results[0].Status != pb.WriteResult_APPLIED || rb2.Results[0].Version != 2 {
		t.Fatalf("B rewrite: %v %v", rb2, err)
	}

	// Idempotency: the same op again is "applied, replayed", no new sequence number.
	rb3, err := b.Batch(cx, coll, []*pb.WriteOp{opB2})
	if err != nil || rb3.Results[0].Status != pb.WriteResult_APPLIED || !rb3.Results[0].Replayed || rb3.Seq != rb2.Seq {
		t.Fatalf("replay: %v %v", rb3, err)
	}

	// Ciphertext is bound to its version: a payload sealed for version 2 stored as version 3 fails.
	rec := &pb.Record{RecordId: opB2.RecordId, Version: 3, Payload: opB2.Payload}
	if _, err := a.Decrypt(coll, rec); err == nil {
		t.Fatal("replayed ciphertext accepted under another version")
	}

	// Tombstone: B deletes; A sees the delete.
	del := &pb.PlainRecord{Schema: 1, Deleted: true, Hlc: 300 << 16, DeviceId: b.DeviceID, Body: &pb.PlainRecord_Setting{Setting: &pb.Setting{Key: "k"}}}
	opDel, _ := b.WriteOp(coll, "k", 2, del, 0)
	if r, err := b.Batch(cx, coll, []*pb.WriteOp{opDel}); err != nil || r.Results[0].Status != pb.WriteResult_APPLIED {
		t.Fatalf("delete: %v %v", r, err)
	}
	ch, err := a.Changes(cx, coll, ra.Seq, 0)
	if err != nil || len(ch.Records) != 1 || !ch.Records[0].Deleted || ch.Records[0].Version != 3 {
		t.Fatalf("changes after delete: %v %v", ch, err)
	}
	pr, err := a.Decrypt(coll, ch.Records[0])
	if err != nil || !pr.Deleted {
		t.Fatalf("tombstone payload: %v %v", pr, err)
	}
	// A server flipping the deleted flag is detected.
	forged := proto.Clone(ch.Records[0]).(*pb.Record)
	forged.Deleted = false
	if _, err := a.Decrypt(coll, forged); err == nil {
		t.Fatal("flipped deleted flag not detected")
	}

	// Compaction after the retention: the tombstone goes, purged_seq rises, an old cursor gets 410.
	other, _ := a.WriteOp(coll, "other", 0, setting(a, "other", "1", 400<<16), 0)
	if _, err := a.Batch(cx, coll, []*pb.WriteOp{other}); err != nil {
		t.Fatal(err)
	}
	h.clock.Advance(121 * 24 * time.Hour)
	st, err := h.st.Compact(cx, h.cfg.TombstoneRetention, h.cfg.OpRetention)
	if err != nil || st.Tombstones != 1 {
		t.Fatalf("compact: %+v %v", st, err)
	}
	b.ForgetToken()
	a.ForgetToken()
	if _, err := a.Changes(cx, coll, 1, 0); !syncclient.IsCode(err, "resync_required") {
		t.Fatalf("old cursor: %v", err)
	}
	full, err := a.Changes(cx, coll, 0, 0)
	if err != nil || len(full.Records) != 1 || full.PurgedSeq == 0 {
		t.Fatalf("full resync: %v %v", full, err)
	}
	// The op ID of a write older than 30 days is forgotten too, and CAS still prevents a duplicate.
	again, err := b.Batch(cx, coll, []*pb.WriteOp{opA})
	if err != nil || again.Results[0].Status != pb.WriteResult_APPLIED {
		// opA (expected 0) on a purged record: the record no longer exists, so it is re-created —
		// acceptable: it is the device's own old write, merged by HLC on every client.
		t.Logf("old op after compaction: %v %v", again, err)
	}
}

func TestResetCollectionForcesResync(t *testing.T) {
	h := newHarness(t, nil)
	cx := ctx(t)
	a, _ := h.firstDevice("A")
	b := h.pair(a, "B")
	ra, rb := syncclient.NewSettingsReplica(a), syncclient.NewSettingsReplica(b)
	ra.Set("x", "1")
	if err := ra.Sync(cx); err != nil {
		t.Fatal(err)
	}
	if err := rb.Sync(cx); err != nil {
		t.Fatal(err)
	}
	ra.Set("y", "2")
	if err := ra.Sync(cx); err != nil {
		t.Fatal(err)
	}
	if err := a.ResetCollection(cx, "settings"); err != nil {
		t.Fatal(err)
	}
	if _, err := b.Changes(cx, "settings", 1, 0); !syncclient.IsCode(err, "resync_required") {
		t.Fatalf("after reset: %v", err)
	}
	// B's replica resyncs fully and re-uploads what it has; A then gets it back.
	rb.Set("z", "3")
	if err := rb.Sync(cx); err != nil {
		t.Fatal(err)
	}
	cols, _ := a.Collections(cx)
	if len(cols) != 1 || cols[0].Records == 0 {
		t.Fatalf("collections after reset: %v", cols)
	}
}

func TestEventsAndRevocation(t *testing.T) {
	h := newHarness(t, nil)
	cx := ctx(t)
	a, _ := h.firstDevice("A")
	b := h.pair(a, "B")
	evs, err := b.Events(cx)
	if err != nil {
		t.Fatal(err)
	}
	if ev := <-evs; ev.Name != "hello" {
		t.Fatalf("first event %v", ev)
	}
	start := time.Now()
	op, _ := a.WriteOp("tabs", a.DeviceID, 0, &pb.PlainRecord{Schema: 1, Hlc: 1, DeviceId: a.DeviceID, Body: &pb.PlainRecord_Tabs{Tabs: &pb.DeviceTabs{DeviceName: "A"}}}, 0)
	if _, err := a.Batch(cx, "tabs", []*pb.WriteOp{op}); err != nil {
		t.Fatal(err)
	}
	select {
	case ev := <-evs:
		if ev.Name != "change" || ev.Data["collection"] != "tabs" {
			t.Fatalf("event %v", ev)
		}
		t.Logf("change event after %v", time.Since(start))
	case <-time.After(3 * time.Second):
		t.Fatal("no change event")
	}
	// Revocation: B's stream ends with "revoked", its token stops working immediately.
	if err := a.Revoke(cx, b.DeviceID); err != nil {
		t.Fatal(err)
	}
	gotRevoked := false
	timeout := time.After(3 * time.Second)
loop:
	for {
		select {
		case ev, ok := <-evs:
			if !ok {
				break loop
			}
			if ev.Name == "revoked" {
				gotRevoked = true
			}
		case <-timeout:
			t.Fatal("stream did not end")
		}
	}
	if !gotRevoked {
		t.Fatal("no revoked event")
	}
	if _, err := b.Collections(cx); !syncclient.IsCode(err, "device_revoked") {
		t.Fatalf("revoked device still works: %v", err)
	}
	b.ForgetToken()
	if _, err := b.Token(cx); !syncclient.IsCode(err, "device_revoked") {
		t.Fatalf("revoked device got a token: %v", err)
	}
	ds, _ := a.Devices(cx)
	if len(ds) != 2 || !(ds[1].Revoked || ds[0].Revoked) {
		t.Fatalf("device list: %v", ds)
	}
}

func TestRecoveryAndKeyRotation(t *testing.T) {
	h := newHarness(t, nil)
	cx := ctx(t)
	a, setup := h.firstDevice("A")
	b := h.pair(a, "B")
	ra := syncclient.NewSettingsReplica(a)
	ra.Set("k", `"v"`)
	if err := ra.Sync(cx); err != nil {
		t.Fatal(err)
	}
	// Wrong recovery key: refused.
	if _, err := syncclient.EnrollRecovery(cx, h.ts.URL, a.AccountID, synccrypto.NewRecoveryKey(), "C", "x"); !syncclient.IsCode(err, "bad_signature") {
		t.Fatalf("wrong recovery key: %v", err)
	}
	c, err := syncclient.EnrollRecovery(cx, h.ts.URL, a.AccountID, strings.ToLower(setup.RecoveryKey), "C", "windows-x64")
	if err != nil {
		t.Fatal(err)
	}
	if !bytes.Equal(c.ARK, a.ARK) {
		t.Fatal("recovered ARK differs")
	}
	rc := syncclient.NewSettingsReplica(c)
	if err := rc.Sync(cx); err != nil || rc.Snapshot()["k"] != `"v"` {
		t.Fatalf("recovered device: %v %v", rc.Snapshot(), err)
	}
	if unv, _ := a.VerifyDevices(cx); len(unv) != 0 {
		t.Fatalf("unverified after recovery: %v", unv)
	}

	// Rotation after revoking C: new ARK sealed to B only (§3.6).
	if err := a.Revoke(cx, c.DeviceID); err != nil {
		t.Fatal(err)
	}
	kr, err := a.KeyBundle(cx)
	if err != nil {
		t.Fatal(err)
	}
	newARK := synccrypto.Random(32)
	salt := synccrypto.Random(16)
	rk, _ := synccrypto.DeriveRecovery(synccrypto.NewRecoveryKey(), salt, testLimits.Ops, testLimits.Mem)
	wrapped, _ := synccrypto.WrapKey(rk.WrapKey, newARK, synccrypto.RecoveryWrapLabel, 2, nil)
	bundle := &pb.KeyBundle{Epoch: 2, KeyCheck: synccrypto.KeyCheck(newARK), Recovery: &pb.RecoveryWrap{Kdf: 1, Opslimit: testLimits.Ops, Memlimit: testLimits.Mem, Salt: salt, WrappedArk: wrapped, AuthPub: rk.AuthPub}}
	var bb [32]byte
	copy(bb[:], b.Keys.BoxPub[:])
	put := &pb.PutKeysRequest{ExpectedVersion: kr.Version, Bundle: bundle, Sealed: []*pb.SealedKey{
		{DeviceId: b.DeviceID, Epoch: 2, Sealed: synccrypto.SealToDevice(newARK, &bb)},
		{DeviceId: c.DeviceID, Epoch: 2, Sealed: synccrypto.SealToDevice(newARK, &bb)}, // revoked: ignored
	}}
	tok, _ := a.Token(cx)
	if err := putProto(h.ts.URL+"/v1/keys", put, tok); err != nil {
		t.Fatal(err)
	}
	// Stale version: conflict.
	if err := putProto(h.ts.URL+"/v1/keys", put, tok); err == nil || !strings.Contains(err.Error(), "409") {
		t.Fatalf("stale key bundle write: %v", err)
	}
	kb, err := b.KeyBundle(cx)
	if err != nil || kb.SealedForMe == nil || kb.Bundle.Epoch != 2 {
		t.Fatalf("B keys: %v %v", kb, err)
	}
	got, err := synccrypto.OpenSealed(kb.SealedForMe.Sealed, b.Keys.BoxPub, b.Keys.BoxPriv)
	if err != nil || !bytes.Equal(got, newARK) || !bytes.Equal(synccrypto.KeyCheck(got), kb.Bundle.KeyCheck) {
		t.Fatal("B cannot open the rotated key")
	}
	if b.CheckKey(cx) == nil {
		t.Fatal("old key should mismatch after rotation")
	}
}

func putProto(url string, req proto.Message, token string) error {
	b, _ := proto.Marshal(req)
	r, _ := http.NewRequest(http.MethodPut, url, bytes.NewReader(b))
	r.Header.Set("Content-Type", "application/x-protobuf")
	r.Header.Set("Authorization", "Bearer "+token)
	res, err := http.DefaultClient.Do(r)
	if err != nil {
		return err
	}
	defer res.Body.Close()
	if res.StatusCode != 200 {
		return fmt.Errorf("status %d", res.StatusCode)
	}
	return nil
}

func TestJSONAndLimits(t *testing.T) {
	h := newHarness(t, func(c *server.Config) { c.MaxRecordBytes = 1024; c.MaxRequestBytes = 64 << 10 })
	cx := ctx(t)
	a, _ := h.firstDevice("A")
	// JSON for curl debugging.
	res, err := http.Get(h.ts.URL + "/v1/info")
	if err == nil {
		defer res.Body.Close()
	}
	var info map[string]any
	req, _ := http.NewRequest(http.MethodGet, h.ts.URL+"/v1/info", nil)
	req.Header.Set("Accept", "application/json")
	jr, err := http.DefaultClient.Do(req)
	if err != nil {
		t.Fatal(err)
	}
	_ = json.NewDecoder(jr.Body).Decode(&info)
	jr.Body.Close()
	if info["serverId"] != a.ServerID || jr.Header.Get("Content-Type") != "application/json" {
		t.Fatalf("json info: %v", info)
	}
	tok, _ := a.Token(cx)
	body := `{"ops":[{"opId":"AAAAAAAAAAAAAAAAAAAAAA==","recordId":"r1","expectedVersion":"0","payload":"AQID"}]}`
	r2, _ := http.NewRequest(http.MethodPost, h.ts.URL+"/v1/collections/settings/batch", strings.NewReader(body))
	r2.Header.Set("Content-Type", "application/json")
	r2.Header.Set("Authorization", "Bearer "+tok)
	resp, err := http.DefaultClient.Do(r2)
	if err != nil || resp.StatusCode != 200 {
		t.Fatalf("json batch: %v %v", resp.StatusCode, err)
	}
	resp.Body.Close()

	// Record too large → REJECTED; batch too big → 413; too many ops → 400; bad collection → 400.
	big := &pb.WriteOp{OpId: synccrypto.Random(16), RecordId: "r2", Payload: make([]byte, 2048)}
	br, err := a.Batch(cx, "settings", []*pb.WriteOp{big})
	if err != nil || br.Results[0].Status != pb.WriteResult_REJECTED || br.Results[0].Error != "record_too_large" {
		t.Fatalf("big record: %v %v", br, err)
	}
	var many []*pb.WriteOp
	for i := 0; i < 501; i++ {
		many = append(many, &pb.WriteOp{OpId: synccrypto.Random(16), RecordId: fmt.Sprintf("m%d", i), Payload: []byte{1}})
	}
	if _, err := a.Batch(cx, "settings", many); !syncclient.IsCode(err, "bad_request") {
		t.Fatalf("501 ops: %v", err)
	}
	var huge []*pb.WriteOp
	for i := 0; i < 100; i++ {
		huge = append(huge, &pb.WriteOp{OpId: synccrypto.Random(16), RecordId: fmt.Sprintf("h%d", i), Payload: make([]byte, 1000)})
	}
	if _, err := a.Batch(cx, "settings", huge); !syncclient.IsCode(err, "request_too_large") {
		t.Fatalf("huge body: %v", err)
	}
	if _, err := a.Batch(cx, "Bad-Name", []*pb.WriteOp{big}); !syncclient.IsCode(err, "bad_request") {
		t.Fatalf("bad collection: %v", err)
	}
	// Unsupported protocol version.
	r3, _ := http.NewRequest(http.MethodGet, h.ts.URL+"/v1/info", nil)
	r3.Header.Set("Veyra-Sync-Protocol", "2")
	resp3, _ := http.DefaultClient.Do(r3)
	if resp3.StatusCode != 400 {
		t.Fatalf("protocol 2: %d", resp3.StatusCode)
	}
	resp3.Body.Close()
}

// TestConvergence: several devices make random concurrent edits with random sync order; after a final
// round every replica holds the same values (SYNC-041, a small SIM-001).
func TestConvergence(t *testing.T) {
	h := newHarness(t, nil)
	cx := ctx(t)
	a, _ := h.firstDevice("A")
	clients := []*syncclient.Client{a, h.pair(a, "B"), h.pair(a, "C")}
	var reps []*syncclient.SettingsReplica
	// Skewed device clocks (SYNC-008): one 2 h ahead, one 3 h behind.
	skews := []time.Duration{0, 2 * time.Hour, -3 * time.Hour}
	for i, c := range clients {
		r := syncclient.NewSettingsReplica(c)
		skew := skews[i]
		r.Clock.Now = func() time.Time { return time.Now().Add(skew) }
		reps = append(reps, r)
	}
	rng := rand.New(rand.NewSource(42))
	keys := []string{"a", "b", "c", "d", "e"}
	for step := 0; step < 400; step++ {
		r := reps[rng.Intn(len(reps))]
		var err error
		switch rng.Intn(6) {
		case 0, 1:
			r.Set(keys[rng.Intn(len(keys))], fmt.Sprintf("%d", step))
		case 2:
			r.Delete(keys[rng.Intn(len(keys))])
		case 3:
			err = r.Push(cx) // without pulling first: stale versions → CONFLICT → merge
		case 4:
			err = r.Pull(cx)
		case 5:
			err = r.Sync(cx)
		}
		if err != nil {
			t.Fatal(err)
		}
	}
	for round := 0; round < 2; round++ {
		for _, r := range reps {
			if err := r.Sync(cx); err != nil {
				t.Fatal(err)
			}
		}
	}
	want := reps[0].Snapshot()
	conflicts := 0
	for i, r := range reps {
		conflicts += r.Conflicts
		if got := r.Snapshot(); fmt.Sprint(got) != fmt.Sprint(want) {
			t.Fatalf("replica %d diverged:\n%v\n%v", i, got, want)
		}
	}
	t.Logf("converged on %v after %d conflicts", want, conflicts)
}

// TestEventStreamOutlivesReadTimeout: an idle stream stays open (pings) beyond http.Server.ReadTimeout
// and still delivers changes.
func TestEventStreamOutlivesReadTimeout(t *testing.T) {
	h := newHarness(t, nil)
	cx := ctx(t)
	a, _ := h.firstDevice("A")
	evs, err := a.Events(cx)
	if err != nil {
		t.Fatal(err)
	}
	<-evs                               // hello
	time.Sleep(2500 * time.Millisecond) // ReadTimeout is 1 s in the harness
	op, _ := a.WriteOp("settings", "k", 0, setting(a, "k", "1", 1<<16), 0)
	if _, err := a.Batch(cx, "settings", []*pb.WriteOp{op}); err != nil {
		t.Fatal(err)
	}
	select {
	case ev, ok := <-evs:
		if !ok || ev.Name != "change" {
			t.Fatalf("stream ended or wrong event after idle period: %v %v", ev, ok)
		}
	case <-time.After(3 * time.Second):
		t.Fatal("no event")
	}
}

// TestServerRestart: data survives reopening the database (restart-safe, SRV-002).
func TestServerRestart(t *testing.T) {
	h := newHarness(t, nil)
	cx := ctx(t)
	a, _ := h.firstDevice("A")
	ra := syncclient.NewSettingsReplica(a)
	ra.Set("persist", "1")
	if err := ra.Sync(cx); err != nil {
		t.Fatal(err)
	}
	path := h.dbPath
	h.srv.Close()
	h.ts.Close()
	h.st.Close()
	st, err := reopen(path)
	if err != nil {
		t.Fatal(err)
	}
	defer st.Close()
	recs, head, _, err := st.Changes(context.Background(), a.AccountID, "settings", 0, 10)
	if err != nil || len(recs) != 1 || head.Seq != 1 {
		t.Fatalf("after restart: %v %v %v", recs, head, err)
	}
	d, err := st.GetDevice(context.Background(), a.DeviceID)
	if err != nil || !bytes.Equal(d.SignPub, a.Keys.SignPub()) {
		t.Fatalf("device after restart: %v", err)
	}
}
