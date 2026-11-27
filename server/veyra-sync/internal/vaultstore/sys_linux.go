//go:build linux

package vaultstore

import (
	"errors"
	"os"
	"syscall"
)

var errNoSpaceQuota = syscall.EDQUOT

// preallocate reserves size bytes for f so a full disk fails at upload creation, not halfway (§6.3).
func preallocate(f *os.File, size int64) error {
	if size <= 0 {
		return nil
	}
	for {
		err := syscall.Fallocate(int(f.Fd()), 0, 0, size)
		if errors.Is(err, syscall.EINTR) {
			continue
		}
		if errors.Is(err, syscall.EOPNOTSUPP) || errors.Is(err, syscall.ENOSYS) {
			return f.Truncate(size)
		}
		return err
	}
}

// datasync flushes file data (fdatasync).
func datasync(f *os.File) error {
	for {
		err := syscall.Fdatasync(int(f.Fd()))
		if !errors.Is(err, syscall.EINTR) {
			return err
		}
	}
}

func diskFree(dir string) (total, free uint64, err error) {
	var st syscall.Statfs_t
	if err := syscall.Statfs(dir, &st); err != nil {
		return 0, 0, err
	}
	return st.Blocks * uint64(st.Bsize), st.Bavail * uint64(st.Bsize), nil
}

func isUnsupportedDirSync(err error) bool { return errors.Is(err, syscall.EINVAL) }
