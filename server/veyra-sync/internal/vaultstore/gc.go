package vaultstore

import "context"

// GCReport counts one run of every job (admin vault gc).
type GCReport struct {
	StashItems, TrashRoots, Versions, Uploads, Marked, Deleted, Relocated, Tombstones, Accounts, RefsFixed int
	Freed                                                                                                  uint64
}

// GC runs every background job once (§10.6 admin vault gc). now = also delete dead Vault contents
// without the 7-day grace. exists reports whether sync.db still has an account (nil: skip that check).
func (s *Store) GC(ctx context.Context, now bool, exists func(context.Context, string) (bool, error)) (GCReport, error) {
	var r GCReport
	var err error
	if _, r.StashItems, err = s.ExpireStash(ctx, nil); err != nil {
		return r, err
	}
	if _, r.TrashRoots, err = s.PurgeOldTrash(ctx); err != nil {
		return r, err
	}
	if r.Versions, err = s.ExpireVersions(ctx); err != nil {
		return r, err
	}
	if r.Uploads, _, err = s.ExpireUploads(ctx); err != nil {
		return r, err
	}
	// Repair reference counts before anything unreferenced is deleted.
	if r.RefsFixed, err = s.RecountRefs(ctx, true); err != nil {
		return r, err
	}
	if r.Marked, r.Deleted, r.Freed, err = s.CollectDead(ctx, now); err != nil {
		return r, err
	}
	if r.Relocated, err = s.Relocate(ctx); err != nil {
		return r, err
	}
	if r.Tombstones, err = s.CompactTombstones(ctx); err != nil {
		return r, err
	}
	if r.Accounts, err = s.CleanupAccounts(ctx, exists); err != nil {
		return r, err
	}
	return r, s.RecountUsage(ctx)
}
