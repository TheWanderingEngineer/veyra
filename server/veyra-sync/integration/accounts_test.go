package integration

import (
	"bytes"
	"context"
	"crypto/ed25519"
	"errors"
	"io"
	"net/http"
	"testing"
	"time"

	"google.golang.org/protobuf/proto"

	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/internal/server"
	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/syncclient"
	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/synccrypto"
	pb "github.com/TheWanderingEngineer/veyra/server/veyra-sync/syncpb"
)

// Accounts with username and password (SYNC_PROTOCOL §7.0, §7.3 by username, §7.5–§7.7).

const (
	pw1 = "first Password 123"
	pw2 = "second Password 456"
	pw3 = "third Password 789"
	sid = "k7q29xmd" // a profile sync ID
)

// newAccountsHarness lifts the per-address limit on anonymous requests: these tests sign in many
// times from 127.0.0.1 (each sign-in is 6 anonymous requests).
func newAccountsHarness(t *testing.T, tweak func(*server.Config)) *harness {
	return newHarness(t, func(c *server.Config) {
		c.AnonBurst = 100000
		if tweak != nil {
			tweak(c)
		}
	})
}

// apiCall sends one protobuf request with any method and an optional bearer token.
func apiCall(method, url, token string, req, resp proto.Message) error {
	var body io.Reader
	if req != nil {
		b, _ := proto.Marshal(req)
		body = bytes.NewReader(b)
	}
	r, _ := http.NewRequest(method, url, body)
	r.Header.Set("Content-Type", "application/x-protobuf")
	if token != "" {
		r.Header.Set("Authorization", "Bearer "+token)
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
		return &syncclient.APIError{Status: res.StatusCode, Code: e.Code, Message: e.Message, RetryAfter: int(e.RetryAfterSeconds)}
	}
	if resp != nil {
		return proto.Unmarshal(b, resp)
	}
	return nil
}

func (h *harness) register(user, pw string) (*syncclient.Client, *syncclient.Setup) {
	h.t.Helper()
	c, s, err := syncclient.Register(ctx(h.t), h.ts.URL, user, pw, "PC", "windows-x64", testLimits, "")
	if err != nil {
		h.t.Fatal(err)
	}
	return c, s
}

func passwordRecord(c *syncclient.Client, entryID, password string, hlc uint64) *pb.PlainRecord {
	return &pb.PlainRecord{Schema: 1, Hlc: hlc, DeviceId: c.DeviceID, Body: &pb.PlainRecord_Password{Password: &pb.PasswordEntry{
		Origin: "https://example.org", Username: "alice", EntryId: entryID, CreatedMs: 1764158400000,
		Password: &pb.LwwString{Value: password, Hlc: hlc, DeviceId: c.DeviceID},
	}}}
}

