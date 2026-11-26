package syncclient

import (
	"context"
	"errors"
	"fmt"
	"sort"
	"sync"
	"time"

	"google.golang.org/protobuf/proto"

	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/synccrypto"
	pb "github.com/TheWanderingEngineer/veyra/server/veyra-sync/syncpb"
)

// ---- HLC (SYNC_PROTOCOL §5) ----

// HLC is a hybrid logical clock: physical ms << 16 | counter.
type HLC struct {
	mu   sync.Mutex
	last uint64
	Now  func() time.Time
}

func (h *HLC) now() uint64 {
	if h.Now != nil {
		return uint64(h.Now().UnixMilli())
	}
	return uint64(time.Now().UnixMilli())
}

// Tick returns the HLC for a local event.
func (h *HLC) Tick() uint64 {
	h.mu.Lock()
	defer h.mu.Unlock()
	pt := h.now()
	lp, lc := h.last>>16, h.last&0xffff
	if pt > lp {
		h.last = pt << 16
	} else {
		h.last = lp<<16 | (lc + 1)
	}
	return h.last
}

// Observe merges a received HLC (values more than 24 h ahead are ignored for the clock).
func (h *HLC) Observe(r uint64) {
	h.mu.Lock()
	defer h.mu.Unlock()
	pt := h.now()
	rp := r >> 16
	if rp > pt+24*3600*1000 {
		return
	}
	lp, lc, rc := h.last>>16, h.last&0xffff, r&0xffff
	np := max(lp, rp, pt)
	var nc uint64
	switch {
	case np == lp && np == rp:
		nc = max(lc, rc) + 1
	case np == lp:
		nc = lc + 1
	case np == rp:
		nc = rc + 1
	}
	h.last = np<<16 | nc
}

// Newer reports whether (a, da) wins over (b, db): higher HLC, ties broken by device ID.
func Newer(a uint64, da string, b uint64, db string) bool {
	if a != b {
		return a > b
	}
	return da > db
}

// ---- record encryption ----

// Encrypt makes the payload for a write of a PlainRecord with the given new version.
func (c *Client) Encrypt(coll, recordID string, version uint64, rec *pb.PlainRecord) ([]byte, error) {
	body, err := proto.MarshalOptions{Deterministic: true}.Marshal(rec)
	if err != nil {
		return nil, err
	}
	enc, _ := synccrypto.CollectionKeys(c.rootKey(coll), coll, c.Epoch)
	return synccrypto.SealRecord(enc, c.Epoch, coll, recordID, version, body, synccrypto.ChooseCompression(body), nil)
}

// RecordID maps a natural ID to the collection's keyed-hash record ID.
func (c *Client) RecordID(coll, naturalID string) string {
	_, id := synccrypto.CollectionKeys(c.rootKey(coll), coll, c.Epoch)
	return synccrypto.RecordID(id, naturalID)
}

var ErrIntegrity = errors.New("record integrity error")

// Decrypt opens a server record and checks the deleted flag against the encrypted one.
func (c *Client) Decrypt(coll string, r *pb.Record) (*pb.PlainRecord, error) {
	ep, err := synccrypto.EnvelopeEpoch(r.Payload)
	if err != nil {
		return nil, fmt.Errorf("%w: %v", ErrIntegrity, err)
	}
	if ep != c.Epoch {
		return nil, fmt.Errorf("%w: key epoch %d, have %d", ErrIntegrity, ep, c.Epoch)
	}
	enc, _ := synccrypto.CollectionKeys(c.rootKey(coll), coll, c.Epoch)
	body, err := synccrypto.OpenRecord(enc, coll, r.RecordId, r.Version, r.Payload)
	if err != nil {
		return nil, fmt.Errorf("%w: %v", ErrIntegrity, err)
	}
	var pr pb.PlainRecord
	if err := proto.Unmarshal(body, &pr); err != nil {
		return nil, fmt.Errorf("%w: %v", ErrIntegrity, err)
	}
	if pr.Deleted != r.Deleted {
		return nil, fmt.Errorf("%w: deleted flag differs from the encrypted record", ErrIntegrity)
	}
	return &pr, nil
}

// WriteOp builds an encrypted write op.
func (c *Client) WriteOp(coll, naturalID string, expected uint64, rec *pb.PlainRecord, ttl uint32) (*pb.WriteOp, error) {
	rid := c.RecordID(coll, naturalID)
	payload, err := c.Encrypt(coll, rid, expected+1, rec)
	if err != nil {
		return nil, err
	}
	return &pb.WriteOp{OpId: synccrypto.Random(16), RecordId: rid, ExpectedVersion: expected, Deleted: rec.Deleted, Payload: payload, TtlSeconds: ttl}, nil
}

// ---- Settings replica: a complete per-key LWW client for tests and smoke runs (§12, §13) ----

// SettingsReplica holds one device's view of the "settings" collection and syncs it.
type SettingsReplica struct {
	C         *Client
	Coll      string
	Clock     *HLC
	mu        sync.Mutex
	vals      map[string]*pb.PlainRecord // natural key → record (deleted ones included)
	versions  map[string]uint64          // natural key → known server version
	dirty     map[string]bool
	lastSeq   uint64
	Conflicts int
}

