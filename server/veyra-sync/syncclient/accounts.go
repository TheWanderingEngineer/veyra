package syncclient

import (
	"context"
	"crypto/ed25519"
	"crypto/subtle"
	"errors"
	"fmt"
	"net/http"
	"net/url"

	"google.golang.org/protobuf/proto"

	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/synccrypto"
	pb "github.com/TheWanderingEngineer/veyra/server/veyra-sync/syncpb"
)

// Accounts with username and password (SYNC_PROTOCOL §7.0, §7.3 by username, §7.5–§7.7).

// ErrWrongPassword is returned before anything is sent when the current password does not reproduce
// the stored login auth key (change password, delete account).
var ErrWrongPassword = errors.New("wrong password")

// ErrWrongRecoveryKey is the same for the recovery key.
var ErrWrongRecoveryKey = errors.New("wrong recovery key")

func (c *Client) rootKey(coll string) []byte {
	if synccrypto.UsesVaultKey(coll) {
		return c.VaultKey
	}
	return c.ARK
}

// loginSlot makes a new password slot (new random salt) wrapping ark for epoch.
func loginSlot(ark []byte, epoch uint32, password string, lim RecoveryLimits) (*pb.RecoveryWrap, *synccrypto.LoginKeys, error) {
	salt := synccrypto.Random(synccrypto.SaltSize)
	lk, err := synccrypto.DeriveLogin(password, salt, lim.Ops, lim.Mem)
	if err != nil {
		return nil, nil, err
	}
	wrapped, err := synccrypto.WrapKey(lk.WrapKey, ark, synccrypto.LoginWrapLabel, epoch, nil)
	if err != nil {
		return nil, nil, err
	}
	return &pb.RecoveryWrap{Kdf: synccrypto.KDFArgon2id13, Opslimit: lim.Ops, Memlimit: lim.Mem, Salt: salt, WrappedArk: wrapped, AuthPub: lk.AuthPub}, lk, nil
}

// Register creates an account with username and password (§7.0). setupToken is needed only when the
// server's registration mode is "token". The returned Setup holds the recovery kit to show.
func Register(ctx context.Context, base, username, password, name, platform string, lim RecoveryLimits, setupToken string) (*Client, *Setup, error) {
	user, err := synccrypto.NormalizeUsername(username)
	if err != nil {
		return nil, nil, err
	}
	if err := synccrypto.CheckPassword(password, user); err != nil {
		return nil, nil, err
	}
	info, err := Info(ctx, base)
	if err != nil {
		return nil, nil, err
	}
	keys := NewDeviceKeys()
	ark := synccrypto.Random(synccrypto.KeySize)
	vault := synccrypto.Random(synccrypto.KeySize)
	rkey := synccrypto.NewRecoveryKey()
	bundle, err := newBundle(ark, 1, rkey, lim)
	if err != nil {
		return nil, nil, err
	}
	if bundle.Login, _, err = loginSlot(ark, 1, password, lim); err != nil {
		return nil, nil, err
	}
	if bundle.VaultWrap, err = synccrypto.WrapKey(synccrypto.VaultWrapKey(ark), vault, synccrypto.VaultWrapLabel, 1, nil); err != nil {
		return nil, nil, err
	}
	req := &pb.RegisterRequest{Username: user, Device: keys.info(name, platform), Bundle: bundle,
		Cert: synccrypto.DeviceCert(ark, keys.SignPub(), keys.BoxPub[:]), SetupToken: setupToken}
	var resp pb.EnrollResponse
	if err := doRequest(ctx, defaultHTTP(), base, http.MethodPost, "/v1/accounts/register", req, &resp, nil); err != nil {
		return nil, nil, err
	}
	c := &Client{BaseURL: base, Keys: keys, ServerID: info.ServerId, AccountID: resp.AccountId, DeviceID: resp.DeviceId,
		ARK: ark, Epoch: 1, VaultKey: vault, Username: resp.Username}
	return c, &Setup{RecoveryKey: rkey, Username: resp.Username}, nil
}

// GetLoginParams fetches the Argon2id parameters of a username (fake ones for unknown usernames).
func GetLoginParams(ctx context.Context, base, username string) (*pb.LoginParams, error) {
	var p pb.LoginParams
	err := doRequest(ctx, defaultHTTP(), base, http.MethodGet, "/v1/login/params?username="+url.QueryEscape(username), nil, &p, nil)
	return &p, err
}

