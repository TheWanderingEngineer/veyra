package vaultstore

import (
	"context"
	"database/sql"
	"fmt"
	"math/rand/v2"
	"os"
	"path/filepath"
	"sort"
	"strings"
	"time"
)

// ---- backups of vault.db (§10.5: daily VACUUM INTO + integrity check, keep N; contents are not copied) ----

const backupPrefix = "vault-"

// BackupDir is where the daily snapshots go: <vault dir>/backups.
func (s *Store) BackupDir() string { return filepath.Join(s.opt.VaultDir, "backups") }

// Backup writes a consistent online snapshot of vault.db, verifies it and keeps the newest keep files.
func (s *Store) Backup(ctx context.Context, dir string, keep int) (string, error) {
	if dir == "" {
		dir = s.BackupDir()
	}
	if err := os.MkdirAll(dir, 0o700); err != nil {
		return "", err
	}
	final := filepath.Join(dir, backupPrefix+s.opt.Now().UTC().Format("20060102-150405")+".db")
	tmp := final + ".partial"
	_ = os.Remove(tmp)
	db, err := sql.Open("sqlite", dsn(s.dbPath, false, true))
	if err != nil {
		return "", err
	}
	defer db.Close()
	if _, err := db.ExecContext(ctx, `VACUUM INTO ?`, tmp); err != nil {
		_ = os.Remove(tmp)
		return "", fmt.Errorf("vacuum into: %w", err)
	}
	if err := VerifyFile(ctx, tmp); err != nil {
		_ = os.Remove(tmp)
		return "", fmt.Errorf("backup verification failed: %w", err)
	}
	_ = os.Chmod(tmp, 0o600)
	if err := os.Rename(tmp, final); err != nil {
		return "", err
	}
	if keep > 0 {
		files, err := ListBackups(dir)
		if err != nil {
			return final, err
		}
		for i := keep; i < len(files); i++ {
			if err := os.Remove(files[i]); err != nil {
				return final, err
			}
		}
	}
	return final, nil
}

// ListBackups returns the snapshots in dir, newest first.
func ListBackups(dir string) ([]string, error) {
	ents, err := os.ReadDir(dir)
	if err != nil {
		if os.IsNotExist(err) {
			return nil, nil
		}
		return nil, err
	}
	var names []string
	for _, e := range ents {
		n := e.Name()
		if !e.IsDir() && strings.HasPrefix(n, backupPrefix) && strings.HasSuffix(n, ".db") {
			names = append(names, n)
		}
	}
	sort.Sort(sort.Reverse(sort.StringSlice(names)))
	for i := range names {
		names[i] = filepath.Join(dir, names[i])
	}
	return names, nil
}

// VerifyFile opens a vault.db (or snapshot) read-only: integrity_check and a known schema version.
func VerifyFile(ctx context.Context, path string) error {
	db, err := sql.Open("sqlite", "file:"+filepath.ToSlash(path)+"?mode=ro&_pragma=query_only(1)&_pragma=temp_store(2)")
	if err != nil {
		return err
	}
	defer db.Close()
	rows, err := db.QueryContext(ctx, `PRAGMA integrity_check`)
	if err != nil {
		return err
	}
	var msgs []string
	for rows.Next() {
		var m string
		if err := rows.Scan(&m); err != nil {
			rows.Close()
			return err
		}
		msgs = append(msgs, m)
	}
	rows.Close()
	if len(msgs) != 1 || msgs[0] != "ok" {
		return fmt.Errorf("integrity_check: %s", strings.Join(msgs, "; "))
	}
	var v int
	if err := db.QueryRowContext(ctx, `PRAGMA user_version`).Scan(&v); err != nil {
		return err
	}
	if v < 1 || v > SchemaVersion() {
		return fmt.Errorf("unexpected vault schema version %d", v)
	}
	return nil
}

// Verify checks the live vault.db.
func (s *Store) Verify(ctx context.Context) error { return VerifyFile(ctx, s.dbPath) }

// ---- stats (admin vault stats) ----

// Stats are server-wide numbers.
type Stats struct {
	SchemaVersion                  int
	Accounts, DeletingAccounts     int64
	LiveNodes, Tombstones, Trashed int64
	Versions, StashItems           int64
	Contents                       map[string]int64 // "vault committed" → count
	ContentBytes                   map[string]int64
	Uploads, UploadBytes           int64
	DeadBytes, Damaged             int64
	PendingRelocations             int64
	DBBytes, WALBytes              int64
	DiskTotal, DiskFree, Reserve   uint64
}