func TestAccountLifecycle(t *testing.T) {
	h := newAccountsHarness(t, nil)
	cx := ctx(t)

	// Register (7.0).
	a, setup := h.register("Alice.Test", pw1)
	if a.Username != "alice.test" || setup.Username != "alice.test" || setup.RecoveryKey == "" || len(a.VaultKey) != 32 {
		t.Fatalf("register: %q %+v", a.Username, setup)
	}
	ds, err := a.Devices(cx)
	if err != nil || len(ds) != 1 || ds[0].EnrolledVia != "register" {
		t.Fatalf("devices: %v %v", ds, err)
	}
	if unv, _ := a.VerifyDevices(cx); len(unv) != 0 {
		t.Fatalf("own certificate: %v", unv)
	}
	var tr pb.TokenResponse
	ch := &pb.ChallengeResponse{}
	if err := apiCall(http.MethodPost, h.ts.URL+"/v1/auth/challenge", "", &pb.ChallengeRequest{DeviceId: a.DeviceID}, ch); err != nil {
		t.Fatal(err)
	}
	sig := ed25519.Sign(a.Keys.SignPriv, synccrypto.AuthMessage(a.ServerID, a.DeviceID, ch.Challenge))
	if err := apiCall(http.MethodPost, h.ts.URL+"/v1/auth/token", "", &pb.TokenRequest{DeviceId: a.DeviceID, Challenge: ch.Challenge, Signature: sig}, &tr); err != nil || tr.Username != "alice.test" {
		t.Fatalf("token response username %q: %v", tr.Username, err)
	}
	// The same username again: 409.
	if _, _, err := syncclient.Register(cx, h.ts.URL, "alice.test", pw2, "X", "y", testLimits, ""); !syncclient.IsCode(err, "username_taken") {
		t.Fatalf("duplicate username: %v", err)
	}

	// Sign in on a second device (7.5): same ARK and vault key, no setup token, no pairing.
	b, err := syncclient.SignIn(cx, h.ts.URL, "ALICE.test", pw1, "MacBook", "macos-arm64")
	if err != nil {
		t.Fatal(err)
	}
	if !bytes.Equal(a.ARK, b.ARK) || !bytes.Equal(a.VaultKey, b.VaultKey) || a.AccountID != b.AccountID || b.Username != "alice.test" {
		t.Fatal("signed-in device has other keys")
	}
	if unv, _ := a.VerifyDevices(cx); len(unv) != 0 {
		t.Fatalf("signed-in device unverified: %v", unv)
	}
	evs, err := b.Events(cx)
	if err != nil {
		t.Fatal(err)
	}
	if ev := <-evs; ev.Name != "hello" {
		t.Fatalf("first event %v", ev)
	}

	// Sync records in per-profile collections: settings (ARK keys), passwords (vault key), profiles.
	ra := syncclient.NewSettingsReplica(a)
	ra.Coll = "settings_" + sid
	ra.Set("appearance.theme", `"dark"`)
	if err := ra.Sync(cx); err != nil {
		t.Fatal(err)
	}
	rb := syncclient.NewSettingsReplica(b)
	rb.Coll = "settings_" + sid
	if err := rb.Sync(cx); err != nil {
		t.Fatal(err)
	}
	if got := rb.Snapshot(); got["appearance.theme"] != `"dark"` {
		t.Fatalf("B sees %v", got)
	}
	pwColl := "passwords_" + sid
	op, err := a.WriteOp(pwColl, "00112233445566778899aabbccddeeff", 0, passwordRecord(a, "00112233445566778899aabbccddeeff", "s3cret-pw", 5<<16), 0)
	if err != nil {
		t.Fatal(err)
	}
	prof := &pb.PlainRecord{Schema: 1, Hlc: 6 << 16, DeviceId: a.DeviceID, Body: &pb.PlainRecord_Profile{Profile: &pb.SyncProfile{SyncId: sid, Name: &pb.LwwString{Value: "Work"}, CreatedMs: 1}}}
	pop, err := a.WriteOp("profiles", sid, 0, prof, 0)
	if err != nil {
		t.Fatal(err)
	}
	if _, err := a.Batch(cx, pwColl, []*pb.WriteOp{op}); err != nil {
		t.Fatal(err)
	}
	if _, err := a.Batch(cx, "profiles", []*pb.WriteOp{pop}); err != nil {
		t.Fatal(err)
	}
	chg, err := b.Changes(cx, pwColl, 0, 0)
	if err != nil || len(chg.Records) != 1 {
		t.Fatalf("password changes: %v %v", chg, err)
	}
	pr, err := b.Decrypt(pwColl, chg.Records[0])
	if err != nil || pr.GetPassword().GetPassword().GetValue() != "s3cret-pw" || pr.GetPassword().GetEntryId() != "00112233445566778899aabbccddeeff" {
		t.Fatalf("password record: %v %v", pr, err)
	}
	// The password collection is keyed by the vault key, not the ARK.
	wrong := &syncclient.Client{ARK: b.ARK, VaultKey: b.ARK, Epoch: b.Epoch}
	if _, err := wrong.Decrypt(pwColl, chg.Records[0]); err == nil {
		t.Fatal("password record opened with the ARK")
	}
	chg, err = b.Changes(cx, "profiles", 0, 0)
	if err != nil || len(chg.Records) != 1 {
		t.Fatalf("profiles: %v", err)
	}
	if pr, err := b.Decrypt("profiles", chg.Records[0]); err != nil || pr.GetProfile().GetName().GetValue() != "Work" {
		t.Fatalf("profile record: %v %v", pr, err)
	}

	// Change password on B (7.6); a wrong current password is caught before anything is sent.
	if err := a.ChangePassword(cx, "not the Password 1", pw2, testLimits); !errors.Is(err, syncclient.ErrWrongPassword) {
		t.Fatalf("wrong current password: %v", err)
	}
	if err := b.ChangePassword(cx, pw1, pw2, testLimits); err != nil {
		t.Fatal(err)
	}
	if _, err := syncclient.SignIn(cx, h.ts.URL, "alice.test", pw1, "Old", "x"); !syncclient.IsCode(err, "login_failed") {
		t.Fatalf("old password still works: %v", err)
	}
	c, err := syncclient.SignIn(cx, h.ts.URL, "alice.test", pw2, "Tablet", "android")
	if err != nil || !bytes.Equal(c.ARK, a.ARK) {
		t.Fatalf("new password: %v", err)
	}
	// Devices keep working after the change; A still holds the ARK.
	if err := a.CheckKey(cx); err != nil {
		t.Fatal(err)
	}

	// Forgot password (7.3 by username + 7.6 reset with the recovery key).
	d, err := syncclient.ForgotPassword(cx, h.ts.URL, "alice.test", setup.RecoveryKey, pw3, "Phone", "android", testLimits)
	if err != nil {
		t.Fatal(err)
	}
	if !bytes.Equal(d.ARK, a.ARK) || !bytes.Equal(d.VaultKey, a.VaultKey) {
		t.Fatal("recovered device has other keys")
	}
	if _, err := syncclient.SignIn(cx, h.ts.URL, "alice.test", pw2, "Old", "x"); !syncclient.IsCode(err, "login_failed") {
		t.Fatalf("password before reset still works: %v", err)
	}
	if _, err := syncclient.SignIn(cx, h.ts.URL, "alice.test", pw3, "New", "x"); err != nil {
		t.Fatal(err)
	}
	ds, _ = a.Devices(cx)
	vias := map[string]int{}
	for _, dv := range ds {
		vias[dv.EnrolledVia]++
	}
	if vias["register"] != 1 || vias["login"] != 3 || vias["recovery"] != 1 {
		t.Fatalf("enrolled_via: %v", vias)
	}

	// Delete the account (7.7): a forged signature is refused, the real one deletes everything.
	tok, _ := a.Token(cx)
	if err := apiCall(http.MethodDelete, h.ts.URL+"/v1/account", tok, &pb.DeleteAccountRequest{Signature: make([]byte, 64)}, nil); !syncclient.IsCode(err, "bad_signature") {
		t.Fatalf("forged delete: %v", err)
	}
	if err := apiCall(http.MethodDelete, h.ts.URL+"/v1/account", tok, &pb.DeleteAccountRequest{}, nil); !syncclient.IsCode(err, "bad_signature") {
		t.Fatalf("unsigned delete: %v", err)
	}
	if err := a.DeleteAccount(cx, pw2); !errors.Is(err, syncclient.ErrWrongPassword) {
		t.Fatalf("delete with old password: %v", err)
	}
	if err := a.DeleteAccount(cx, pw3); err != nil {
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
			gotRevoked = gotRevoked || ev.Name == "revoked"
		case <-timeout:
			t.Fatal("event stream did not end after account deletion")
		}
	}
	if !gotRevoked {
		t.Fatal("no revoked event")
	}
	if _, err := b.Collections(cx); !syncclient.IsCode(err, "unauthorized") {
		t.Fatalf("deleted account still answers: %v", err)
	}
	if _, err := syncclient.SignIn(cx, h.ts.URL, "alice.test", pw3, "After", "x"); !syncclient.IsCode(err, "login_failed") {
		t.Fatalf("sign in after delete: %v", err)
	}
	accs, _ := h.st.Accounts(context.Background())
	if len(accs) != 0 {
		t.Fatalf("accounts left: %v", accs)
	}
	// The username is free again.
	if _, _, err := syncclient.Register(cx, h.ts.URL, "alice.test", pw1, "PC", "windows-x64", testLimits, ""); err != nil {
		t.Fatalf("re-register: %v", err)
	}
}

