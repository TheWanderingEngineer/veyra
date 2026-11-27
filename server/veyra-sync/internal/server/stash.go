package server

import (
	"net/http"

	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/internal/vaultstore"
	vpb "github.com/TheWanderingEngineer/veyra/server/veyra-sync/syncpb/vaultpb"
)

// Veyra Stash routes (docs/VAULT_SPEC.md §6.2, §9).

func settingsMsg(st vaultstore.StashSettings) *vpb.StashSettings {
	return &vpb.StashSettings{TtlSeconds: st.TTLSeconds, DefaultTtlSeconds: st.DefaultTTLSeconds, MinTtlSeconds: st.MinTTLSeconds,
		MaxTtlSeconds: st.MaxTTLSeconds, ModifiedAtMs: st.ModifiedMs}
}

func (s *Server) handleGetStashSettings(w http.ResponseWriter, r *http.Request) {
	st, err := s.vault.GetStashSettings(r.Context(), authFrom(r).accountID)
	if err != nil {
		s.vaultErr(w, r, err)
		return
	}
	writeMsg(w, r, http.StatusOK, settingsMsg(st))
}

func (s *Server) handlePutStashSettings(w http.ResponseWriter, r *http.Request) {
	a := authFrom(r)
	var req vpb.PutStashSettingsRequest
	if err := decode(w, r, &req, 1<<10); err != nil {
		writeErr(w, r, err)
		return
	}
	st, head, err := s.vault.PutStashSettings(r.Context(), a.accountID, req.TtlSeconds)
	if err != nil {
		s.vaultErr(w, r, err)
		return
	}
	// A shorter lifetime deletes older items now (the UI asked first, §9).
	if moved, _, err := s.vault.ExpireStash(r.Context(), []string{a.accountID}); err == nil && len(moved) > 0 {
		head = moved[0].StashSeq
	}
	s.stashEvent(a.accountID, head, st.TTLSeconds)
	writeMsg(w, r, http.StatusOK, settingsMsg(st))
}

func (s *Server) handleStashChanges(w http.ResponseWriter, r *http.Request) {
	since, purged, limit, err := s.pageParams(r)
	if err != nil {
		writeErr(w, r, err)
		return
	}
	items, pg, err := s.vault.StashChanges(r.Context(), authFrom(r).accountID, since, purged, limit)
	if err != nil {
		s.vaultErr(w, r, err)
		return
	}
	resp := &vpb.StashChanges{More: pg.More, NextSince: pg.NextSince, HeadSeq: pg.Head, PurgedSeq: pg.Purged, NowMs: s.nowMs(), TtlSeconds: pg.TTLSeconds}
	for _, it := range items {
		resp.Items = append(resp.Items, stashMsg(it))
	}
	writeMsg(w, r, http.StatusOK, resp)
}

func (s *Server) handleCreateStashItem(w http.ResponseWriter, r *http.Request) {
	a := authFrom(r)
	var req vpb.CreateStashItemRequest
	if err := decode(w, r, &req, 128<<10); err != nil {
		writeErr(w, r, err)
		return
	}
	it, head, err := s.vault.CreateStashItem(r.Context(), a.accountID, a.deviceID, stashCreateFrom(&req))
	if err != nil {
		s.vaultErr(w, r, err)
		return
	}
	s.stashEvent(a.accountID, head, s.stashTTL(r.Context(), a.accountID))
	writeMsg(w, r, http.StatusOK, stashMsg(it))
}

func (s *Server) handleUpdateStashItem(w http.ResponseWriter, r *http.Request) {
	a := authFrom(r)
	var req vpb.UpdateStashItemRequest
	if err := decode(w, r, &req, 128<<10); err != nil {
		writeErr(w, r, err)
		return
	}
	it, head, err := s.vault.UpdateStashItem(r.Context(), a.accountID, r.PathValue("item_id"), req.OpId, req.ExpectedVersion, req.Meta, req.ThumbId)
	if err != nil {
		s.vaultErr(w, r, err)
		return
	}
	s.stashEvent(a.accountID, head, s.stashTTL(r.Context(), a.accountID))
	writeMsg(w, r, http.StatusOK, stashMsg(it))
}

func (s *Server) handleDeleteStashItem(w http.ResponseWriter, r *http.Request) {
	a := authFrom(r)
	it, head, changed, err := s.vault.DeleteStashItem(r.Context(), a.accountID, r.PathValue("item_id"))
	if err != nil {
		s.vaultErr(w, r, err)
		return
	}
	if changed {
		s.stashEvent(a.accountID, head, s.stashTTL(r.Context(), a.accountID))
	}
	writeMsg(w, r, http.StatusOK, stashMsg(it))
}

func (s *Server) handleClearStash(w http.ResponseWriter, r *http.Request) {
	a := authFrom(r)
	n, head, err := s.vault.ClearStash(r.Context(), a.accountID)
	if err != nil {
		s.vaultErr(w, r, err)
		return
	}
	if n > 0 {
		s.stashEvent(a.accountID, head, s.stashTTL(r.Context(), a.accountID))
	}
	writeMsg(w, r, http.StatusOK, &vpb.ClearStashResponse{Deleted: n, Seq: head})
}

func (s *Server) handleStashToVault(w http.ResponseWriter, r *http.Request) {
	a := authFrom(r)
	var req vpb.StashToVaultRequest
	if err := decode(w, r, &req, 128<<10); err != nil {
		writeErr(w, r, err)
		return
	}
	op, ok := nodeOpFrom(req.Node)
	if !ok || op.Kind != vaultstore.OpCreate {
		writeErr(w, r, errBadRequest("needs a create op with a 16-byte op_id"))
		return
	}
	res, vaultHead, stashHead, err := s.vault.StashToVault(r.Context(), a.accountID, a.deviceID, r.PathValue("item_id"), &op)
	if err != nil {
		s.vaultErr(w, r, err)
		return
	}
	if res.Status == vaultstore.Applied && !res.Replayed {
		s.vaultEvent(a.accountID, vaultHead)
		s.stashEvent(a.accountID, stashHead, s.stashTTL(r.Context(), a.accountID))
		s.kickRelocation()
	}
	writeMsg(w, r, http.StatusOK, opResultMsg(op.OpID, res))
}