// SignIn enrolls this device with username and password (§7.5) and loads the account keys.
func SignIn(ctx context.Context, base, username, password, name, platform string) (*Client, error) {
	user, err := synccrypto.NormalizeUsername(username)
	if err != nil {
		return nil, err
	}
	info, err := Info(ctx, base)
	if err != nil {
		return nil, err
	}
	p, err := GetLoginParams(ctx, base, user)
	if err != nil {
		return nil, err
	}
	if p.Kdf != synccrypto.KDFArgon2id13 {
		return nil, fmt.Errorf("unsupported login kdf %d", p.Kdf)
	}
	lk, err := synccrypto.DeriveLogin(password, p.Salt, p.Opslimit, p.Memlimit)
	if err != nil {
		return nil, err
	}
	hc := defaultHTTP()
	var ch pb.ChallengeResponse
	if err := doRequest(ctx, hc, base, http.MethodPost, "/v1/enroll/login/challenge", &pb.LoginChallengeRequest{Username: user}, &ch, nil); err != nil {
		return nil, err
	}
	keys := NewDeviceKeys()
	msg := synccrypto.LoginEnrollMessage(info.ServerId, user, ch.Challenge, keys.SignPub(), keys.BoxPub[:])
	req := &pb.EnrollLoginRequest{Username: user, Challenge: ch.Challenge, Device: keys.info(name, platform), Signature: ed25519.Sign(lk.AuthPriv, msg)}
	var resp pb.EnrollResponse
	if err := doRequest(ctx, hc, base, http.MethodPost, "/v1/enroll/login", req, &resp, nil); err != nil {
		return nil, err
	}
	c := &Client{BaseURL: base, Keys: keys, ServerID: info.ServerId, AccountID: resp.AccountId, DeviceID: resp.DeviceId, Username: resp.Username}
	if err := c.loadKeys(ctx, func(b *pb.KeyBundle) ([]byte, error) {
		if b.Login == nil {
			return nil, errors.New("the account has no password slot")
		}
		return synccrypto.UnwrapKey(lk.WrapKey, b.Login.WrappedArk, synccrypto.LoginWrapLabel, b.Epoch)
	}); err != nil {
		return nil, err
	}
	return c, nil
}

// loadKeys fetches the key bundle, gets the ARK with unwrap, checks key_check, unwraps the vault key
// (if any) and stores this device's certificate.
func (c *Client) loadKeys(ctx context.Context, unwrap func(*pb.KeyBundle) ([]byte, error)) error {
	k, err := c.KeyBundle(ctx)
	if err != nil {
		return err
	}
	ark, err := unwrap(k.Bundle)
	if err != nil {
		return fmt.Errorf("cannot unwrap the account key: %w", err)
	}
	if subtle.ConstantTimeCompare(synccrypto.KeyCheck(ark), k.Bundle.KeyCheck) != 1 {
		return errors.New("key check mismatch")
	}
	c.ARK, c.Epoch = ark, k.Bundle.Epoch
	if len(k.Bundle.VaultWrap) != 0 {
		vk, err := synccrypto.UnwrapKey(synccrypto.VaultWrapKey(ark), k.Bundle.VaultWrap, synccrypto.VaultWrapLabel, k.Bundle.Epoch)
		if err != nil {
			return fmt.Errorf("cannot unwrap the vault key: %w", err)
		}
		c.VaultKey = vk
	}
	return c.SetCert(ctx)
}

// currentLogin derives the login keys of password against the stored slot and checks them.
func currentLogin(b *pb.KeyBundle, password string) (*synccrypto.LoginKeys, error) {
	if b.Login == nil {
		return nil, errors.New("the account has no password slot")
	}
	lk, err := synccrypto.DeriveLogin(password, b.Login.Salt, b.Login.Opslimit, b.Login.Memlimit)
	if err != nil {
		return nil, err
	}
	if subtle.ConstantTimeCompare(lk.AuthPub, b.Login.AuthPub) != 1 {
		return nil, ErrWrongPassword
	}
	return lk, nil
}

func currentRecovery(b *pb.KeyBundle, recoveryKey string) (*synccrypto.RecoveryKeys, error) {
	rw := b.Recovery
	rk, err := synccrypto.DeriveRecovery(recoveryKey, rw.Salt, rw.Opslimit, rw.Memlimit)
	if err != nil {
		return nil, err
	}
	if subtle.ConstantTimeCompare(rk.AuthPub, rw.AuthPub) != 1 {
		return nil, ErrWrongRecoveryKey
	}
	return rk, nil
}

// setPassword writes a new password slot; sign signs the change message for the new auth key.
func (c *Client) setPassword(ctx context.Context, k *pb.GetKeysResponse, next string, lim RecoveryLimits, fill func(req *pb.PutKeysRequest, newPub []byte)) error {
	if err := synccrypto.CheckPassword(next, c.Username); err != nil {
		return err
	}
	slot, _, err := loginSlot(c.ARK, k.Bundle.Epoch, next, lim)
	if err != nil {
		return err
	}
	b := proto.Clone(k.Bundle).(*pb.KeyBundle)
	b.Login = slot
	req := &pb.PutKeysRequest{ExpectedVersion: k.Version, Bundle: b}
	fill(req, slot.AuthPub)
	return c.raw(ctx, http.MethodPut, "/v1/keys", req, &pb.PutKeysResponse{}, true, nil)
}