func TestLoginEnumerationResistance(t *testing.T) {
	h := newAccountsHarness(t, nil)
	cx := ctx(t)
	a, setup := h.register("known.user", pw1)

	// Unknown usernames get deterministic fake parameters in the same shape.
	p1, err := syncclient.GetLoginParams(cx, h.ts.URL, "nobody.here")
	if err != nil {
		t.Fatal(err)
	}
	p2, _ := syncclient.GetLoginParams(cx, h.ts.URL, "nobody.here")
	p3, _ := syncclient.GetLoginParams(cx, h.ts.URL, "nobody.else")
	if p1.Kdf != 1 || p1.Opslimit != synccrypto.LoginOpsLimit || p1.Memlimit != synccrypto.LoginMemLimit || len(p1.Salt) != 16 {
		t.Fatalf("fake params %v", p1)
	}
	if !bytes.Equal(p1.Salt, p2.Salt) || bytes.Equal(p1.Salt, p3.Salt) {
		t.Fatal("fake salt not deterministic per username")
	}
	var rp pb.RecoveryParams
	if err := apiCall(http.MethodGet, h.ts.URL+"/v1/recovery/params?username=nobody.here", "", nil, &rp); err != nil || len(rp.Salt) != 16 || bytes.Equal(rp.Salt, p1.Salt) {
		t.Fatalf("fake recovery params %v %v", &rp, err)
	}
	known, _ := syncclient.GetLoginParams(cx, h.ts.URL, "known.user")
	kb, _ := a.KeyBundle(cx)
	if !bytes.Equal(known.Salt, kb.Bundle.Login.Salt) {
		t.Fatal("real login salt not served")
	}

	// The fake salt survives a restart (the secret is in the database).
	secret := h.st.Secret()
	st2, err := reopen(h.dbPath)
	if err != nil {
		t.Fatal(err)
	}
	if !bytes.Equal(st2.Secret(), secret) || len(secret) != 32 {
		t.Fatal("server secret not persisted")
	}
	st2.Close()

	// Wrong password and unknown username: the same error, code and message.
	_, errWrong := syncclient.SignIn(cx, h.ts.URL, "known.user", "wrong Password 000", "x", "y")
	_, errUnknown := syncclient.SignIn(cx, h.ts.URL, "nobody.here", "wrong Password 000", "x", "y")
	var e1, e2 *syncclient.APIError
	if !errors.As(errWrong, &e1) || !errors.As(errUnknown, &e2) || *e1 != *e2 || e1.Code != "login_failed" || e1.Status != 401 {
		t.Fatalf("errors differ: %v / %v", errWrong, errUnknown)
	}
	// Recovery by username: wrong key and unknown username look the same too.
	_, errWrong = syncclient.EnrollRecoveryByUsername(cx, h.ts.URL, "known.user", synccrypto.NewRecoveryKey(), "x", "y")
	_, errUnknown = syncclient.EnrollRecoveryByUsername(cx, h.ts.URL, "nobody.here", setup.RecoveryKey, "x", "y")
	if !errors.As(errWrong, &e1) || !errors.As(errUnknown, &e2) || *e1 != *e2 || e1.Code != "bad_signature" {
		t.Fatalf("recovery errors differ: %v / %v", errWrong, errUnknown)
	}
	// Malformed usernames are 400 everywhere (they cannot exist).
	if _, err := syncclient.GetLoginParams(cx, h.ts.URL, "x"); !syncclient.IsCode(err, "invalid_username") {
		t.Fatalf("short username: %v", err)
	}
	if err := apiCall(http.MethodPost, h.ts.URL+"/v1/enroll/login/challenge", "", &pb.LoginChallengeRequest{Username: "Upper.Case"}, &pb.ChallengeResponse{}); !syncclient.IsCode(err, "invalid_username") {
		t.Fatalf("uppercase username: %v", err)
	}
}

