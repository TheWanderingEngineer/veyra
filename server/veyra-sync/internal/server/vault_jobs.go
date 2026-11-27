package server

import (
	"context"
	"errors"
	"time"

	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/internal/store"
	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/internal/vaultstore"
)

func vaultScrubOptions(jc VaultJobConfig) vaultstore.ScrubOptions {
	return vaultstore.ScrubOptions{BytesPerSec: jc.ScrubRate}
}

// VaultJobConfig schedules the Vault's background jobs (docs/VAULT_SPEC.md §10.5).
type VaultJobConfig struct {
	BackupDir      string // "" = <vault dir>/backups
	BackupKeep     int
	BackupHour     int // UTC
	BackupMinute   int
	BackupDisabled bool
	ScrubWeekday   time.Weekday // UTC
	ScrubHour      int
	ScrubRate      int64         // bytes per second (50 MB/s)
	ExpiryEvery    time.Duration // stash expiry + relocation (default 60 s)
	MaintainEvery  time.Duration // trash, versions, uploads, dead contents (default 10 min)
	CompactEvery   time.Duration // tombstones (default 6 h)
	CleanupEvery   time.Duration // deleted accounts (default 1 h)
}

// DefaultVaultJobs are the production schedules.
func DefaultVaultJobs() VaultJobConfig {
	return VaultJobConfig{BackupKeep: 30, BackupHour: 3, BackupMinute: 40, ScrubWeekday: time.Sunday, ScrubHour: 4, ScrubRate: 50_000_000,
		ExpiryEvery: time.Minute, MaintainEvery: 10 * time.Minute, CompactEvery: 6 * time.Hour, CleanupEvery: time.Hour}
}

func (s *Server) kickRelocation() {
	select {
	case s.relocKick <- struct{}{}:
	default:
	}
}

func (s *Server) kickCleanup() {
	select {
	case s.cleanupKick <- struct{}{}:
	default:
	}
}

// DeleteVaultAccount is the account-deletion hook (§10.5): after the sync.db transaction the account's
// Vault and Stash rows go at once and the cleanup job deletes its files in the background.
func (s *Server) DeleteVaultAccount(ctx context.Context, acc string) {
	if s.vault == nil {
		return
	}
	if err := s.vault.MarkAccountDeleting(context.WithoutCancel(ctx), acc); err != nil {
		s.log.Error("vault account deletion failed (the hourly cleanup retries)", "err", logSafe(err))
	}
	s.kickCleanup()
}

// AccountExists reports whether sync.db still has the account (vault cleanup of deleted accounts).
func (s *Server) AccountExists(ctx context.Context, acc string) (bool, error) {
	_, err := s.store.Username(ctx, acc)
	if errors.Is(err, store.ErrAccountMissing) {
		return false, nil
	}
	return err == nil, err
}

