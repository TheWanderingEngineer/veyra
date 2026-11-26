// Package syncclient is the reference Veyra Sync client in Go: it speaks the v1 API and does the
// client-side cryptography exactly as docs/SYNC_PROTOCOL.md specifies (via synccrypto). It is used by
// the integration tests, by cmd/veyra-sync-client (smoke tests against a deployed server) and as the
// executable specification the C++ client (app/features/sync) is checked against.
package syncclient

import (
	"bytes"
	"context"
	"crypto/ed25519"
	"errors"
	"fmt"
	"io"
	"net/http"
	"strings"
	"sync"
	"time"

	"google.golang.org/protobuf/proto"

	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/synccrypto"
	pb "github.com/TheWanderingEngineer/veyra/server/veyra-sync/syncpb"
)

// APIError is a non-2xx answer of the server.
type APIError struct {
	Status     int
	Code       string
	Message    string
	RetryAfter int
}

func (e *APIError) Error() string { return fmt.Sprintf("%d %s: %s", e.Status, e.Code, e.Message) }

// IsCode reports whether err is an APIError with the given code.
func IsCode(err error, code string) bool {
	var ae *APIError
	return errors.As(err, &ae) && ae.Code == code
}

// DeviceKeys are a device's long-term keys (OS keystore in the real client).
type DeviceKeys struct {
	SignPriv ed25519.PrivateKey
	BoxPub   *[32]byte
	BoxPriv  *[32]byte
}

func NewDeviceKeys() *DeviceKeys {
	_, priv, err := ed25519.GenerateKey(nil)
	if err != nil {
		panic(err)
	}
	pub, bpriv := synccrypto.GenerateBoxKey()
	return &DeviceKeys{SignPriv: priv, BoxPub: pub, BoxPriv: bpriv}
}

func (k *DeviceKeys) SignPub() []byte { return k.SignPriv.Public().(ed25519.PublicKey) }

func (k *DeviceKeys) info(name, platform string) *pb.DeviceInfo {
	return &pb.DeviceInfo{Name: name, Platform: platform, SignPub: k.SignPub(), BoxPub: k.BoxPub[:]}
}

// Client is one enrolled device talking to one server.
type Client struct {
	BaseURL   string
	HTTP      *http.Client
	Keys      *DeviceKeys
	ServerID  string
	AccountID string
	DeviceID  string
	ARK       []byte
	Epoch     uint32
	VaultKey  []byte // keys of the password collections (nil for accounts without vault_wrap)
	Username  string // "" for accounts without a username

	mu       sync.Mutex
	token    string
	tokenExp time.Time
}

func defaultHTTP() *http.Client { return &http.Client{Timeout: 60 * time.Second} }

// raw sends one request; body may be nil. auth adds the bearer token (getting one first if needed).
func (c *Client) raw(ctx context.Context, method, path string, req, resp proto.Message, auth bool, hdr map[string]string) error {
	return doRequest(ctx, c.httpClient(), c.BaseURL, method, path, req, resp, func(h http.Header) error {
		for k, v := range hdr {
			h.Set(k, v)
		}
		if auth {
			tok, err := c.Token(ctx)
			if err != nil {
				return err
			}
			h.Set("Authorization", "Bearer "+tok)
		}
		return nil
	})
}

func (c *Client) httpClient() *http.Client {
	if c.HTTP == nil {
		c.HTTP = defaultHTTP()
	}
	return c.HTTP
}

func doRequest(ctx context.Context, hc *http.Client, base, method, path string, req, resp proto.Message, hdr func(http.Header) error) error {
	var body io.Reader
	if req != nil {
		b, err := proto.Marshal(req)
		if err != nil {
			return err
		}
		body = bytes.NewReader(b)
	}
	r, err := http.NewRequestWithContext(ctx, method, strings.TrimRight(base, "/")+path, body)
	if err != nil {
		return err
	}
	r.Header.Set("Accept", "application/x-protobuf")
	r.Header.Set("Veyra-Sync-Protocol", "1")
	if req != nil {
		r.Header.Set("Content-Type", "application/x-protobuf")
	}
	if hdr != nil {
		if err := hdr(r.Header); err != nil {
			return err
		}
	}
	res, err := hc.Do(r)
	if err != nil {
		return err
	}
	defer res.Body.Close()
	b, err := io.ReadAll(io.LimitReader(res.Body, 64<<20))
	if err != nil {
		return err
	}
	if res.StatusCode/100 != 2 {
		var e pb.Error
		_ = proto.Unmarshal(b, &e)
		return &APIError{Status: res.StatusCode, Code: e.Code, Message: e.Message, RetryAfter: int(e.RetryAfterSeconds)}
	}
	if resp != nil {
		return proto.Unmarshal(b, resp)
	}
	return nil
}

// Info fetches GET /v1/info without a client.
func Info(ctx context.Context, base string) (*pb.ServerInfo, error) {
	var info pb.ServerInfo
	err := doRequest(ctx, defaultHTTP(), base, http.MethodGet, "/v1/info", nil, &info, nil)
	return &info, err
}