// ChangePassword replaces the password (§7.6) after checking the current one locally.
func (c *Client) ChangePassword(ctx context.Context, current, next string, lim RecoveryLimits) error {
	k, err := c.KeyBundle(ctx)
	if err != nil {
		return err
	}
	lk, err := currentLogin(k.Bundle, current)
	if err != nil {
		return err
	}
	return c.setPassword(ctx, k, next, lim, func(req *pb.PutKeysRequest, newPub []byte) {
		req.LoginChangeSig = ed25519.Sign(lk.AuthPriv, synccrypto.LoginChangeMessage(c.ServerID, c.AccountID, newPub))
	})
}

// ResetPassword sets a new password with the recovery key instead of the current password (§7.6).
func (c *Client) ResetPassword(ctx context.Context, recoveryKey, next string, lim RecoveryLimits) error {
	k, err := c.KeyBundle(ctx)
	if err != nil {
		return err
	}
	rk, err := currentRecovery(k.Bundle, recoveryKey)
	if err != nil {
		return err
	}
	return c.setPassword(ctx, k, next, lim, func(req *pb.PutKeysRequest, newPub []byte) {
		req.RecoveryChangeSig = ed25519.Sign(rk.AuthPriv, synccrypto.LoginResetMessage(c.ServerID, c.AccountID, newPub))
	})
}

// EnrollRecoveryByUsername enrolls a device with username + recovery key (§7.3).
func EnrollRecoveryByUsername(ctx context.Context, base, username, recoveryKey, name, platform string) (*Client, error) {
	user, err := synccrypto.NormalizeUsername(username)
	if err != nil {
		return nil, err
	}
	info, err := Info(ctx, base)
	if err != nil {
		return nil, err
	}
	hc := defaultHTTP()
	var params pb.RecoveryParams
	if err := doRequest(ctx, hc, base, http.MethodGet, "/v1/recovery/params?username="+url.QueryEscape(user), nil, &params, nil); err != nil {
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
	if err := doRequest(ctx, hc, base, http.MethodPost, "/v1/enroll/recovery/challenge", &pb.RecoveryChallengeRequest{Username: user}, &ch, nil); err != nil {
		return nil, err
	}
	keys := NewDeviceKeys()
	msg := synccrypto.RecoveryEnrollUsernameMessage(info.ServerId, user, ch.Challenge, keys.SignPub(), keys.BoxPub[:])
	req := &pb.EnrollRecoveryRequest{Username: user, Challenge: ch.Challenge, Device: keys.info(name, platform), Signature: ed25519.Sign(rk.AuthPriv, msg)}
	var resp pb.EnrollResponse
	if err := doRequest(ctx, hc, base, http.MethodPost, "/v1/enroll/recovery", req, &resp, nil); err != nil {
		return nil, err
	}
	c := &Client{BaseURL: base, Keys: keys, ServerID: info.ServerId, AccountID: resp.AccountId, DeviceID: resp.DeviceId, Username: resp.Username}
	if err := c.loadKeys(ctx, func(b *pb.KeyBundle) ([]byte, error) {
		return synccrypto.UnwrapKey(rk.WrapKey, b.Recovery.WrappedArk, synccrypto.RecoveryWrapLabel, b.Epoch)
	}); err != nil {
		return nil, err
	}
	return c, nil
}

// ForgotPassword is "I forgot my password" on a new device: enroll with username + recovery key, then
// set a new password.
func ForgotPassword(ctx context.Context, base, username, recoveryKey, newPassword, name, platform string, lim RecoveryLimits) (*Client, error) {
	c, err := EnrollRecoveryByUsername(ctx, base, username, recoveryKey, name, platform)
	if err != nil {
		return nil, err
	}
	if err := c.ResetPassword(ctx, recoveryKey, newPassword, lim); err != nil {
		return nil, err
	}
	return c, nil
}

// DeleteAccount deletes the account and everything on the server (§7.7), after checking the password.
func (c *Client) DeleteAccount(ctx context.Context, password string) error {
	k, err := c.KeyBundle(ctx)
	if err != nil {
		return err
	}
	lk, err := currentLogin(k.Bundle, password)
	if err != nil {
		return err
	}
	sig := ed25519.Sign(lk.AuthPriv, synccrypto.AccountDeleteMessage(c.ServerID, c.AccountID))
	return c.raw(ctx, http.MethodDelete, "/v1/account", &pb.DeleteAccountRequest{Signature: sig}, &pb.DeleteAccountResponse{}, true, nil)
}

// DeleteAccountWithRecoveryKey does the same with the recovery key.
func (c *Client) DeleteAccountWithRecoveryKey(ctx context.Context, recoveryKey string) error {
	k, err := c.KeyBundle(ctx)
	if err != nil {
		return err
	}
	rk, err := currentRecovery(k.Bundle, recoveryKey)
	if err != nil {
		return err
	}
	sig := ed25519.Sign(rk.AuthPriv, synccrypto.AccountDeleteMessage(c.ServerID, c.AccountID))
	return c.raw(ctx, http.MethodDelete, "/v1/account", &pb.DeleteAccountRequest{RecoverySignature: sig}, &pb.DeleteAccountResponse{}, true, nil)
}
