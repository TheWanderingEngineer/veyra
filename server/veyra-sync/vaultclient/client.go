// Package vaultclient is the reference Veyra Vault and Stash client in Go (docs/VAULT_SPEC.md §6, §7): it
// speaks the HTTP API with the client-side crypto of vaultcrypto, on top of an enrolled Sync device
// (syncclient: tokens, ARK, account). Used by the integration tests and `veyra-sync-client vault-smoke`;
// the executable specification the C++ client (app/features/vault) is checked against.
package vaultclient

import (
	"bufio"
	"bytes"
	"context"
	"encoding/base64"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net/http"
	"strings"
	"time"

	"google.golang.org/protobuf/proto"

	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/syncclient"
	pb "github.com/TheWanderingEngineer/veyra/server/veyra-sync/syncpb"
	vpb "github.com/TheWanderingEngineer/veyra/server/veyra-sync/syncpb/vaultpb"
	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/vaultcrypto"
)

// Client is one device's Vault client.
type Client struct {
	S              *syncclient.Client
	HTTP           *http.Client
	Keyring        *vpb.VaultKeyring
	KeyringVersion uint64
	DeviceName     string
	Parallel       int // chunks in flight per file (§7.1: <= 4)
}

// New wraps an enrolled Sync device.
func New(s *syncclient.Client, deviceName string) *Client {
	tr := http.DefaultTransport.(*http.Transport).Clone()
	tr.MaxIdleConnsPerHost = 16
	return &Client{S: s, HTTP: &http.Client{Timeout: 10 * time.Minute, Transport: tr}, DeviceName: deviceName, Parallel: 4}
}

func (v *Client) url(path string) string { return strings.TrimRight(v.S.BaseURL, "/") + path }

func apiError(res *http.Response) error {
	b, _ := io.ReadAll(io.LimitReader(res.Body, 64<<10))
	var e pb.Error
	_ = proto.Unmarshal(b, &e)
	return &syncclient.APIError{Status: res.StatusCode, Code: e.Code, Message: e.Message, RetryAfter: int(e.RetryAfterSeconds)}
}

// IsCode reports whether err is an API error with the given code.
func IsCode(err error, code string) bool { return syncclient.IsCode(err, code) }

func (v *Client) do(ctx context.Context, method, path string, body io.Reader, hdr http.Header) (*http.Response, error) {
	tok, err := v.S.Token(ctx)
	if err != nil {
		return nil, err
	}
	r, err := http.NewRequestWithContext(ctx, method, v.url(path), body)
	if err != nil {
		return nil, err
	}
	for k, vs := range hdr {
		r.Header[k] = vs
	}
	r.Header.Set("Authorization", "Bearer "+tok)
	r.Header.Set("Veyra-Sync-Protocol", "1")
	return v.HTTP.Do(r)
}

// call sends one protobuf request (req may be nil) and decodes the answer into resp (may be nil).
func (v *Client) call(ctx context.Context, method, path string, req, resp proto.Message) error {
	var body io.Reader
	hdr := http.Header{"Accept": {"application/x-protobuf"}}
	if req != nil {
		b, err := proto.Marshal(req)
		if err != nil {
			return err
		}
		body = bytes.NewReader(b)
		hdr.Set("Content-Type", "application/x-protobuf")
	}
	res, err := v.do(ctx, method, path, body, hdr)
	if err != nil {
		return err
	}
	defer res.Body.Close()
	if res.StatusCode/100 != 2 {
		return apiError(res)
	}
	b, err := io.ReadAll(io.LimitReader(res.Body, 64<<20))
	if err != nil || resp == nil {
		return err
	}
	return proto.Unmarshal(b, resp)
}

// Info is GET /v1/vault/info.
func (v *Client) Info(ctx context.Context) (*vpb.VaultInfo, error) {
	var r vpb.VaultInfo
	return &r, v.call(ctx, http.MethodGet, "/v1/vault/info", nil, &r)
}

// ---- keyring (§4.2) ----

// LoadKeyring fetches and opens the keyring (ErrNoKeyring-like 404 passes through as an API error).
func (v *Client) LoadKeyring(ctx context.Context) error {
	var k vpb.Keyring
	if err := v.call(ctx, http.MethodGet, "/v1/vault/keyring", nil, &k); err != nil {
		return err
	}
	kr, err := vaultcrypto.OpenKeyring(k.Envelope, v.S.ARK, v.S.AccountID, k.Version)
	if err != nil {
		return fmt.Errorf("open keyring: %w", err)
	}
	v.Keyring, v.KeyringVersion = kr, k.Version
	return nil
}