// Token returns a valid access token, authenticating with the device key when needed (Â§8).
func (c *Client) Token(ctx context.Context) (string, error) {
	c.mu.Lock()
	if c.token != "" && time.Until(c.tokenExp) > time.Minute {
		t := c.token
		c.mu.Unlock()
		return t, nil
	}
	c.mu.Unlock()
	var ch pb.ChallengeResponse
	if err := doRequest(ctx, c.httpClient(), c.BaseURL, http.MethodPost, "/v1/auth/challenge", &pb.ChallengeRequest{DeviceId: c.DeviceID}, &ch, nil); err != nil {
		return "", err
	}
	sig := ed25519.Sign(c.Keys.SignPriv, synccrypto.AuthMessage(c.ServerID, c.DeviceID, ch.Challenge))
	var tr pb.TokenResponse
	if err := doRequest(ctx, c.httpClient(), c.BaseURL, http.MethodPost, "/v1/auth/token", &pb.TokenRequest{DeviceId: c.DeviceID, Challenge: ch.Challenge, Signature: sig}, &tr, nil); err != nil {
		return "", err
	}
	c.mu.Lock()
	c.token, c.tokenExp = tr.AccessToken, time.UnixMilli(tr.ExpiresAtMs)
	c.mu.Unlock()
	return tr.AccessToken, nil
}

// ForgetToken drops the cached token (tests).
func (c *Client) ForgetToken() { c.mu.Lock(); c.token = ""; c.mu.Unlock() }

// Devices lists the account's devices.
func (c *Client) Devices(ctx context.Context) ([]*pb.Device, error) {
	var r pb.DevicesResponse
	err := c.raw(ctx, http.MethodGet, "/v1/devices", nil, &r, true, nil)
	return r.Devices, err
}

// Revoke removes a device ("self" for this one).
func (c *Client) Revoke(ctx context.Context, deviceID string) error {
	return c.raw(ctx, http.MethodDelete, "/v1/devices/"+deviceID, nil, &pb.Device{}, true, nil)
}

// KeyBundle fetches the key bundle.
func (c *Client) KeyBundle(ctx context.Context) (*pb.GetKeysResponse, error) {
	var r pb.GetKeysResponse
	err := c.raw(ctx, http.MethodGet, "/v1/keys", nil, &r, true, nil)
	return &r, err
}

// SetCert stores this device's certificate.
func (c *Client) SetCert(ctx context.Context) error {
	cert := synccrypto.DeviceCert(c.ARK, c.Keys.SignPub(), c.Keys.BoxPub[:])
	return c.raw(ctx, http.MethodPut, "/v1/devices/self/cert", &pb.SetCertRequest{Cert: cert}, &pb.Device{}, true, nil)
}

// VerifyDevices returns the IDs of non-revoked devices without a valid certificate (Â§3.5).
func (c *Client) VerifyDevices(ctx context.Context) (unverified []string, err error) {
	ds, err := c.Devices(ctx)
	if err != nil {
		return nil, err
	}
	for _, d := range ds {
		if !d.Revoked && !synccrypto.VerifyDeviceCert(c.ARK, d.SignPub, d.BoxPub, d.Cert) {
			unverified = append(unverified, d.DeviceId)
		}
	}
	return unverified, nil
}

// Collections returns the collection heads (polling fallback, Â§10).
func (c *Client) Collections(ctx context.Context) ([]*pb.CollectionInfo, error) {
	var r pb.CollectionsResponse
	err := c.raw(ctx, http.MethodGet, "/v1/collections", nil, &r, true, nil)
	return r.Collections, err
}

// ResetCollection wipes a collection on the server (Â§6).
func (c *Client) ResetCollection(ctx context.Context, coll string) error {
	return c.raw(ctx, http.MethodDelete, "/v1/collections/"+coll, nil, &pb.CollectionInfo{}, true, nil)
}

// Changes fetches one page of changes (incremental read, or the first page of a full read).
func (c *Client) Changes(ctx context.Context, coll string, since uint64, limit int) (*pb.ChangesResponse, error) {
	return c.ChangesPage(ctx, coll, since, 0, limit)
}

// ChangesPage fetches one page; purged > 0 marks a later page of a full read and must be the
// purged_seq of that read's first page (SYNC_PROTOCOL §6, §12.4).
func (c *Client) ChangesPage(ctx context.Context, coll string, since, purged uint64, limit int) (*pb.ChangesResponse, error) {
	var r pb.ChangesResponse
	path := fmt.Sprintf("/v1/collections/%s/changes?since=%d", coll, since)
	if purged > 0 {
		path += fmt.Sprintf("&purged=%d", purged)
	}
	if limit > 0 {
		path += fmt.Sprintf("&limit=%d", limit)
	}
	err := c.raw(ctx, http.MethodGet, path, nil, &r, true, nil)
	return &r, err
}

// FullRead pages through a whole collection from since = 0 (full resync, §12.4), calling page for
// every response. A 410 in the middle (compaction or reset during the read) restarts it from 0.
// Returns the cursor (next_since) for later incremental reads.
func (c *Client) FullRead(ctx context.Context, coll string, limit int, page func(*pb.ChangesResponse) error) (uint64, error) {
	for restarts := 0; ; restarts++ {
		var since, purged uint64
		for {
			resp, err := c.ChangesPage(ctx, coll, since, purged, limit)
			if IsCode(err, "resync_required") && since > 0 && restarts < 5 {
				break // restart from 0
			}
			if err != nil {
				return 0, err
			}
			if since == 0 {
				purged = resp.PurgedSeq
			}
			if err := page(resp); err != nil {
				return 0, err
			}
			since = resp.NextSince
			if !resp.More {
				return since, nil
			}
		}
	}
}

// Batch sends write ops.
func (c *Client) Batch(ctx context.Context, coll string, ops []*pb.WriteOp) (*pb.BatchResponse, error) {
	var r pb.BatchResponse
	err := c.raw(ctx, http.MethodPost, "/v1/collections/"+coll+"/batch", &pb.BatchRequest{Ops: ops}, &r, true, nil)
	return &r, err
}
