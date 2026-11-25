// Command veyra-sync-client is the reference test client: it runs the whole protocol against a real
// server (the deployed one over Tailscale, or a local one) with the client-side crypto of
// docs/SYNC_PROTOCOL.md.
//
//	veyra-sync-client info  --server URL
//	veyra-sync-client smoke --server URL --setup-token TOKEN
//
// smoke creates a throwaway account (A), pairs a second device (B), syncs encrypted records both ways,
// provokes a conflict, deletes a record, measures push-notification latency, revokes B, enrolls C with
// the recovery key and prints the account ID (delete it afterwards with `veyra-sync admin
// delete-account <id>` on the server).
package main

import (
	"context"
	"flag"
	"fmt"
	"os"
	"sort"
	"time"

	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/syncclient"
	pb "github.com/TheWanderingEngineer/veyra/server/veyra-sync/syncpb"
)

func main() {
	if len(os.Args) < 2 {
		fmt.Fprintln(os.Stderr, "usage: veyra-sync-client info|smoke --server URL [--setup-token T]")
		os.Exit(2)
	}
	fs := flag.NewFlagSet(os.Args[1], flag.ExitOnError)
	server := fs.String("server", "http://100.74.232.97:8788", "server base URL")
	token := fs.String("setup-token", "", "setup token (smoke)")
	_ = fs.Parse(os.Args[2:])
	ctx, cancel := context.WithTimeout(context.Background(), 5*time.Minute)
	defer cancel()
	var err error
	switch os.Args[1] {
	case "info":
		var info *pb.ServerInfo
		info, err = syncclient.Info(ctx, *server)
		if err == nil {
			fmt.Printf("server id %s, version %s, protocols %v, limits %v\n", info.ServerId, info.ServerVersion, info.ProtocolVersions, info.Limits)
		}
	case "smoke":
		err = smoke(ctx, *server, *token)
	default:
		err = fmt.Errorf("unknown command %q", os.Args[1])
	}
	if err != nil {
		fmt.Fprintln(os.Stderr, "FAIL:", err)
		os.Exit(1)
	}
}

func step(name string, start time.Time) {
	fmt.Printf("  ok  %-58s %6.0f ms\n", name, float64(time.Since(start).Microseconds())/1000)
}

