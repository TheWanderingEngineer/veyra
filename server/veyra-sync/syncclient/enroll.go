package syncclient

import (
	"bytes"
	"context"
	"crypto/ed25519"
	"errors"
	"fmt"
	"net/http"
	"net/url"
	"time"

	"google.golang.org/protobuf/proto"

	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/synccrypto"
	pb "github.com/TheWanderingEngineer/veyra/server/veyra-sync/syncpb"
)

// RecoveryLimits lets tests use cheaper Argon2id limits; production uses the moderate limits.
type RecoveryLimits struct{ Ops, Mem uint64 }

var ModerateLimits = RecoveryLimits{Ops: synccrypto.RecoveryOpsLimit, Mem: synccrypto.RecoveryMemLimit}

// Setup is what the first device must show the user (recovery kit, SYNC-029).
type Setup struct {
	RecoveryKey string
}

func newBundle(ark []byte, epoch uint32, recoveryKey string, lim RecoveryLimits) (*pb.KeyBundle, error) {
	salt := synccrypto.Random(synccrypto.SaltSize)
	rk, err := synccrypto.DeriveRecovery(recoveryKey, salt, lim.Ops, lim.Mem)
	if err != nil {
		return nil, err
	}
	wrapped, err := synccrypto.WrapKey(rk.WrapKey, ark, synccrypto.RecoveryWrapLabel, epoch, nil)
	if err != nil {
		return nil, err
	}
	return &pb.KeyBundle{
		Epoch:    epoch,
		KeyCheck: synccrypto.KeyCheck(ark),
		Recovery: &pb.RecoveryWrap{Kdf: synccrypto.KDFArgon2id13, Opslimit: lim.Ops, Memlimit: lim.Mem, Salt: salt, WrappedArk: wrapped, AuthPub: rk.AuthPub},
	}, nil
}

// EnrollFirst creates an account with a setup token (Â§7.1).
func EnrollFirst(ctx context.Context, base, setupToken, name, platform string, lim RecoveryLimits) (*Client, *Setup, error) {
	info, err := Info(ctx, base)
	if err != nil {
		return nil, nil, err
	}
	keys := NewDeviceKeys()
	ark := synccrypto.Random(synccrypto.KeySize)
	rkey := synccrypto.NewRecoveryKey()
	bundle, err := newBundle(ark, 1, rkey, lim)
	if err != nil {
		return nil, nil, err
	}
	req := &pb.EnrollFirstRequest{SetupToken: setupToken, Device: keys.info(name, platform), Bundle: bundle,
		Cert: synccrypto.DeviceCert(ark, keys.SignPub(), keys.BoxPub[:])}
	var resp pb.EnrollResponse
	if err := doRequest(ctx, defaultHTTP(), base, http.MethodPost, "/v1/enroll/first", req, &resp, nil); err != nil {
		return nil, nil, err
	}
	c := &Client{BaseURL: base, Keys: keys, ServerID: info.ServerId, AccountID: resp.AccountId, DeviceID: resp.DeviceId, ARK: ark, Epoch: 1}
	return c, &Setup{RecoveryKey: rkey}, nil
}

// LoadARK fetches the key bundle and checks the held ARK against key_check ("Key mismatch", SYNC-009).
func (c *Client) CheckKey(ctx context.Context) error {
	k, err := c.KeyBundle(ctx)
	if err != nil {
		return err
	}
	if k.Bundle.Epoch != c.Epoch || !bytes.Equal(k.Bundle.KeyCheck, synccrypto.KeyCheck(c.ARK)) {
		return errors.New("key mismatch: the account key changed (rotation) or this device holds a wrong key")
	}
	return nil
}