func NewSettingsReplica(c *Client) *SettingsReplica {
	return &SettingsReplica{C: c, Coll: "settings", Clock: &HLC{}, vals: map[string]*pb.PlainRecord{}, versions: map[string]uint64{}, dirty: map[string]bool{}}
}

// Set changes a value locally (outbox).
func (r *SettingsReplica) Set(key, valueJSON string) {
	r.mu.Lock()
	defer r.mu.Unlock()
	r.vals[key] = &pb.PlainRecord{Schema: 1, Hlc: r.Clock.Tick(), DeviceId: r.C.DeviceID, Body: &pb.PlainRecord_Setting{Setting: &pb.Setting{Key: key, ValueJson: valueJSON}}}
	r.dirty[key] = true
}

// Delete removes a value locally (tombstone).
func (r *SettingsReplica) Delete(key string) {
	r.mu.Lock()
	defer r.mu.Unlock()
	r.vals[key] = &pb.PlainRecord{Schema: 1, Deleted: true, Hlc: r.Clock.Tick(), DeviceId: r.C.DeviceID, Body: &pb.PlainRecord_Setting{Setting: &pb.Setting{Key: key}}}
	r.dirty[key] = true
}

// Snapshot returns the live (non-deleted) values.
func (r *SettingsReplica) Snapshot() map[string]string {
	r.mu.Lock()
	defer r.mu.Unlock()
	out := map[string]string{}
	for k, v := range r.vals {
		if !v.Deleted {
			out[k] = v.GetSetting().GetValueJson()
		}
	}
	return out
}

// merge applies a remote record by LWW; returns true if the remote won.
func (r *SettingsReplica) merge(key string, remote *pb.PlainRecord) bool {
	r.Clock.Observe(remote.Hlc)
	local := r.vals[key]
	if local == nil || Newer(remote.Hlc, remote.DeviceId, local.Hlc, local.DeviceId) {
		r.vals[key] = remote
		if local != nil && r.dirty[key] {
			r.dirty[key] = false // our pending change lost
		}
		return true
	}
	return false
}

// apply merges one page of changes.
func (r *SettingsReplica) apply(resp *pb.ChangesResponse) error {
	r.mu.Lock()
	defer r.mu.Unlock()
	for _, rec := range resp.Records {
		pr, err := r.C.Decrypt(r.Coll, rec)
		if err != nil {
			return err
		}
		key := pr.GetSetting().GetKey()
		r.versions[key] = rec.Version
		r.merge(key, pr)
	}
	return nil
}

// Pull downloads changes since the last sync: incremental pages, or a full read (§12.4) on the first
// sync and after a 410.
func (r *SettingsReplica) Pull(ctx context.Context) error {
	for r.lastSeq > 0 {
		resp, err := r.C.Changes(ctx, r.Coll, r.lastSeq, 0)
		if IsCode(err, "resync_required") {
			r.lastSeq = 0
			break
		}
		if err != nil {
			return err
		}
		if err := r.apply(resp); err != nil {
			return err
		}
		r.lastSeq = resp.NextSince
		if !resp.More {
			return nil
		}
	}
	next, err := r.C.FullRead(ctx, r.Coll, 0, r.apply)
	if err != nil {
		return err
	}
	r.lastSeq = next
	return nil
}

// Push uploads dirty keys; conflicts are merged and retried (§5).
func (r *SettingsReplica) Push(ctx context.Context) error {
	for attempt := 0; attempt < 10; attempt++ {
		r.mu.Lock()
		var keys []string
		for k, d := range r.dirty {
			if d {
				keys = append(keys, k)
			}
		}
		sort.Strings(keys)
		var ops []*pb.WriteOp
		for _, k := range keys {
			op, err := r.C.WriteOp(r.Coll, k, r.versions[k], r.vals[k], 0)
			if err != nil {
				r.mu.Unlock()
				return err
			}
			ops = append(ops, op)
		}
		r.mu.Unlock()
		if len(ops) == 0 {
			return nil
		}
		resp, err := r.C.Batch(ctx, r.Coll, ops)
		if err != nil {
			return err
		}
		r.mu.Lock()
		for i, res := range resp.Results {
			k := keys[i]
			switch res.Status {
			case pb.WriteResult_APPLIED:
				r.versions[k] = res.Version
				r.dirty[k] = false
			case pb.WriteResult_CONFLICT:
				r.Conflicts++
				if res.Current == nil {
					r.versions[k] = 0
					continue
				}
				pr, err := r.C.Decrypt(r.Coll, res.Current)
				if err != nil {
					r.mu.Unlock()
					return err
				}
				r.versions[k] = res.Current.Version
				if !r.merge(k, pr) {
					r.dirty[k] = true // ours is newer: rewrite on top of the current version
				}
			default:
				r.mu.Unlock()
				return fmt.Errorf("write rejected: %s", res.Error)
			}
		}
		r.mu.Unlock()
	}
	return errors.New("too many conflicts")
}

// Sync pulls then pushes.
func (r *SettingsReplica) Sync(ctx context.Context) error {
	if err := r.Pull(ctx); err != nil {
		return err
	}
	return r.Push(ctx)
}
