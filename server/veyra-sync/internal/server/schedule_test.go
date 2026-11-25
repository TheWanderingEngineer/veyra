package server

import (
	"testing"
	"time"
)

func TestNextBackupTime(t *testing.T) {
	at := func(s string) time.Time { v, _ := time.Parse(time.RFC3339, s); return v }
	cases := []struct{ now, want string }{
		{"2026-11-26T01:00:00Z", "2026-11-26T03:30:00Z"},
		{"2026-11-26T03:30:00Z", "2026-11-27T03:30:00Z"}, // exactly now: next day
		{"2026-11-26T22:00:00Z", "2026-11-27T03:30:00Z"},
		{"2026-11-26T01:00:00+02:00", "2026-11-26T03:30:00Z"}, // UTC, whatever the local zone
	}
	for _, c := range cases {
		if got := nextAt(at(c.now), 3, 30); !got.Equal(at(c.want)) {
			t.Errorf("nextAt(%s) = %s, want %s", c.now, got, c.want)
		}
	}
}
