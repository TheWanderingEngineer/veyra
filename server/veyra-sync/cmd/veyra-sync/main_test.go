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