// EnsureKeyring loads the keyring, creating it when the account has none; when another device wins the
// create race (409) it loads that one.
func (v *Client) EnsureKeyring(ctx context.Context) error {
	err := v.LoadKeyring(ctx)
	if !IsCode(err, "not_found") {
		return err
	}
	kr := vaultcrypto.NewKeyring(v.S.Epoch, time.Now().UnixMilli())
	env, err := vaultcrypto.SealKeyring(kr, v.S.ARK, v.S.Epoch, v.S.AccountID, 1, nil)
	if err != nil {
		return err
	}
	var k vpb.Keyring
	err = v.call(ctx, http.MethodPut, "/v1/vault/keyring", &vpb.PutKeyringRequest{ExpectedVersion: 0, Envelope: env}, &k)
	if IsCode(err, "version_conflict") {
		return v.LoadKeyring(ctx)
	}
	if err != nil {
		return err
	}
	v.Keyring, v.KeyringVersion = kr, k.Version
	return nil
}

// ---- names and metas ----

// NameTag of name in folder parent.
func (v *Client) NameTag(parent, name string) string {
	return vaultcrypto.NameTag(v.Keyring.TagKey, parent, name)
}

func (v *Client) device() *vpb.DeviceRef {
	return &vpb.DeviceRef{DeviceId: v.S.DeviceID, DeviceName: v.DeviceName}
}

// SealNode seals a node meta for (node, parent, version after the write, folder).
func (v *Client) SealNode(nodeID, parent string, version uint64, folder bool, m *vpb.VaultNodeMeta) ([]byte, error) {
	return vaultcrypto.SealNodeMeta(v.Keyring, m, vaultcrypto.NodePlace{AccountID: v.S.AccountID, NodeID: nodeID, ParentID: parent, Version: version, Folder: folder}, vaultcrypto.Auto, nil)
}

// OpenNode opens a node's meta and applies the checks of §4.3 (content and thumb IDs, valid name).
func (v *Client) OpenNode(n *vpb.Node) (*vpb.VaultNodeMeta, error) {
	m, err := vaultcrypto.OpenNodeMeta(v.Keyring, n.Meta, vaultcrypto.NodePlace{AccountID: v.S.AccountID, NodeID: n.NodeId, ParentID: n.ParentId, Version: n.Version, Folder: n.Folder})
	if err != nil {
		return nil, err
	}
	if metaContentID(m) != n.ContentId || m.GetThumb().GetContent().GetContentId() != n.ThumbId {
		return nil, vaultcrypto.ErrIntegrity
	}
	if err := vaultcrypto.ValidName(m.Name); err != nil {
		return nil, err
	}
	return m, nil
}

// metaContentID is the content a meta references: a file's content, or a long note's text content.
func metaContentID(m *vpb.VaultNodeMeta) string {
	if id := m.GetContent().GetContentId(); id != "" {
		return id
	}
	return m.GetNote().GetContent().GetContentId()
}

// CreateOp builds a create op (version 1).
func (v *Client) CreateOp(nodeID, parent string, m *vpb.VaultNodeMeta) (*vpb.NodeOp, error) {
	folder := m.Kind == vpb.VaultNodeMeta_FOLDER
	if m.AddedBy == nil {
		m.AddedBy = v.device()
	}
	m.ChangedBy = v.device()
	env, err := v.SealNode(nodeID, parent, 1, folder, m)
	if err != nil {
		return nil, err
	}
	return &vpb.NodeOp{OpId: vaultcrypto.Random(16), Op: &vpb.NodeOp_Create{Create: &vpb.CreateNodeOp{NodeId: nodeID, ParentId: parent, Folder: folder,
		NameTag: v.NameTag(parent, m.Name), Meta: env, ContentId: metaContentID(m), ThumbId: m.GetThumb().GetContent().GetContentId()}}}, nil
}

// UpdateOp builds an update of cur to the new state (parent, trashed, meta; content/thumb from the meta).
func (v *Client) UpdateOp(cur *vpb.Node, parent string, trashed bool, m *vpb.VaultNodeMeta) (*vpb.NodeOp, error) {
	m.ChangedBy = v.device()
	env, err := v.SealNode(cur.NodeId, parent, cur.Version+1, cur.Folder, m)
	if err != nil {
		return nil, err
	}
	content := metaContentID(m)
	return &vpb.NodeOp{OpId: vaultcrypto.Random(16), Op: &vpb.NodeOp_Update{Update: &vpb.UpdateNodeOp{NodeId: cur.NodeId, ExpectedVersion: cur.Version,
		ParentId: parent, NameTag: v.NameTag(parent, m.Name), Meta: env, ContentId: content, ThumbId: m.GetThumb().GetContent().GetContentId(), Trashed: trashed}}}, nil
}

// PurgeOp deletes a trash root forever.
func PurgeOp(cur *vpb.Node) *vpb.NodeOp {
	return &vpb.NodeOp{OpId: vaultcrypto.Random(16), Op: &vpb.NodeOp_Purge{Purge: &vpb.PurgeNodeOp{NodeId: cur.NodeId, ExpectedVersion: cur.Version}}}
}

// Batch sends node ops (one transaction, per-op results).
func (v *Client) Batch(ctx context.Context, ops ...*vpb.NodeOp) (*vpb.NodeBatchResponse, error) {
	var r vpb.NodeBatchResponse
	return &r, v.call(ctx, http.MethodPost, "/v1/vault/nodes/batch", &vpb.NodeBatchRequest{Ops: ops}, &r)
}