func TestLoginRateLimits(t *testing.T) {
	h := newAccountsHarness(t, func(c *server.Config) {
		c.LoginFailPerUser = 3
		c.LoginFailPerAddr = 6
		c.RegisterPerAddr = 3
	})
	cx := ctx(t)
	h.register("victim", pw1)
	for i := 0; i < 3; i++ {
		if _, err := syncclient.SignIn(cx, h.ts.URL, "victim", "wrong Password 000", "x", "y"); !syncclient.IsCode(err, "login_failed") {
			t.Fatalf("attempt %d: %v", i, err)
		}
	}
	// Locked: even the right password waits (per username), with Retry-After.
	_, err := syncclient.SignIn(cx, h.ts.URL, "victim", pw1, "x", "y")
	var ae *syncclient.APIError
	if !errors.As(err, &ae) || ae.Code != "locked_out" || ae.Status != 429 || ae.RetryAfter < 1 {
		t.Fatalf("expected lockout: %v", err)
	}
	// Recovery by username shares the per-username counter.
	if _, err := syncclient.EnrollRecoveryByUsername(cx, h.ts.URL, "victim", synccrypto.NewRecoveryKey(), "x", "y"); !syncclient.IsCode(err, "locked_out") {
		t.Fatalf("recovery during lockout: %v", err)
	}
	// Per address: 3 more failures on other usernames reach 6 for this address.
	for i, u := range []string{"other1", "other2", "other3"} {
		if _, err := syncclient.SignIn(cx, h.ts.URL, u, "wrong Password 000", "x", "y"); !syncclient.IsCode(err, "login_failed") {
			t.Fatalf("other %d: %v", i, err)
		}
	}
	if _, err := syncclient.SignIn(cx, h.ts.URL, "fresh.name", "wrong Password 000", "x", "y"); !syncclient.IsCode(err, "locked_out") {
		t.Fatalf("expected address lockout: %v", err)
	}
	// After the window everything works again, and success clears the username's counter.
	h.clock.Advance(16 * time.Minute)
	if _, err := syncclient.SignIn(cx, h.ts.URL, "victim", pw1, "x", "y"); err != nil {
		t.Fatalf("after the window: %v", err)
	}

	// Registrations per address (2 more fit after "victim"; username_taken counts too).
	h.register("second", pw1)
	if _, _, err := syncclient.Register(cx, h.ts.URL, "second", pw1, "x", "y", testLimits, ""); !syncclient.IsCode(err, "username_taken") {
		t.Fatalf("taken: %v", err)
	}
	if _, _, err := syncclient.Register(cx, h.ts.URL, "third", pw1, "x", "y", testLimits, ""); !syncclient.IsCode(err, "rate_limited") {
		t.Fatalf("expected registration limit: %v", err)
	}
}

