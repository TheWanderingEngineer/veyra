package main

import (
	"context"
	"flag"
	"fmt"
	"os"
	"strconv"
	"strings"
	"text/tabwriter"
	"time"

	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/internal/server"
	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/internal/store"
	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/internal/vaultstore"
)

// Veyra Vault and Stash configuration (docs/VAULT_SPEC.md §10.1) and the `admin vault` commands (§10.6).

type vaultSettings struct {
	enabled      bool
	vaultDir     string
	stashDir     string
	reserve      int64 // -1 = max(50 GiB, 5 % of the disk)
	accountQuota uint64
	maxFile      uint64
	stashMinTTL  time.Duration
	backupAt     string
	backupKeep   int
}

func loadVaultSettings() (vaultSettings, error) {
	v := vaultSettings{
		enabled:  strings.ToLower(env("VEYRA_VAULT", "on")) != "off",
		vaultDir: env("VEYRA_VAULT_DIR", "/vault"),
		stashDir: env("VEYRA_STASH_DIR", "/stash"),
		reserve:  -1,
		backupAt: env("VEYRA_VAULT_BACKUP_AT", "03:40"),
	}
	lim := vaultstore.DefaultLimits()
	v.maxFile = lim.MaxFileBytes
	v.stashMinTTL = lim.StashMinTTL
	var err error
	if r := env("VEYRA_VAULT_RESERVE", ""); r != "" {
		n, err := parseSize(r)
		if err != nil {
			return v, fmt.Errorf("VEYRA_VAULT_RESERVE: %w", err)
		}
		v.reserve = int64(n)
	}
	if v.accountQuota, err = parseSize(env("VEYRA_VAULT_ACCOUNT_QUOTA", "0")); err != nil {
		return v, fmt.Errorf("VEYRA_VAULT_ACCOUNT_QUOTA: %w", err)
	}
	if m := env("VEYRA_VAULT_MAX_FILE", ""); m != "" {
		n, err := parseSize(m)
		if err != nil || n == 0 || n > lim.MaxFileBytes {
			return v, fmt.Errorf("VEYRA_VAULT_MAX_FILE must be 1 byte .. 64GiB")
		}
		v.maxFile = n
	}
	if t := env("VEYRA_STASH_MIN_TTL", ""); t != "" {
		sec, err := strconv.Atoi(t)
		if err != nil || sec < 1 || time.Duration(sec)*time.Second > lim.StashMaxTTL {
			return v, fmt.Errorf("VEYRA_STASH_MIN_TTL must be seconds (1 .. 30 days)")
		}
		v.stashMinTTL = time.Duration(sec) * time.Second
	}
	if v.backupKeep, err = strconv.Atoi(env("VEYRA_VAULT_BACKUP_KEEP", "30")); err != nil {
		return v, fmt.Errorf("VEYRA_VAULT_BACKUP_KEEP: %w", err)
	}
	return v, nil
}

// parseSize reads "0", "1234", "50GiB", "512MB", "2 TiB" (KB/MB/GB/TB decimal, KiB/MiB/GiB/TiB binary).
func parseSize(s string) (uint64, error) {
	s = strings.TrimSpace(s)
	i := 0
	for i < len(s) && (s[i] >= '0' && s[i] <= '9' || s[i] == '.') {
		i++
	}
	num, unit := s[:i], strings.ToLower(strings.TrimSpace(s[i:]))
	f, err := strconv.ParseFloat(num, 64)
	if err != nil || f < 0 {
		return 0, fmt.Errorf("bad size %q", s)
	}
	mult := map[string]float64{"": 1, "b": 1, "kb": 1e3, "mb": 1e6, "gb": 1e9, "tb": 1e12,
		"k": 1 << 10, "m": 1 << 20, "g": 1 << 30, "t": 1 << 40, "kib": 1 << 10, "mib": 1 << 20, "gib": 1 << 30, "tib": 1 << 40}[unit]
	if mult == 0 {
		return 0, fmt.Errorf("bad size unit in %q", s)
	}
	return uint64(f * mult), nil
}

func (v vaultSettings) limits() vaultstore.Limits {
	l := vaultstore.DefaultLimits()
	l.Reserve = v.reserve
	l.AccountQuota = v.accountQuota
	l.MaxFileBytes = v.maxFile
	l.StashMinTTL = v.stashMinTTL
	if l.StashDefaultTTL < l.StashMinTTL {
		l.StashDefaultTTL = l.StashMinTTL
	}
	return l
}

func openVault(v vaultSettings, admin bool) (*vaultstore.Store, error) {
	return vaultstore.Open(vaultstore.Options{VaultDir: v.vaultDir, StashDir: v.stashDir, Limits: v.limits(), NoReconcile: admin})
}