// One sends a single op and returns its result.
func (v *Client) One(ctx context.Context, op *vpb.NodeOp) (*vpb.NodeOpResult, error) {
	r, err := v.Batch(ctx, op)
	if err != nil {
		return nil, err
	}
	return r.Results[0], nil
}

// GetNode is GET /v1/vault/nodes/{id}.
func (v *Client) GetNode(ctx context.Context, id string) (*vpb.Node, error) {
	var n vpb.Node
	return &n, v.call(ctx, http.MethodGet, "/v1/vault/nodes/"+id, nil, &n)
}

// Versions lists a node's kept versions.
func (v *Client) Versions(ctx context.Context, id string) ([]*vpb.NodeVersion, error) {
	var r vpb.VersionsResponse
	return r.Versions, v.call(ctx, http.MethodGet, "/v1/vault/nodes/"+id+"/versions", nil, &r)
}

// EmptyTrash purges every trash root.
func (v *Client) EmptyTrash(ctx context.Context) (*vpb.EmptyTrashResponse, error) {
	var r vpb.EmptyTrashResponse
	return &r, v.call(ctx, http.MethodDelete, "/v1/vault/trash", nil, &r)
}

// Changes fetches one page of the vault feed.
func (v *Client) Changes(ctx context.Context, since, purged uint64, limit int) (*vpb.VaultChanges, error) {
	var r vpb.VaultChanges
	path := fmt.Sprintf("/v1/vault/changes?since=%d", since)
	if purged > 0 {
		path += fmt.Sprintf("&purged=%d", purged)
	}
	if limit > 0 {
		path += fmt.Sprintf("&limit=%d", limit)
	}
	return &r, v.call(ctx, http.MethodGet, path, nil, &r)
}

// ReadChanges reads the vault feed from since until more is false (a full read with since = 0, restarted
// on 410 like Sync's FullRead); returns the new cursor.
func (v *Client) ReadChanges(ctx context.Context, since uint64, limit int, page func(*vpb.VaultChanges) error) (uint64, error) {
	start := since
	for restarts := 0; ; restarts++ {
		since = start
		var purged uint64
		full := start == 0
		for {
			r, err := v.Changes(ctx, since, purged, limit)
			if IsCode(err, "resync_required") && restarts < 5 {
				start = 0
				break
			}
			if err != nil {
				return 0, err
			}
			if full && since == 0 {
				purged = r.PurgedSeq
			}
			if err := page(r); err != nil {
				return 0, err
			}
			since = r.NextSince
			if !r.More {
				return since, nil
			}
		}
	}
}

// ---- events (§8.2) ----

// Event is one SSE message of a ?topics=vault stream.
type Event struct {
	Name string
	Data map[string]any
}

// Events opens GET /v1/events?topics=vault. The channel closes when the stream ends.
func (v *Client) Events(ctx context.Context) (<-chan Event, error) {
	tok, err := v.S.Token(ctx)
	if err != nil {
		return nil, err
	}
	req, err := http.NewRequestWithContext(ctx, http.MethodGet, v.url("/v1/events?topics=vault"), nil)
	if err != nil {
		return nil, err
	}
	req.Header.Set("Authorization", "Bearer "+tok)
	req.Header.Set("Accept", "text/event-stream")
	req.Header.Set("Veyra-Sync-Protocol", "1")
	resp, err := (&http.Client{}).Do(req)
	if err != nil {
		return nil, err
	}
	if resp.StatusCode != http.StatusOK {
		defer resp.Body.Close()
		return nil, apiError(resp)
	}
	ch := make(chan Event, 64)
	go func() {
		defer close(ch)
		defer resp.Body.Close()
		sc := bufio.NewScanner(resp.Body)
		var name, data string
		for sc.Scan() {
			line := sc.Text()
			switch {
			case line == "":
				if name != "" {
					ev := Event{Name: name, Data: map[string]any{}}
					_ = json.Unmarshal([]byte(data), &ev.Data)
					select {
					case ch <- ev:
					case <-ctx.Done():
						return
					}
				}
				name, data = "", ""
			case strings.HasPrefix(line, "event: "):
				name = line[len("event: "):]
			case strings.HasPrefix(line, "data: "):
				data += line[len("data: "):]
			}
		}
	}()
	return ch, nil
}

// WaitEvent waits for an event with the given name (and, if seq > 0, data.seq >= seq).
func WaitEvent(ch <-chan Event, name string, seq uint64, timeout time.Duration) (Event, error) {
	t := time.After(timeout)
	for {
		select {
		case ev, ok := <-ch:
			if !ok {
				return ev, errors.New("event stream ended")
			}
			if ev.Name != name {
				continue
			}
			if s, _ := ev.Data["seq"].(float64); seq == 0 || uint64(s) >= seq {
				return ev, nil
			}
		case <-t:
			return Event{}, fmt.Errorf("no %q event within %s", name, timeout)
		}
	}
}

func b64u(b []byte) string { return base64.RawURLEncoding.EncodeToString(b) }