func TestRegistrationModesAndValidation(t *testing.T) {
	cx := ctx(t)
	closed := newAccountsHarness(t, func(c *server.Config) { c.Registration = server.RegistrationClosed })
	if _, _, err := syncclient.Register(cx, closed.ts.URL, "someone", pw1, "x", "y", testLimits, ""); !syncclient.IsCode(err, "registration_closed") {
		t.Fatalf("closed: %v", err)
	}
	info, _ := syncclient.Info(cx, closed.ts.URL)
	if info.Registration != "closed" || info.Limits.MaxCollections != 256 {
		t.Fatalf("info: %v", info)
	}
	tokenH := newAccountsHarness(t, func(c *server.Config) { c.Registration = server.RegistrationToken })
	if _, _, err := syncclient.Register(cx, tokenH.ts.URL, "someone", pw1, "x", "y", testLimits, ""); !syncclient.IsCode(err, "unauthorized") {
		t.Fatalf("token mode without token: %v", err)
	}
	tok := tokenH.setupToken()
	if _, _, err := syncclient.Register(cx, tokenH.ts.URL, "someone", pw1, "x", "y", testLimits, tok); err != nil {
		t.Fatalf("token mode: %v", err)
	}
	if _, _, err := syncclient.Register(cx, tokenH.ts.URL, "someone.else", pw1, "x", "y", testLimits, tok); !syncclient.IsCode(err, "unauthorized") {
		t.Fatalf("token reused: %v", err)
	}

	// Request validation (raw requests: the reference client would refuse to send these).
	h := newAccountsHarness(t, nil)
	good := func() *pb.RegisterRequest {
		k := syncclient.NewDeviceKeys()
		ark := synccrypto.Random(32)
		slot := func(label string) *pb.RecoveryWrap {
			w, _ := synccrypto.WrapKey(synccrypto.Random(32), ark, label, 1, nil)
			pub, _, _ := ed25519.GenerateKey(nil)
			return &pb.RecoveryWrap{Kdf: 1, Opslimit: 3, Memlimit: 1 << 28, Salt: synccrypto.Random(16), WrappedArk: w, AuthPub: pub}
		}
		vw, _ := synccrypto.WrapKey(synccrypto.VaultWrapKey(ark), synccrypto.Random(32), synccrypto.VaultWrapLabel, 1, nil)
		return &pb.RegisterRequest{Username: "valid.name", Device: &pb.DeviceInfo{Name: "d", Platform: "p", SignPub: k.SignPub(), BoxPub: k.BoxPub[:]},
			Bundle: &pb.KeyBundle{Epoch: 1, Recovery: slot(synccrypto.RecoveryWrapLabel), Login: slot(synccrypto.LoginWrapLabel), KeyCheck: synccrypto.KeyCheck(ark), VaultWrap: vw},
			Cert:   synccrypto.DeviceCert(ark, k.SignPub(), k.BoxPub[:])}
	}
	url := h.ts.URL + "/v1/accounts/register"
	for name, tc := range map[string]struct {
		mut  func(*pb.RegisterRequest)
		code string
	}{
		"uppercase":      {func(r *pb.RegisterRequest) { r.Username = "Valid.Name" }, "invalid_username"},
		"too long":       {func(r *pb.RegisterRequest) { r.Username = "a234567890123456789012345678901234" }, "invalid_username"},
		"no login":       {func(r *pb.RegisterRequest) { r.Bundle.Login = nil }, "bad_request"},
		"no vault":       {func(r *pb.RegisterRequest) { r.Bundle.VaultWrap = nil }, "bad_request"},
		"no cert":        {func(r *pb.RegisterRequest) { r.Cert = nil }, "bad_request"},
		"short salt":     {func(r *pb.RegisterRequest) { r.Bundle.Login.Salt = r.Bundle.Login.Salt[:8] }, "bad_request"},
		"same auth keys": {func(r *pb.RegisterRequest) { r.Bundle.Login.AuthPub = r.Bundle.Recovery.AuthPub }, "bad_request"},
		"huge memlimit":  {func(r *pb.RegisterRequest) { r.Bundle.Login.Memlimit = 8 << 30 }, "bad_request"},
	} {
		r := good()
		tc.mut(r)
		if err := apiCall(http.MethodPost, url, "", r, &pb.EnrollResponse{}); !syncclient.IsCode(err, tc.code) {
			t.Errorf("%s: %v (want %s)", name, err, tc.code)
		}
	}
	var resp pb.EnrollResponse
	if err := apiCall(http.MethodPost, url, "", good(), &resp); err != nil || resp.Username != "valid.name" {
		t.Fatalf("valid raw registration: %v", err)
	}
}