func smoke(ctx context.Context, server, setupToken string) error {
	if setupToken == "" {
		return fmt.Errorf("--setup-token required (veyra-sync admin setup-token)")
	}
	fmt.Println("smoke test against", server)
	t := time.Now()
	info, err := syncclient.Info(ctx, server)
	if err != nil {
		return fmt.Errorf("info: %w", err)
	}
	step("GET /v1/info (server "+info.ServerVersion+")", t)

	t = time.Now()
	a, setup, err := syncclient.EnrollFirst(ctx, server, setupToken, "smoke-A", "windows-x64", syncclient.ModerateLimits)
	if err != nil {
		return fmt.Errorf("enroll A: %w", err)
	}
	if _, err := a.Token(ctx); err != nil {
		return fmt.Errorf("auth A: %w", err)
	}
	step("enroll first device A (setup token, Argon2id moderate) + auth", t)
	defer fmt.Printf("\naccount %s (throwaway: delete with `veyra-sync admin delete-account %s`)\n", a.AccountID, a.AccountID)

	t = time.Now()
	in, err := a.StartPairing(ctx)
	if err != nil {
		return fmt.Errorf("start pairing: %w", err)
	}
	j, err := syncclient.JoinPairing(ctx, server, in.Code, "smoke-B", "macos-arm64")
	if err != nil {
		return fmt.Errorf("join: %w", err)
	}
	jsas := make(chan string, 1)
	jerr := make(chan error, 1)
	go func() {
		s, err := j.Exchange(ctx)
		jsas <- s
		jerr <- err
	}()
	isas, _, err := in.Exchange(ctx)
	if err != nil {
		return fmt.Errorf("initiator exchange: %w", err)
	}
	bs := <-jsas
	if err := <-jerr; err != nil {
		return fmt.Errorf("joiner exchange: %w", err)
	}
	if isas != bs {
		return fmt.Errorf("SAS mismatch %s / %s", isas, bs)
	}
	if _, err := in.Approve(ctx); err != nil {
		return fmt.Errorf("approve: %w", err)
	}
	b, err := j.Wait(ctx)
	if err != nil {
		return fmt.Errorf("joiner wait: %w", err)
	}
	if unv, err := b.VerifyDevices(ctx); err != nil || len(unv) != 0 {
		return fmt.Errorf("device certificates: %v %v", unv, err)
	}
	step(fmt.Sprintf("pair device B (code %s, SAS %s on both)", in.Code, isas), t)

	t = time.Now()
	ra, rb := syncclient.NewSettingsReplica(a), syncclient.NewSettingsReplica(b)
	for i := 0; i < 200; i++ {
		ra.Set(fmt.Sprintf("smoke.key%03d", i), fmt.Sprintf(`"value %d"`, i))
	}
	if err := ra.Sync(ctx); err != nil {
		return fmt.Errorf("A upload: %w", err)
	}
	step("A uploads 200 encrypted records", t)
	t = time.Now()
	if err := rb.Sync(ctx); err != nil {
		return fmt.Errorf("B download: %w", err)
	}
	if got := rb.Snapshot(); len(got) != 200 || got["smoke.key042"] != `"value 42"` {
		return fmt.Errorf("B sees %d records", len(got))
	}
	step("B downloads and decrypts them", t)

	t = time.Now()
	evs, err := b.Events(ctx)
	if err != nil {
		return fmt.Errorf("events: %w", err)
	}
	<-evs // hello
	var lat []time.Duration
	for i := 0; i < 5; i++ {
		ra.Set("smoke.live", fmt.Sprintf(`%d`, i))
		start := time.Now()
		if err := ra.Push(ctx); err != nil {
			return err
		}
		select {
		case ev := <-evs:
			if ev.Name != "change" {
				return fmt.Errorf("unexpected event %s", ev.Name)
			}
		case <-time.After(5 * time.Second):
			return fmt.Errorf("no change event")
		}
		if err := rb.Pull(ctx); err != nil {
			return err
		}
		lat = append(lat, time.Since(start))
	}
	sort.Slice(lat, func(i, j int) bool { return lat[i] < lat[j] })
	step(fmt.Sprintf("SSE push: A write → B notified + pulled, median %v max %v", lat[2].Round(time.Millisecond), lat[4].Round(time.Millisecond)), t)

	t = time.Now()
	ra.Set("smoke.conflict", `"from A"`)
	time.Sleep(5 * time.Millisecond)     // a later physical time, so B's HLC is newer
	rb.Set("smoke.conflict", `"from B"`) // later HLC: B wins
	if err := ra.Push(ctx); err != nil {
		return err
	}
	if err := rb.Push(ctx); err != nil {
		return err
	}
	if err := ra.Sync(ctx); err != nil {
		return err
	}
	if rb.Conflicts == 0 || ra.Snapshot()["smoke.conflict"] != `"from B"` || rb.Snapshot()["smoke.conflict"] != `"from B"` {
		return fmt.Errorf("conflict not resolved: A=%s B=%s conflicts=%d", ra.Snapshot()["smoke.conflict"], rb.Snapshot()["smoke.conflict"], rb.Conflicts)
	}
	step("concurrent edit: CONFLICT returned, merged by HLC, both converge", t)

	t = time.Now()
	ra.Delete("smoke.key000")
	if err := ra.Sync(ctx); err != nil {
		return err
	}
	if err := rb.Sync(ctx); err != nil {
		return err
	}
	if _, ok := rb.Snapshot()["smoke.key000"]; ok {
		return fmt.Errorf("delete not propagated")
	}
	step("tombstone propagates", t)

	t = time.Now()
	if err := a.Revoke(ctx, b.DeviceID); err != nil {
		return fmt.Errorf("revoke: %w", err)
	}
	if _, err := b.Collections(ctx); !syncclient.IsCode(err, "device_revoked") {
		return fmt.Errorf("revoked device still accepted: %v", err)
	}
	step("revoke B: its token is refused at once", t)

	t = time.Now()
	c, err := syncclient.EnrollRecovery(ctx, server, a.AccountID, setup.RecoveryKey, "smoke-C", "windows-x64")
	if err != nil {
		return fmt.Errorf("recovery: %w", err)
	}
	rc := syncclient.NewSettingsReplica(c)
	if err := rc.Sync(ctx); err != nil {
		return err
	}
	if got := rc.Snapshot(); len(got) != 201 || got["smoke.conflict"] != `"from B"` {
		return fmt.Errorf("recovered device sees %d records", len(got))
	}
	step("enroll C with the recovery key, decrypt everything", t)
	fmt.Println("\nPASS")
	return nil
}