// EnrollRecovery enrolls a new device with the recovery key (Â§7.3).
func EnrollRecovery(ctx context.Context, base, accountID, recoveryKey, name, platform string) (*Client, error) {
	info, err := Info(ctx, base)
	if err != nil {
		return nil, err
	}
	hc := defaultHTTP()
	var params pb.RecoveryParams
	if err := doRequest(ctx, hc, base, http.MethodGet, "/v1/recovery/params?account_id="+url.QueryEscape(accountID), nil, &params, nil); err != nil {
		return nil, err
	}
	if params.Kdf != synccrypto.KDFArgon2id13 {
		return nil, fmt.Errorf("unsupported recovery kdf %d", params.Kdf)
	}
	rk, err := synccrypto.DeriveRecovery(recoveryKey, params.Salt, params.Opslimit, params.Memlimit)
	if err != nil {
		return nil, err
	}
	var ch pb.ChallengeResponse
	if err := doRequest(ctx, hc, base, http.MethodPost, "/v1/enroll/recovery/challenge", &pb.RecoveryChallengeRequest{AccountId: accountID}, &ch, nil); err != nil {
		return nil, err
	}
	keys := NewDeviceKeys()
	msg := synccrypto.RecoveryEnrollMessage(info.ServerId, accountID, ch.Challenge, keys.SignPub(), keys.BoxPub[:])
	req := &pb.EnrollRecoveryRequest{AccountId: accountID, Challenge: ch.Challenge, Device: keys.info(name, platform), Signature: ed25519.Sign(rk.AuthPriv, msg)}
	var resp pb.EnrollResponse
	if err := doRequest(ctx, hc, base, http.MethodPost, "/v1/enroll/recovery", req, &resp, nil); err != nil {
		return nil, err
	}
	c := &Client{BaseURL: base, Keys: keys, ServerID: info.ServerId, AccountID: accountID, DeviceID: resp.DeviceId}
	k, err := c.KeyBundle(ctx)
	if err != nil {
		return nil, err
	}
	ark, err := synccrypto.UnwrapKey(rk.WrapKey, k.Bundle.Recovery.WrappedArk, synccrypto.RecoveryWrapLabel, k.Bundle.Epoch)
	if err != nil {
		return nil, fmt.Errorf("cannot unwrap the account key: %w", err)
	}
	if !bytes.Equal(synccrypto.KeyCheck(ark), k.Bundle.KeyCheck) {
		return nil, errors.New("key check mismatch after recovery")
	}
	c.ARK, c.Epoch = ark, k.Bundle.Epoch
	if err := c.SetCert(ctx); err != nil {
		return nil, err
	}
	return c, nil
}

// ---- pairing (Â§7.2) ----

// Initiator is the enrolled device's side of a pairing.
type Initiator struct {
	c         *Client
	ePub      *[32]byte
	ePriv     *[32]byte
	eNonce    []byte
	PairingID string
	Code      string
	joiner    *pb.DeviceInfo
}

// StartPairing creates a session and returns the code to show.
func (c *Client) StartPairing(ctx context.Context) (*Initiator, error) {
	pub, priv := synccrypto.GenerateBoxKey()
	var resp pb.CreatePairingResponse
	if err := c.raw(ctx, http.MethodPost, "/v1/pairing", &pb.CreatePairingRequest{InitiatorPub: pub[:]}, &resp, true, nil); err != nil {
		return nil, err
	}
	return &Initiator{c: c, ePub: pub, ePriv: priv, PairingID: resp.PairingId, Code: resp.Code}, nil
}

func (in *Initiator) get(ctx context.Context) (*pb.Pairing, error) {
	var p pb.Pairing
	err := in.c.raw(ctx, http.MethodGet, "/v1/pairing/"+in.PairingID, nil, &p, true, nil)
	return &p, err
}

func waitState(ctx context.Context, get func(context.Context) (*pb.Pairing, error), want pb.PairingState) (*pb.Pairing, error) {
	for {
		p, err := get(ctx)
		if err != nil {
			return nil, err
		}
		if p.State == want {
			return p, nil
		}
		if p.State == pb.PairingState_CANCELLED || p.State == pb.PairingState_EXPIRED {
			return nil, fmt.Errorf("pairing %s", p.State)
		}
		select {
		case <-ctx.Done():
			return nil, ctx.Err()
		case <-time.After(250 * time.Millisecond):
		}
	}
}

// Exchange waits for the joiner, sends the initiator nonce only after the commit is in, waits for the
// reveal, checks the commit and returns the SAS to show.
func (in *Initiator) Exchange(ctx context.Context) (sas string, joiner *pb.DeviceInfo, err error) {
	p, err := waitState(ctx, in.get, pb.PairingState_JOINED)
	if err != nil {
		return "", nil, err
	}
	if len(p.Commit) != 32 || p.Joiner == nil {
		return "", nil, errors.New("pairing: no commitment")
	}
	in.joiner = p.Joiner
	commit := p.Commit
	in.eNonce = synccrypto.Random(32)
	if err := in.c.raw(ctx, http.MethodPost, "/v1/pairing/"+in.PairingID+"/nonce", &pb.PairingNonce{Nonce: in.eNonce}, &pb.Pairing{}, true, nil); err != nil {
		return "", nil, err
	}
	p, err = waitState(ctx, in.get, pb.PairingState_JOINER_NONCE)
	if err != nil {
		return "", nil, err
	}
	if !bytes.Equal(synccrypto.PairingCommit(in.joiner.BoxPub, in.joiner.SignPub, p.JoinerNonce), commit) || !bytes.Equal(p.InitiatorNonce, in.eNonce) {
		_ = in.Cancel(ctx)
		return "", nil, errors.New("pairing: commitment does not match (possible interference); cancelled")
	}
	sas = synccrypto.PairingSAS(in.c.ServerID, in.PairingID, in.ePub[:], in.joiner.BoxPub, in.joiner.SignPub, in.eNonce, p.JoinerNonce)
	return sas, in.joiner, nil
}