func TestSignatureMisuse(t *testing.T) {
	h := newAccountsHarness(t, nil)
	cx := ctx(t)
	a, setup := h.register("mallory.target", pw1)
	other, _ := h.register("other.account", pw1)
	info, _ := syncclient.Info(cx, h.ts.URL)
	p, _ := syncclient.GetLoginParams(cx, h.ts.URL, "mallory.target")
	lk, err := synccrypto.DeriveLogin(pw1, p.Salt, p.Opslimit, p.Memlimit)
	if err != nil {
		t.Fatal(err)
	}
	challenge := func(user string) []byte {
		var ch pb.ChallengeResponse
		if err := apiCall(http.MethodPost, h.ts.URL+"/v1/enroll/login/challenge", "", &pb.LoginChallengeRequest{Username: user}, &ch); err != nil {
			t.Fatal(err)
		}
		return ch.Challenge
	}
	enroll := func(user string, ch []byte, signed, sent *syncclient.DeviceKeys) error {
		msg := synccrypto.LoginEnrollMessage(info.ServerId, user, ch, signed.SignPub(), signed.BoxPub[:])
		req := &pb.EnrollLoginRequest{Username: user, Challenge: ch, Signature: ed25519.Sign(lk.AuthPriv, msg),
			Device: &pb.DeviceInfo{Name: "d", Platform: "p", SignPub: sent.SignPub(), BoxPub: sent.BoxPub[:]}}
		return apiCall(http.MethodPost, h.ts.URL+"/v1/enroll/login", "", req, &pb.EnrollResponse{})
	}
	k1, k2 := syncclient.NewDeviceKeys(), syncclient.NewDeviceKeys()
	// A signature for one device's keys cannot enroll other keys (a relaying attacker's substitution).
	if err := enroll("mallory.target", challenge("mallory.target"), k1, k2); !syncclient.IsCode(err, "login_failed") {
		t.Fatalf("substituted device keys: %v", err)
	}
	// A challenge issued for another username does not work.
	if err := enroll("mallory.target", challenge("other.account"), k1, k1); !syncclient.IsCode(err, "login_failed") {
		t.Fatalf("challenge of another username: %v", err)
	}
	// Challenges are single use.
	ch := challenge("mallory.target")
	if err := enroll("mallory.target", ch, k1, k1); err != nil {
		t.Fatalf("valid enrollment: %v", err)
	}
	if err := enroll("mallory.target", ch, k2, k2); !syncclient.IsCode(err, "login_failed") {
		t.Fatalf("challenge reused: %v", err)
	}
	// Expired challenges fail.
	ch = challenge("mallory.target")
	h.clock.Advance(2 * time.Minute)
	if err := enroll("mallory.target", ch, k2, k2); !syncclient.IsCode(err, "login_failed") {
		t.Fatalf("expired challenge: %v", err)
	}
	// A recovery-enroll signature by account ID does not work on the username path (domain separation).
	rp := &pb.RecoveryParams{}
	_ = apiCall(http.MethodGet, h.ts.URL+"/v1/recovery/params?username=mallory.target", "", nil, rp)
	rk, _ := synccrypto.DeriveRecovery(setup.RecoveryKey, rp.Salt, rp.Opslimit, rp.Memlimit)
	var rch pb.ChallengeResponse
	_ = apiCall(http.MethodPost, h.ts.URL+"/v1/enroll/recovery/challenge", "", &pb.RecoveryChallengeRequest{Username: "mallory.target"}, &rch)
	k3 := syncclient.NewDeviceKeys()
	wrongDomain := synccrypto.RecoveryEnrollMessage(info.ServerId, a.AccountID, rch.Challenge, k3.SignPub(), k3.BoxPub[:])
	req := &pb.EnrollRecoveryRequest{Username: "mallory.target", Challenge: rch.Challenge, Signature: ed25519.Sign(rk.AuthPriv, wrongDomain),
		Device: &pb.DeviceInfo{Name: "d", Platform: "p", SignPub: k3.SignPub(), BoxPub: k3.BoxPub[:]}}
	if err := apiCall(http.MethodPost, h.ts.URL+"/v1/enroll/recovery", "", req, &pb.EnrollResponse{}); !syncclient.IsCode(err, "bad_signature") {
		t.Fatalf("account-id recovery signature on the username path: %v", err)
	}
	if err := apiCall(http.MethodPost, h.ts.URL+"/v1/enroll/recovery/challenge", "", &pb.RecoveryChallengeRequest{Username: "mallory.target", AccountId: a.AccountID}, &rch); !syncclient.IsCode(err, "invalid_username") {
		t.Fatalf("both username and account id: %v", err)
	}

	// PUT /v1/keys with a changed login slot (7.6).
	tok, _ := a.Token(cx)
	k, _ := a.KeyBundle(cx)
	newSalt := synccrypto.Random(16)
	newLK, _ := synccrypto.DeriveLogin(pw2, newSalt, 1, 64*1024)
	newSlot := func() *pb.KeyBundle {
		b := proto.Clone(k.Bundle).(*pb.KeyBundle)
		w, _ := synccrypto.WrapKey(newLK.WrapKey, a.ARK, synccrypto.LoginWrapLabel, b.Epoch, nil)
		b.Login = &pb.RecoveryWrap{Kdf: 1, Opslimit: 1, Memlimit: 64 * 1024, Salt: newSalt, WrappedArk: w, AuthPub: newLK.AuthPub}
		return b
	}
	put := func(req *pb.PutKeysRequest) error {
		return apiCall(http.MethodPut, h.ts.URL+"/v1/keys", tok, req, &pb.PutKeysResponse{})
	}
	nb := newSlot()
	np := nb.Login.AuthPub
	for name, tc := range map[string]struct {
		req  *pb.PutKeysRequest
		code string
	}{
		"no signature":       {&pb.PutKeysRequest{ExpectedVersion: k.Version, Bundle: nb}, "forbidden"},
		"self-signed":        {&pb.PutKeysRequest{ExpectedVersion: k.Version, Bundle: nb, LoginChangeSig: ed25519.Sign(newLK.AuthPriv, synccrypto.LoginChangeMessage(info.ServerId, a.AccountID, np))}, "forbidden"},
		"other account":      {&pb.PutKeysRequest{ExpectedVersion: k.Version, Bundle: nb, LoginChangeSig: ed25519.Sign(lk.AuthPriv, synccrypto.LoginChangeMessage(info.ServerId, other.AccountID, np))}, "forbidden"},
		"reset label, login": {&pb.PutKeysRequest{ExpectedVersion: k.Version, Bundle: nb, RecoveryChangeSig: ed25519.Sign(lk.AuthPriv, synccrypto.LoginResetMessage(info.ServerId, a.AccountID, np))}, "forbidden"},
		"change label, rec":  {&pb.PutKeysRequest{ExpectedVersion: k.Version, Bundle: nb, LoginChangeSig: ed25519.Sign(rk.AuthPriv, synccrypto.LoginChangeMessage(info.ServerId, a.AccountID, np))}, "forbidden"},
		"other new key":      {&pb.PutKeysRequest{ExpectedVersion: k.Version, Bundle: nb, LoginChangeSig: ed25519.Sign(lk.AuthPriv, synccrypto.LoginChangeMessage(info.ServerId, a.AccountID, lk.AuthPub))}, "forbidden"},
		"login removed":      {&pb.PutKeysRequest{ExpectedVersion: k.Version, Bundle: func() *pb.KeyBundle { b := proto.Clone(k.Bundle).(*pb.KeyBundle); b.Login = nil; return b }()}, "bad_request"},
		"stale version":      {&pb.PutKeysRequest{ExpectedVersion: k.Version - 1, Bundle: nb, LoginChangeSig: ed25519.Sign(lk.AuthPriv, synccrypto.LoginChangeMessage(info.ServerId, a.AccountID, np))}, "conflict"},
	} {
		if err := put(tc.req); !syncclient.IsCode(err, tc.code) {
			t.Errorf("%s: %v (want %s)", name, err, tc.code)
		}
	}
	// Same password slot with a re-wrapped ARK (what a rotation does): no signature needed.
	rew := proto.Clone(k.Bundle).(*pb.KeyBundle)
	lw, _ := synccrypto.UnwrapKey(lk.WrapKey, rew.Login.WrappedArk, synccrypto.LoginWrapLabel, rew.Epoch)
	rew.Login.WrappedArk, _ = synccrypto.WrapKey(lk.WrapKey, lw, synccrypto.LoginWrapLabel, rew.Epoch, nil)
	if err := put(&pb.PutKeysRequest{ExpectedVersion: k.Version, Bundle: rew}); err != nil {
		t.Fatalf("re-wrap without signature: %v", err)
	}
	// The valid change signature works (version moved on by one).
	if err := put(&pb.PutKeysRequest{ExpectedVersion: k.Version + 1, Bundle: nb, LoginChangeSig: ed25519.Sign(lk.AuthPriv, synccrypto.LoginChangeMessage(info.ServerId, a.AccountID, np))}); err != nil {
		t.Fatalf("valid change: %v", err)
	}
	if _, err := syncclient.SignIn(cx, h.ts.URL, "mallory.target", pw2, "x", "y"); err != nil {
		t.Fatalf("sign in with the new password: %v", err)
	}

	// Account deletion signed for another account is refused.
	sig := ed25519.Sign(newLK.AuthPriv, synccrypto.AccountDeleteMessage(info.ServerId, other.AccountID))
	if err := apiCall(http.MethodDelete, h.ts.URL+"/v1/account", tok, &pb.DeleteAccountRequest{Signature: sig}, nil); !syncclient.IsCode(err, "bad_signature") {
		t.Fatalf("delete signed for another account: %v", err)
	}
	// With the recovery key it works.
	if err := a.DeleteAccountWithRecoveryKey(cx, setup.RecoveryKey); err != nil {
		t.Fatal(err)
	}
	if _, err := other.Collections(cx); err != nil {
		t.Fatalf("other account affected: %v", err)
	}
}

func TestSetupTokenAccountHasNoLogin(t *testing.T) {
	h := newAccountsHarness(t, nil)
	cx := ctx(t)
	a, _ := h.firstDevice("PC")
	k, _ := a.KeyBundle(cx)
	lk, _ := synccrypto.DeriveLogin(pw1, synccrypto.Random(16), 1, 64*1024)
	b := proto.Clone(k.Bundle).(*pb.KeyBundle)
	w, _ := synccrypto.WrapKey(lk.WrapKey, a.ARK, synccrypto.LoginWrapLabel, b.Epoch, nil)
	b.Login = &pb.RecoveryWrap{Kdf: 1, Opslimit: 1, Memlimit: 64 * 1024, Salt: synccrypto.Random(16), WrappedArk: w, AuthPub: lk.AuthPub}
	tok, _ := a.Token(cx)
	if err := apiCall(http.MethodPut, h.ts.URL+"/v1/keys", tok, &pb.PutKeysRequest{ExpectedVersion: k.Version, Bundle: b}, &pb.PutKeysResponse{}); !syncclient.IsCode(err, "bad_request") {
		t.Fatalf("login added to a setup-token account: %v", err)
	}
	if a.Username != "" {
		t.Fatal("setup-token account has a username")
	}
}
