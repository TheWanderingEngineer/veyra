package main

import (
	"bytes"
	"context"
	"encoding/hex"
	"errors"
	"fmt"
	"time"

	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/syncclient"
	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/synccrypto"
	pb "github.com/TheWanderingEngineer/veyra/server/veyra-sync/syncpb"
)

// accountSmoke runs the username/password flows against a real server with the production Argon2id
// limits: register → sign in on a second device → sync records (settings_<sid> under the ARK,
// passwords_<sid> under the vault key) → change password → old password refused → forgot password
// (recovery key by username) → delete the account → sign-in refused. The throwaway account is deleted
// at the end (and on failure, if possible).
func accountSmoke(ctx context.Context, server, username string) (err error) {
	if username == "" {
		username = "veyratest-" + hex.EncodeToString(synccrypto.Random(4))
	}
	pw := func() string { return "Vt-" + hex.EncodeToString(synccrypto.Random(12)) }
	pw1, pw2, pw3 := pw(), pw(), pw()
	lim := syncclient.ModerateLimits
	fmt.Println("account smoke test against", server, "with throwaway user", username)

	t := time.Now()
	info, err := syncclient.Info(ctx, server)
	if err != nil {
		return fmt.Errorf("info: %w", err)
	}
	step("GET /v1/info (server "+info.ServerVersion+", registration "+info.Registration+")", t)

	t = time.Now()
	a, setup, err := syncclient.Register(ctx, server, username, pw1, "smoke-A", "linux-x64", lim, "")
	if err != nil {
		return fmt.Errorf("register: %w", err)
	}
	if _, err := a.Token(ctx); err != nil {
		return fmt.Errorf("auth A: %w", err)
	}
	step("register "+username+" (Argon2id moderate ×2) + auth", t)
	deleted := false
	defer func() {
		if !deleted {
			if derr := a.DeleteAccountWithRecoveryKey(context.Background(), setup.RecoveryKey); derr != nil {
				fmt.Printf("\ncleanup failed (%v): run `veyra-sync admin delete-account %s` on the server\n", derr, username)
			} else {
				fmt.Println("\nthrowaway account deleted after the failure")
			}
		}
	}()

	t = time.Now()
	b, err := syncclient.SignIn(ctx, server, username, pw1, "smoke-B", "linux-x64")
	if err != nil {
		return fmt.Errorf("sign in B: %w", err)
	}
	if !bytes.Equal(a.ARK, b.ARK) || !bytes.Equal(a.VaultKey, b.VaultKey) {
		return errors.New("B got other keys")
	}
	step("sign in on device B with username + password", t)

	t = time.Now()
	const sid = "smoketst"
	ra := syncclient.NewSettingsReplica(a)
	ra.Coll = "settings_" + sid
	ra.Set("smoke.key", `"value"`)
	if err := ra.Sync(ctx); err != nil {
		return fmt.Errorf("A sync: %w", err)
	}
	pwColl := "passwords_" + sid
	entry := hex.EncodeToString(synccrypto.Random(16))
	rec := &pb.PlainRecord{Schema: 1, Hlc: uint64(time.Now().UnixMilli()) << 16, DeviceId: a.DeviceID, Body: &pb.PlainRecord_Password{Password: &pb.PasswordEntry{
		Origin: "https://example.org", Username: "smoke", EntryId: entry, Password: &pb.LwwString{Value: "not-a-real-password"},
	}}}
	op, err := a.WriteOp(pwColl, entry, 0, rec, 0)
	if err != nil {
		return err
	}
	if _, err := a.Batch(ctx, pwColl, []*pb.WriteOp{op}); err != nil {
		return fmt.Errorf("password write: %w", err)
	}
	rb := syncclient.NewSettingsReplica(b)
	rb.Coll = "settings_" + sid
	if err := rb.Sync(ctx); err != nil || rb.Snapshot()["smoke.key"] != `"value"` {
		return fmt.Errorf("B settings: %v %v", rb.Snapshot(), err)
	}
	chg, err := b.Changes(ctx, pwColl, 0, 0)
	if err != nil || len(chg.Records) != 1 {
		return fmt.Errorf("B password changes: %v", err)
	}
	if pr, err := b.Decrypt(pwColl, chg.Records[0]); err != nil || pr.GetPassword().GetEntryId() != entry {
		return fmt.Errorf("B password record: %v", err)
	}
	step("sync settings_"+sid+" (ARK) and "+pwColl+" (vault key) A → B", t)

	t = time.Now()
	if err := b.ChangePassword(ctx, pw1, pw2, lim); err != nil {
		return fmt.Errorf("change password: %w", err)
	}
	step("change password on B (login_change_sig)", t)

	t = time.Now()
	if _, err := syncclient.SignIn(ctx, server, username, pw1, "smoke-old", "linux-x64"); !syncclient.IsCode(err, "login_failed") {
		return fmt.Errorf("old password: want login_failed, got %v", err)
	}
	step("old password refused (401 login_failed)", t)

	t = time.Now()
	c, err := syncclient.ForgotPassword(ctx, server, username, setup.RecoveryKey, pw3, "smoke-C", "linux-x64", lim)
	if err != nil {
		return fmt.Errorf("forgot password: %w", err)
	}
	if !bytes.Equal(c.ARK, a.ARK) {
		return errors.New("recovered device has another key")
	}
	if _, err := syncclient.SignIn(ctx, server, username, pw3, "smoke-D", "linux-x64"); err != nil {
		return fmt.Errorf("sign in after reset: %w", err)
	}
	step("forgot password: recovery key by username, reset, sign in with the new one", t)

	t = time.Now()
	if err := a.DeleteAccount(ctx, pw3); err != nil {
		return fmt.Errorf("delete account: %w", err)
	}
	deleted = true
	if _, err := syncclient.SignIn(ctx, server, username, pw3, "smoke-E", "linux-x64"); !syncclient.IsCode(err, "login_failed") {
		return fmt.Errorf("sign in after delete: want login_failed, got %v", err)
	}
	step("delete account (login signature); sign-in refused afterwards", t)
	fmt.Println("PASS")
	return nil
}