// Approve is called after the user confirmed equal SAS strings: seals the ARK to the joiner.
func (in *Initiator) Approve(ctx context.Context) (string, error) {
	if in.joiner == nil {
		return "", errors.New("pairing: exchange first")
	}
	payload, err := proto.Marshal(&pb.PairingPayload{Ark: in.c.ARK, Epoch: in.c.Epoch, AccountId: in.c.AccountID, ServerId: in.c.ServerID})
	if err != nil {
		return "", err
	}
	var jb [32]byte
	copy(jb[:], in.joiner.BoxPub)
	sealed := synccrypto.SealPairingPayload(payload, &jb, in.ePriv, nil)
	cert := synccrypto.DeviceCert(in.c.ARK, in.joiner.SignPub, in.joiner.BoxPub)
	var resp pb.EnrollResponse
	if err := in.c.raw(ctx, http.MethodPost, "/v1/pairing/"+in.PairingID+"/approve", &pb.ApprovePairingRequest{SealedPayload: sealed, Cert: cert}, &resp, true, nil); err != nil {
		return "", err
	}
	return resp.DeviceId, nil
}

func (in *Initiator) Cancel(ctx context.Context) error {
	return in.c.raw(ctx, http.MethodPost, "/v1/pairing/"+in.PairingID+"/cancel", nil, &pb.Pairing{}, true, nil)
}

// Joiner is the new device's side.
type Joiner struct {
	base      string
	hc        *http.Client
	keys      *DeviceKeys
	nNonce    []byte
	token     string
	PairingID string
	ServerID  string
	initPub   []byte
}

// JoinPairing sends the code with the commitment.
func JoinPairing(ctx context.Context, base, code, name, platform string) (*Joiner, error) {
	keys := NewDeviceKeys()
	j := &Joiner{base: base, hc: defaultHTTP(), keys: keys, nNonce: synccrypto.Random(32)}
	req := &pb.JoinPairingRequest{Code: code, Device: keys.info(name, platform), Commit: synccrypto.PairingCommit(keys.BoxPub[:], keys.SignPub(), j.nNonce)}
	var resp pb.JoinPairingResponse
	if err := doRequest(ctx, j.hc, base, http.MethodPost, "/v1/pairing/join", req, &resp, nil); err != nil {
		return nil, err
	}
	j.token, j.PairingID, j.ServerID, j.initPub = resp.JoinToken, resp.PairingId, resp.ServerId, resp.InitiatorPub
	return j, nil
}

func (j *Joiner) call(ctx context.Context, path string, req proto.Message) (*pb.Pairing, error) {
	var p pb.Pairing
	err := doRequest(ctx, j.hc, j.base, http.MethodPost, "/v1/pairing/"+j.PairingID+path, req, &p, func(h http.Header) error {
		h.Set("Veyra-Join-Token", j.token)
		return nil
	})
	return &p, err
}

// Exchange waits for the initiator's nonce, then reveals its own and returns the SAS to show.
func (j *Joiner) Exchange(ctx context.Context) (string, error) {
	p, err := waitState(ctx, func(ctx context.Context) (*pb.Pairing, error) { return j.call(ctx, "/poll", nil) }, pb.PairingState_INITIATOR_NONCE)
	if err != nil {
		return "", err
	}
	eNonce := p.InitiatorNonce
	if len(eNonce) != 32 || !bytes.Equal(p.InitiatorPub, j.initPub) {
		return "", errors.New("pairing: inconsistent session")
	}
	if _, err := j.call(ctx, "/reveal", &pb.PairingNonce{Nonce: j.nNonce}); err != nil {
		return "", err
	}
	return synccrypto.PairingSAS(j.ServerID, j.PairingID, j.initPub, j.keys.BoxPub[:], j.keys.SignPub(), eNonce, j.nNonce), nil
}

// Wait waits for the approval and returns the enrolled client with the ARK.
func (j *Joiner) Wait(ctx context.Context) (*Client, error) {
	p, err := waitState(ctx, func(ctx context.Context) (*pb.Pairing, error) { return j.call(ctx, "/poll", nil) }, pb.PairingState_APPROVED)
	if err != nil {
		return nil, err
	}
	var ip [32]byte
	copy(ip[:], j.initPub)
	raw, err := synccrypto.OpenPairingPayload(p.SealedPayload, &ip, j.keys.BoxPriv)
	if err != nil {
		return nil, fmt.Errorf("pairing payload: %w", err)
	}
	var pl pb.PairingPayload
	if err := proto.Unmarshal(raw, &pl); err != nil {
		return nil, err
	}
	if pl.ServerId != j.ServerID || pl.AccountId != p.AccountId {
		return nil, errors.New("pairing payload for another server or account")
	}
	c := &Client{BaseURL: j.base, Keys: j.keys, ServerID: j.ServerID, AccountID: pl.AccountId, DeviceID: p.DeviceId, ARK: pl.Ark, Epoch: pl.Epoch}
	if err := c.CheckKey(ctx); err != nil {
		return nil, err
	}
	return c, nil
}

// Cancel abandons the session from the joiner side.
func (j *Joiner) Cancel(ctx context.Context) error {
	_, err := j.call(ctx, "/cancel", nil)
	return err
}