func (v vaultSettings) jobs() (server.VaultJobConfig, error) {
	jc := server.DefaultVaultJobs()
	h, m, err := parseHM(v.backupAt)
	if err != nil {
		return jc, fmt.Errorf("VEYRA_VAULT_BACKUP_AT: %w", err)
	}
	jc.BackupHour, jc.BackupMinute, jc.BackupKeep = h, m, v.backupKeep
	// Stash items must vanish close to their time even with a test minimum of a few seconds.
	if half := v.stashMinTTL / 2; half < jc.ExpiryEvery {
		jc.ExpiryEvery = max(time.Second, half)
	}
	return jc, nil
}

func gib(n uint64) string { return fmt.Sprintf("%.2f GiB", float64(n)/(1<<30)) }

func adminVault(s settings, args []string) error {
	if len(args) == 0 {
		return fmt.Errorf("usage: admin vault stats|usage|quota|gc|scrub|backup|backups|verify|reconcile")
	}
	ctx := context.Background()
	vs, err := loadVaultSettings()
	if err != nil {
		return err
	}
	cmd, rest := args[0], args[1:]
	tw := tabwriter.NewWriter(os.Stdout, 0, 2, 2, ' ', 0)
	defer tw.Flush()
	if cmd == "verify" && len(rest) == 1 {
		if err := vaultstore.VerifyFile(ctx, rest[0]); err != nil {
			return err
		}
		fmt.Fprintln(tw, "ok:", rest[0])
		return nil
	}
	if cmd == "backups" {
		files, err := vaultstore.ListBackups(vs.vaultDir + "/backups")
		if err != nil {
			return err
		}
		for _, f := range files {
			fi, _ := os.Stat(f)
			fmt.Fprintf(tw, "%s\t%d bytes\n", f, fi.Size())
		}
		return nil
	}
	v, err := openVault(vs, true)
	if err != nil {
		return fmt.Errorf("open vault: %w", err)
	}
	defer v.Close()
	// Commands that name an account by username need sync.db.
	account := func(name string) (string, error) {
		if !fileExists(s.dbPath) {
			return name, nil
		}
		st, err := store.Open(s.dbPath, store.Options{})
		if err != nil {
			return "", err
		}
		defer st.Close()
		id, err := st.FindAccount(ctx, name)
		if err != nil {
			return "", fmt.Errorf("%s: %w", name, err)
		}
		return id, nil
	}
	switch cmd {
	case "stats":
		x, err := v.Stats(ctx)
		if err != nil {
			return err
		}
		fmt.Fprintf(tw, "schema\t%d\naccounts\t%d (+%d being deleted)\nnodes\t%d live, %d in trash (roots), %d tombstones\nversions\t%d\nstash items\t%d\n",
			x.SchemaVersion, x.Accounts, x.DeletingAccounts, x.LiveNodes, x.Trashed, x.Tombstones, x.Versions, x.StashItems)
		for k, n := range x.Contents {
			fmt.Fprintf(tw, "contents %s\t%d (%s)\n", k, n, gib(uint64(x.ContentBytes[k])))
		}
		fmt.Fprintf(tw, "open uploads\t%d (%s reserved)\ndead bytes pending\t%s\ndamaged contents\t%d\npending relocations\t%d\nvault.db\t%d bytes (+%d WAL)\ndisk\t%s free of %s, reserve %s\n",
			x.Uploads, gib(uint64(x.UploadBytes)), gib(uint64(x.DeadBytes)), x.Damaged, x.PendingRelocations, x.DBBytes, x.WALBytes, gib(x.DiskFree), gib(x.DiskTotal), gib(x.Reserve))
	case "usage":
		if len(rest) != 1 {
			return fmt.Errorf("usage: admin vault usage <username|account-id>")
		}
		id, err := account(rest[0])
		if err != nil {
			return err
		}
		u, err := v.Usage(ctx, id)
		if err != nil {
			return err
		}
		q := "none"
		if u.QuotaBytes > 0 {
			q = gib(u.QuotaBytes)
		}
		fmt.Fprintf(tw, "account\t%s\nfiles\t%s\ntrash\t%s\nversions\t%s\nstash\t%s\nuploads\t%s\nused\t%s\nquota\t%s\navailable\t%s\ncapacity\t%s\ndamaged\t%d\n",
			id, gib(u.VaultBytes), gib(u.TrashBytes), gib(u.VersionsBytes), gib(u.StashBytes), gib(u.UploadsBytes), gib(u.UsedBytes), q, gib(u.Available), gib(u.Capacity), u.Damaged)
	case "quota":
		if len(rest) != 2 {
			return fmt.Errorf("usage: admin vault quota <username|account-id> <size|0|default>")
		}
		id, err := account(rest[0])
		if err != nil {
			return err
		}
		q := int64(-1)
		if rest[1] != "default" {
			n, err := parseSize(rest[1])
			if err != nil {
				return err
			}
			q = int64(n)
		}
		if err := v.SetQuota(ctx, id, q); err != nil {
			return err
		}
		fmt.Fprintf(tw, "quota of %s set to %s\n", id, rest[1])
	case "gc":
		fs := flag.NewFlagSet("gc", flag.ContinueOnError)
		now := fs.Bool("now", false, "also delete dead Vault contents without the 7-day grace")
		if err := fs.Parse(rest); err != nil {
			return err
		}
		exists := func(ctx context.Context, acc string) (bool, error) { return true, nil }
		if fileExists(s.dbPath) {
			st, err := store.Open(s.dbPath, store.Options{})
			if err != nil {
				return err
			}
			defer st.Close()
			exists = func(ctx context.Context, acc string) (bool, error) {
				_, err := st.Username(ctx, acc)
				if err == store.ErrAccountMissing {
					return false, nil
				}
				return err == nil, err
			}
		}
		r, err := v.GC(ctx, *now, exists)
		if err != nil {
			return err
		}
		fmt.Fprintf(tw, "stash items expired\t%d\ntrash roots purged\t%d\nversions expired\t%d\nuploads expired\t%d\ncontents marked dead\t%d\ncontents deleted\t%d (%s)\nrelocated\t%d\ntombstones compacted\t%d\naccounts cleaned up\t%d\nreference counts fixed\t%d\n",
			r.StashItems, r.TrashRoots, r.Versions, r.Uploads, r.Marked, r.Deleted, gib(r.Freed), r.Relocated, r.Tombstones, r.Accounts, r.RefsFixed)
		fmt.Fprintln(tw, "(clients see the changes at their next sync; the running server sends no events for admin runs)")
	case "scrub":
		fs := flag.NewFlagSet("scrub", flag.ContinueOnError)
		acc := fs.String("account", "", "only this account (username or ID)")
		sample := fs.Int("sample", 0, "check only N random contents")
		rate := fs.Int64("rate", 50_000_000, "bytes per second (0 = unthrottled)")
		if err := fs.Parse(rest); err != nil {
			return err
		}
		o := vaultstore.ScrubOptions{Sample: *sample, BytesPerSec: *rate}
		if *acc != "" {
			if o.Account, err = account(*acc); err != nil {
				return err
			}
		}
		r, err := v.Scrub(ctx, o)
		if err != nil {
			return err
		}
		fmt.Fprintf(tw, "checked\t%d contents (%s)\ndamaged\t%d\n", r.Checked, gib(uint64(r.Bytes)), r.Damaged)
	case "backup":
		p, err := v.Backup(ctx, "", vs.backupKeep)
		if err != nil {
			return err
		}
		fmt.Fprintf(tw, "vault.db backup written and verified: %s (content files are not copied: off-disk backup is decision D-2)\n", p)
	case "verify":
		if err := v.Verify(ctx); err != nil {
			return err
		}
		fmt.Fprintf(tw, "ok: %s\n", v.Path())
	case "reconcile":
		fs := flag.NewFlagSet("reconcile", flag.ContinueOnError)
		fix := fs.Bool("fix", false, "delete orphan content files and repair reference counts")
		if err := fs.Parse(rest); err != nil {
			return err
		}
		r, err := v.Reconcile(ctx, *fix)
		if err != nil {
			return err
		}
		fmt.Fprintf(tw, "renamed .part → final\t%d\nmarked damaged (file missing)\t%d\nstray .part/.reloc removed\t%d\norphan content files\t%d\nwrong reference counts\t%d\n",
			r.Renamed, r.MarkedDamaged, r.StrayParts, r.Orphans, r.BadRefs)
		if !*fix && (r.Orphans > 0 || r.BadRefs > 0) {
			fmt.Fprintln(tw, "(report only: run with --fix to delete the orphans and repair the counts)")
		}
	default:
		return fmt.Errorf("unknown admin vault command %q", cmd)
	}
	return nil
}

// deleteVaultAccount is the admin delete-account hook: rows at once, files now (same container).
func deleteVaultAccount(ctx context.Context, accountID string) {
	vs, err := loadVaultSettings()
	if err != nil || !vs.enabled || !fileExists(vaultstore.DBPath(vs.vaultDir)) {
		return
	}
	v, err := openVault(vs, true)
	if err != nil {
		fmt.Fprintln(os.Stderr, "vault: cannot open to delete the account's Vault data (the server's hourly cleanup will):", err)
		return
	}
	defer v.Close()
	if err := v.MarkAccountDeleting(ctx, accountID); err == nil {
		_, _ = v.CleanupAccounts(ctx, nil)
	}
}