var stateNames = map[int]string{StateUploading: "uploading", StateCommitted: "committed", StateDead: "dead", StateDamaged: "damaged"}
var areaNames = map[int]string{AreaVault: "vault", AreaStash: "stash"}

// Stats collects the numbers of `admin vault stats`.
func (s *Store) Stats(ctx context.Context) (*Stats, error) {
	st := &Stats{SchemaVersion: SchemaVersion(), Contents: map[string]int64{}, ContentBytes: map[string]int64{}}
	for _, x := range []struct {
		dst *int64
		q   string
	}{
		{&st.Accounts, `SELECT COUNT(*) FROM accounts WHERE deleting_ms = 0`},
		{&st.DeletingAccounts, `SELECT COUNT(*) FROM accounts WHERE deleting_ms != 0`},
		{&st.LiveNodes, `SELECT COUNT(*) FROM nodes WHERE deleted = 0`},
		{&st.Tombstones, `SELECT COUNT(*) FROM nodes WHERE deleted = 1`},
		{&st.Trashed, `SELECT COUNT(*) FROM nodes WHERE deleted = 0 AND trashed_ms > 0`},
		{&st.Versions, `SELECT COUNT(*) FROM versions`},
		{&st.StashItems, `SELECT COUNT(*) FROM stash_items WHERE deleted = 0`},
		{&st.DeadBytes, `SELECT COALESCE(SUM(cipher_size), 0) FROM contents WHERE state = 3`},
		{&st.Damaged, `SELECT COUNT(*) FROM contents WHERE state = 4`},
		{&st.PendingRelocations, `SELECT COUNT(*) FROM contents WHERE area != file_area`},
	} {
		if err := s.r.QueryRowContext(ctx, x.q).Scan(x.dst); err != nil {
			return nil, err
		}
	}
	rows, err := s.r.QueryContext(ctx, `SELECT area, state, COUNT(*), COALESCE(SUM(cipher_size), 0) FROM contents GROUP BY area, state`)
	if err != nil {
		return nil, err
	}
	for rows.Next() {
		var area, state int
		var n, b int64
		if err := rows.Scan(&area, &state, &n, &b); err != nil {
			rows.Close()
			return nil, err
		}
		k := areaNames[area] + " " + stateNames[state]
		st.Contents[k], st.ContentBytes[k] = n, b
		if state == StateUploading {
			st.Uploads += n
			st.UploadBytes += b
		}
	}
	rows.Close()
	if fi, err := os.Stat(s.dbPath); err == nil {
		st.DBBytes = fi.Size()
	}
	if fi, err := os.Stat(s.dbPath + "-wal"); err == nil {
		st.WALBytes = fi.Size()
	}
	total, free, err := s.opt.DiskFree(s.opt.VaultDir)
	if err == nil {
		st.DiskTotal, st.DiskFree, st.Reserve = total, free, s.reserve(total)
	}
	return st, nil
}

// ---- scrub (§10.5: weekly, throttled) ----

// ScrubOptions select what a scrub reads.
type ScrubOptions struct {
	Account     string // "" = all
	Sample      int    // > 0: that many random contents
	BytesPerSec int64  // 0 = unthrottled
}

// ScrubResult counts what a scrub did.
type ScrubResult struct {
	Checked, Damaged int
	Bytes            int64
}

// Scrub re-reads committed contents and compares size and chunk hashes; mismatches are marked damaged
// (never repaired automatically).
func (s *Store) Scrub(ctx context.Context, o ScrubOptions) (ScrubResult, error) {
	s.relMu.Lock()
	defer s.relMu.Unlock()
	var res ScrubResult
	q := `SELECT ` + contentCols + ` FROM contents WHERE state IN (?, ?)`
	args := []any{StateCommitted, StateDead}
	if o.Account != "" {
		q += ` AND account_id = ?`
		args = append(args, o.Account)
	}
	rows, err := s.r.QueryContext(ctx, q, args...)
	if err != nil {
		return res, err
	}
	var cs []*Content
	for rows.Next() {
		c, err := scanContent(rows)
		if err != nil {
			rows.Close()
			return res, err
		}
		cs = append(cs, c)
	}
	rows.Close()
	if o.Sample > 0 && o.Sample < len(cs) {
		rand.Shuffle(len(cs), func(i, j int) { cs[i], cs[j] = cs[j], cs[i] })
		cs = cs[:o.Sample]
	}
	start := time.Now()
	throttle := func(n int64) {
		res.Bytes += n
		if o.BytesPerSec > 0 {
			want := time.Duration(float64(res.Bytes) / float64(o.BytesPerSec) * float64(time.Second))
			if d := want - time.Since(start); d > 0 {
				select {
				case <-ctx.Done():
				case <-time.After(d):
				}
			}
		}
	}
	for _, c := range cs {
		if ctx.Err() != nil {
			return res, ctx.Err()
		}
		path := s.finalPath(c.FileArea, c.ContentID)
		if _, err := os.Stat(path); os.IsNotExist(err) {
			path = s.partPath(c.FileArea, c.ContentID)
		}
		res.Checked++
		if err := verifyBlob(path, c, throttle); err != nil {
			// Re-read the row: a relocation or a purge may have moved or removed it meanwhile.
			fresh, rerr := s.readContent(ctx, c.ContentID)
			if rerr != nil {
				return res, rerr
			}
			if fresh == nil || fresh.FileArea != c.FileArea || !fresh.Readable() {
				continue
			}
			if err := s.markDamaged(ctx, c.ContentID); err != nil {
				return res, err
			}
			res.Damaged++
		} else if _, err := s.w.ExecContext(ctx, `UPDATE contents SET scrubbed_ms = ? WHERE content_id = ?`, s.nowMs(), c.ContentID); err != nil {
			return res, err
		}
	}
	return res, nil
}