// RunVaultJobs runs the Vault's timers until ctx ends. Logs carry counts only (§10.8).
func (s *Server) RunVaultJobs(ctx context.Context, jc VaultJobConfig) {
	if s.vault == nil {
		return
	}
	v := s.vault
	every := func(d, def time.Duration) *time.Ticker {
		if d <= 0 {
			d = def
		}
		return time.NewTicker(d)
	}
	expiry := every(jc.ExpiryEvery, time.Minute)
	defer expiry.Stop()
	maintain := every(jc.MaintainEvery, 10*time.Minute)
	defer maintain.Stop()
	compact := every(jc.CompactEvery, 6*time.Hour)
	defer compact.Stop()
	cleanup := every(jc.CleanupEvery, time.Hour)
	defer cleanup.Stop()
	backupTimer := time.NewTimer(time.Until(nextAt(s.cfg.Now(), jc.BackupHour, jc.BackupMinute)))
	defer backupTimer.Stop()
	scrubTimer := time.NewTimer(time.Until(nextWeekly(s.cfg.Now(), jc.ScrubWeekday, jc.ScrubHour)))
	defer scrubTimer.Stop()

	s.vaultCleanup(ctx)
	s.vaultExpiry(ctx)
	s.vaultMaintain(ctx)
	for {
		select {
		case <-ctx.Done():
			return
		case <-expiry.C:
			s.vaultExpiry(ctx)
		case <-s.relocKick:
			if n, err := v.Relocate(ctx); err != nil {
				s.log.Error("vault relocation failed", "err", logSafe(err))
			} else if n > 0 {
				s.log.Info("vault relocation", "contents", n)
			}
		case <-maintain.C:
			s.vaultMaintain(ctx)
		case <-compact.C:
			if n, err := v.CompactTombstones(ctx); err != nil {
				s.log.Error("vault tombstone compaction failed", "err", logSafe(err))
			} else if n > 0 {
				s.log.Info("vault tombstone compaction", "tombstones", n)
			}
		case <-cleanup.C:
			s.vaultCleanup(ctx)
		case <-s.cleanupKick:
			s.vaultCleanup(ctx)
		case <-backupTimer.C:
			if !jc.BackupDisabled {
				if path, err := v.Backup(ctx, jc.BackupDir, jc.BackupKeep); err != nil {
					s.log.Error("daily vault backup failed", "err", logSafe(err))
				} else {
					s.log.Info("daily vault backup written", "file", path)
				}
			}
			backupTimer.Reset(time.Until(nextAt(s.cfg.Now(), jc.BackupHour, jc.BackupMinute)))
		case <-scrubTimer.C:
			res, err := v.Scrub(ctx, vaultScrubOptions(jc))
			if err != nil {
				s.log.Error("vault scrub failed", "err", logSafe(err))
			} else {
				lvl := "vault scrub"
				if res.Damaged > 0 {
					s.log.Error(lvl, "checked", res.Checked, "damaged", res.Damaged, "mb", res.Bytes>>20)
				} else {
					s.log.Info(lvl, "checked", res.Checked, "damaged", 0, "mb", res.Bytes>>20)
				}
			}
			scrubTimer.Reset(time.Until(nextWeekly(s.cfg.Now(), jc.ScrubWeekday, jc.ScrubHour)))
		}
	}
}

func (s *Server) vaultExpiry(ctx context.Context) {
	moved, items, err := s.vault.ExpireStash(ctx, nil)
	if err != nil {
		s.log.Error("stash expiry failed", "err", logSafe(err))
	}
	for _, m := range moved {
		s.stashEvent(m.Account, m.StashSeq, m.StashTTL)
	}
	if items > 0 {
		s.log.Info("stash expiry", "items", items)
	}
	if n, err := s.vault.Relocate(ctx); err != nil {
		s.log.Error("vault relocation failed", "err", logSafe(err))
	} else if n > 0 {
		s.log.Info("vault relocation", "contents", n)
	}
}

func (s *Server) vaultMaintain(ctx context.Context) {
	v := s.vault
	moved, roots, err := v.PurgeOldTrash(ctx)
	if err != nil {
		s.log.Error("vault trash purge failed", "err", logSafe(err))
	}
	for _, m := range moved {
		s.vaultEvent(m.Account, m.VaultSeq)
	}
	versions, err := v.ExpireVersions(ctx)
	if err != nil {
		s.log.Error("vault version expiry failed", "err", logSafe(err))
	}
	uploads, upBytes, err := v.ExpireUploads(ctx)
	if err != nil {
		s.log.Error("vault upload expiry failed", "err", logSafe(err))
	}
	marked, deleted, freed, err := v.CollectDead(ctx, false)
	if err != nil {
		s.log.Error("vault dead content collection failed", "err", logSafe(err))
	}
	if roots+versions+uploads+marked+deleted > 0 {
		s.log.Info("vault maintenance", "trash_roots", roots, "versions", versions, "uploads", uploads, "upload_mb", upBytes>>20,
			"dead_marked", marked, "deleted", deleted, "freed_mb", freed>>20)
	}
}

func (s *Server) vaultCleanup(ctx context.Context) {
	n, err := s.vault.CleanupAccounts(ctx, s.AccountExists)
	if err != nil {
		s.log.Error("vault account cleanup failed", "err", logSafe(err))
	} else if n > 0 {
		s.log.Info("vault account cleanup", "accounts", n)
	}
}

func nextWeekly(now time.Time, day time.Weekday, hour int) time.Time {
	u := now.UTC()
	t := time.Date(u.Year(), u.Month(), u.Day(), hour, 0, 0, 0, time.UTC)
	for t.Weekday() != day || !t.After(u) {
		t = t.Add(24 * time.Hour)
	}
	return t
}
