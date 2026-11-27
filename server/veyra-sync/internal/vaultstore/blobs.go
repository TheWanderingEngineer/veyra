package vaultstore

import (
	"encoding/hex"
	"errors"
	"io"
	"os"
	"path/filepath"
	"sync"
	"syscall"

	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/vaultcrypto"
)

// Blob layout (§10.1):
//   <area dir>/content/<aa>/<bb>/<32 hex>   committed contents (immutable)
//   <area dir>/uploads/<32 hex>.part        unfinished uploads (preallocated)
//   <vault dir>/uploads/<32 hex>.reloc      a Stash → Vault relocation in progress (§10.3)

func (s *Store) areaDir(area int) string {
	if area == AreaStash {
		return s.opt.StashDir
	}
	return s.opt.VaultDir
}

func hexID(id string) string { return vaultcrypto.IDHex(id) }

func (s *Store) partPath(area int, id string) string {
	return filepath.Join(s.areaDir(area), "uploads", hexID(id)+".part")
}

func (s *Store) finalPath(area int, id string) string {
	h := hexID(id)
	return filepath.Join(s.areaDir(area), "content", h[0:2], h[2:4], h)
}

func (s *Store) relocPath(id string) string {
	return filepath.Join(s.opt.VaultDir, "uploads", hexID(id)+".reloc")
}

// keyedLocks serializes work on one key (a chunk index of an upload, §6.3: a second PUT of the same index
// waits for the first).
type keyedLocks struct {
	mu sync.Mutex
	m  map[string]*keyedLock
}

type keyedLock struct {
	mu   sync.Mutex
	refs int
}

func (k *keyedLocks) lock(key string) func() {
	k.mu.Lock()
	if k.m == nil {
		k.m = map[string]*keyedLock{}
	}
	l := k.m[key]
	if l == nil {
		l = &keyedLock{}
		k.m[key] = l
	}
	l.refs++
	k.mu.Unlock()
	l.mu.Lock()
	return func() {
		l.mu.Unlock()
		k.mu.Lock()
		l.refs--
		if l.refs == 0 {
			delete(k.m, key)
		}
		k.mu.Unlock()
	}
}

// IsNoSpace reports whether err is a full disk (ENOSPC / EDQUOT).
func IsNoSpace(err error) bool {
	return errors.Is(err, syscall.ENOSPC) || errors.Is(err, errNoSpaceQuota)
}

// syncDir fsyncs a directory so a rename or a new entry in it is durable.
func syncDir(dir string) error {
	d, err := os.Open(dir)
	if err != nil {
		return err
	}
	err = d.Sync()
	if cerr := d.Close(); err == nil {
		err = cerr
	}
	if err != nil && isUnsupportedDirSync(err) {
		return nil
	}
	return err
}

// mkdirAllSynced creates dir (and parents up to root) and fsyncs each parent of a created entry.
func mkdirAllSynced(root, dir string) error {
	if _, err := os.Stat(dir); err == nil {
		return nil
	}
	parent := filepath.Dir(dir)
	if parent != dir && parent != root {
		if err := mkdirAllSynced(root, parent); err != nil {
			return err
		}
	}
	if err := os.Mkdir(dir, 0o700); err != nil && !os.IsExist(err) {
		return err
	}
	return syncDir(parent)
}

var bufPool = sync.Pool{New: func() any { b := make([]byte, 256<<10); return &b }}

// copyN copies exactly n bytes from src to dst with a pooled buffer (no whole-chunk buffers, §10.1).
func copyN(dst io.Writer, src io.Reader, n int64) (int64, error) {
	bp := bufPool.Get().(*[]byte)
	defer bufPool.Put(bp)
	return io.CopyBuffer(dst, io.LimitReader(src, n), *bp)
}

// fileSHA reads n bytes at off and returns their SHA-256 (scrub, relocation).
func hexOf(b []byte) string { return hex.EncodeToString(b) }