// ---- reconcile (§10.2 startup; admin vault reconcile) ----

// ReconcileReport counts what a reconciliation found (and fixed).
type ReconcileReport struct {
	Renamed       int // committed contents moved from .part to their final name
	MarkedDamaged int // committed contents with neither file
	StrayParts    int // .part / .reloc files without an upload (deleted)
	Orphans       int // content files without a row (deleted only with fix)
	BadRefs       int // wrong reference counts (fixed only with fix)
}

// Reconcile repairs the crash windows of §10.2: a committed content whose final file is missing but whose
// .part exists is renamed now; with neither it is marked damaged; stray .part and .reloc files are
// removed. fix also deletes content files that no row knows (after a vault.db restore) and repairs
// reference counts.
func (s *Store) Reconcile(ctx context.Context, fix bool) (ReconcileReport, error) {
	var rep ReconcileReport
	rows, err := s.r.QueryContext(ctx, `SELECT `+contentCols+` FROM contents`)
	if err != nil {
		return rep, err
	}
	var cs []*Content
	for rows.Next() {
		c, err := scanContent(rows)
		if err != nil {
			rows.Close()
			return rep, err
		}
		cs = append(cs, c)
	}
	rows.Close()
	known := map[string]*Content{}
	for _, c := range cs {
		known[hexID(c.ContentID)] = c
		if c.State == StateUploading {
			continue
		}
		final := s.finalPath(c.FileArea, c.ContentID)
		if _, err := os.Stat(final); err == nil {
			continue
		}
		if _, err := os.Stat(s.partPath(c.FileArea, c.ContentID)); err == nil {
			if err := s.moveIntoPlace(c.FileArea, c.ContentID); err != nil {
				return rep, err
			}
			rep.Renamed++
			continue
		}
		if c.State != StateDamaged {
			if err := s.markDamaged(ctx, c.ContentID); err != nil {
				return rep, err
			}
			rep.MarkedDamaged++
		}
	}
	for _, area := range []int{AreaVault, AreaStash} {
		up := filepath.Join(s.areaDir(area), "uploads")
		ents, err := os.ReadDir(up)
		if err != nil && !os.IsNotExist(err) {
			return rep, err
		}
		for _, e := range ents {
			name := e.Name()
			h, ext, _ := strings.Cut(name, ".")
			c := known[h]
			stray := false
			switch ext {
			case "part":
				stray = c == nil || c.FileArea != area || (c.State != StateUploading && fileExists(s.finalPath(area, c.ContentID)))
			case "reloc":
				stray = true // an interrupted relocation restarts from the source
			}
			if stray {
				if err := os.Remove(filepath.Join(up, name)); err == nil {
					rep.StrayParts++
				}
			}
		}
		root := filepath.Join(s.areaDir(area), "content")
		err = filepath.WalkDir(root, func(p string, d os.DirEntry, err error) error {
			if err != nil || d.IsDir() {
				return nil
			}
			c := known[d.Name()]
			if c != nil && (c.FileArea == area || c.Area == area) {
				return nil
			}
			rep.Orphans++
			if fix {
				_ = os.Remove(p)
			}
			return nil
		})
		if err != nil {
			return rep, err
		}
	}
	n, err := s.RecountRefs(ctx, fix)
	rep.BadRefs = n
	return rep, err
}

func fileExists(p string) bool { _, err := os.Stat(p); return err == nil }
