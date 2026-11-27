package main

import (
	"context"
	"io"
	"log/slog"
	"net"
	"testing"
	"time"
)

// The server must come up by itself once its address becomes available (Tailscale after a boot).
func TestListenRetriesUntilAddressIsFree(t *testing.T) {
	blocker, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	addr := blocker.Addr().String()
	done := make(chan net.Listener, 1)
	go func() {
		ln, err := listen(context.Background(), addr, slog.New(slog.NewTextHandler(io.Discard, nil)))
		if err != nil {
			t.Error(err)
		}
		done <- ln
	}()
	select {
	case <-done:
		t.Fatal("listened while the address was taken")
	case <-time.After(500 * time.Millisecond):
	}
	blocker.Close()
	select {
	case ln := <-done:
		ln.Close()
	case <-time.After(10 * time.Second):
		t.Fatal("did not listen after the address became free")
	}
}

func TestParseSize(t *testing.T) {
	for in, want := range map[string]uint64{"0": 0, "1234": 1234, "50GiB": 50 << 30, "512MB": 512e6, "2 TiB": 2 << 40, "1.5g": 3 << 29} {
		if got, err := parseSize(in); err != nil || got != want {
			t.Errorf("%q: %d %v, want %d", in, got, err, want)
		}
	}
	for _, bad := range []string{"", "GiB", "-1", "5 parsecs"} {
		if _, err := parseSize(bad); err == nil {
			t.Errorf("%q accepted", bad)
		}
	}
}

func TestVaultSettingsFromEnv(t *testing.T) {
	t.Setenv("VEYRA_VAULT_RESERVE", "50GiB")
	t.Setenv("VEYRA_VAULT_ACCOUNT_QUOTA", "0")
	t.Setenv("VEYRA_STASH_MIN_TTL", "5")
	v, err := loadVaultSettings()
	if err != nil || !v.enabled || v.reserve != 50<<30 || v.stashMinTTL != 5*time.Second {
		t.Fatalf("%+v %v", v, err)
	}
	jc, err := v.jobs()
	if err != nil || jc.ExpiryEvery != 2500*time.Millisecond || jc.BackupHour != 3 || jc.BackupMinute != 40 {
		t.Fatalf("jobs %+v %v", jc, err)
	}
	t.Setenv("VEYRA_VAULT", "off")
	if v, _ := loadVaultSettings(); v.enabled {
		t.Fatal("VEYRA_VAULT=off")
	}
}

func TestParseHM(t *testing.T) {
	if h, m, err := parseHM("03:30"); err != nil || h != 3 || m != 30 {
		t.Fatal(h, m, err)
	}
	for _, bad := range []string{"3", "24:00", "03:60", "a:b"} {
		if _, _, err := parseHM(bad); err == nil {
			t.Errorf("%q accepted", bad)
		}
	}
}
