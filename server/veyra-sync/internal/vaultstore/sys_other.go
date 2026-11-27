//go:build !linux

package vaultstore

import (
	"errors"
	"os"
)

// Development builds on other systems (the server runs on Linux).

var errNoSpaceQuota = errors.New("disk quota exceeded")

func preallocate(f *os.File, size int64) error {
	if size <= 0 {
		return nil
	}
	return f.Truncate(size)
}

func datasync(f *os.File) error { return f.Sync() }

func diskFree(dir string) (total, free uint64, err error) {
	return 1 << 40, 1 << 40, nil
}

func isUnsupportedDirSync(err error) bool { return true }
