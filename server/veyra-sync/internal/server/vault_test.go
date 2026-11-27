package server

import (
	"errors"
	"io/fs"
	"strings"
	"testing"
	"time"

	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/internal/vaultstore"
)

func TestChunkSlots(t *testing.T) {
	var c chunkSlots
	for i := 0; i < 6; i++ {
		if !c.acquire("d", 6) {
			t.Fatal("slot refused below the limit")
		}
	}
	if c.acquire("d", 6) || !c.acquire("e", 6) {
		t.Fatal("per-device limit")
	}
	c.release("d")
	if !c.acquire("d", 6) {
		t.Fatal("released slot not reusable")
	}
}

func TestNextWeekly(t *testing.T) {
	// 2026-11-27 is a Friday.
	got := nextWeekly(time.Date(2026, 11, 27, 12, 0, 0, 0, time.UTC), time.Sunday, 4)
	if want := time.Date(2026, 11, 29, 4, 0, 0, 0, time.UTC); !got.Equal(want) {
		t.Fatalf("%v, want %v", got, want)
	}
	got = nextWeekly(time.Date(2026, 11, 29, 4, 0, 0, 0, time.UTC), time.Sunday, 4)
	if want := time.Date(2026, 12, 6, 4, 0, 0, 0, time.UTC); !got.Equal(want) {
		t.Fatalf("%v, want %v", got, want)
	}
}

func TestVaultErrorsMapAndLogsWithoutPaths(t *testing.T) {
	for code, status := range map[string]int{"chunk_hash_mismatch": 422, "quota_exceeded": 507, "upload_mismatch": 409, "resync_required": 410,
		"too_many_uploads": 429, "bad_chunk_length": 400, "request_too_large": 413, "not_found": 404} {
		if vaultStatus[code] != status {
			t.Errorf("%s → %d, want %d", code, vaultStatus[code], status)
		}
	}
	err := &fs.PathError{Op: "open", Path: "/vault/content/ab/cd/abcdef0123456789abcdef0123456789", Err: errors.New("no such file")}
	if s := logSafe(err); strings.Contains(s, "abcdef") || !strings.Contains(s, "open") {
		t.Fatalf("log text %q", s)
	}
	_ = vaultstore.ErrNotFound
}
