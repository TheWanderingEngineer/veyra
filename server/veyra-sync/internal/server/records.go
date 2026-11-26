package server

import (
	"errors"
	"net/http"
	"strconv"

	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/internal/store"
	pb "github.com/TheWanderingEngineer/veyra/server/veyra-sync/syncpb"
)

func recordMsg(r *store.Record) *pb.Record {
	return &pb.Record{RecordId: r.RecordID, Version: r.Version, Seq: r.Seq, Deleted: r.Deleted, Payload: r.Payload, ModifiedAtMs: r.ModifiedMs, ExpiresAtMs: r.ExpiresMs}
}

func collectionParam(w http.ResponseWriter, r *http.Request) (string, bool) {
	c := r.PathValue("c")
	if !collectionRe.MatchString(c) {
		writeErr(w, r, errBadRequest("invalid collection name"))
		return "", false
	}
	return c, true
}

func (s *Server) handleCollections(w http.ResponseWriter, r *http.Request) {
	cs, err := s.store.Collections(r.Context(), authFrom(r).accountID)
	if err != nil {
		writeErr(w, r, errInternal)
		return
	}
	resp := &pb.CollectionsResponse{}
	for _, c := range cs {
		resp.Collections = append(resp.Collections, &pb.CollectionInfo{Name: c.Name, Seq: c.Seq, PurgedSeq: c.PurgedSeq, Records: uint64(c.Records), Bytes: uint64(c.Bytes)})
	}
	writeMsg(w, r, http.StatusOK, resp)
}

func (s *Server) handleChanges(w http.ResponseWriter, r *http.Request) {
	coll, ok := collectionParam(w, r)
	if !ok {
		return
	}
	q := r.URL.Query()
	since, err := strconv.ParseUint(q.Get("since"), 10, 64)
	if q.Get("since") == "" {
		since, err = 0, nil
	}
	if err != nil {
		writeErr(w, r, errBadRequest("invalid since"))
		return
	}
	limit := s.cfg.DefaultPage
	if l := q.Get("limit"); l != "" {
		n, err := strconv.Atoi(l)
		if err != nil || n < 1 {
			writeErr(w, r, errBadRequest("invalid limit"))
			return
		}
		limit = min(n, s.cfg.MaxPage)
	}
	// purged: full-read continuation (§6, §12.4), the purged_seq of the full read's first page.
	var purged uint64
	if p := q.Get("purged"); p != "" {
		if purged, err = strconv.ParseUint(p, 10, 64); err != nil {
			writeErr(w, r, errBadRequest("invalid purged"))
			return
		}
	}
	recs, head, more, err := s.store.ChangesFrom(r.Context(), authFrom(r).accountID, coll, since, purged, limit)
	if errors.Is(err, store.ErrResync) {
		writeErr(w, r, errf(http.StatusGone, "resync_required", "changes before the purge horizon are gone; do a full resync"))
		return
	} else if err != nil {
		writeErr(w, r, errInternal)
		return
	}
	resp := &pb.ChangesResponse{Seq: head.Seq, More: more, NextSince: since, PurgedSeq: head.PurgedSeq}
	for i := range recs {
		resp.Records = append(resp.Records, recordMsg(&recs[i]))
	}
	if len(recs) > 0 {
		resp.NextSince = recs[len(recs)-1].Seq
	}
	if !more && head.Seq > resp.NextSince {
		// Last page: records and head come from one read transaction, so the reader has everything up
		// to the head. Jump there, so a cursor never stays below purged_seq when the newest records were
		// compacted away (it would get 410 on every later sync).
		resp.NextSince = head.Seq
	}
	writeMsg(w, r, http.StatusOK, resp)
}

func (s *Server) handleBatch(w http.ResponseWriter, r *http.Request) {
	coll, ok := collectionParam(w, r)
	if !ok {
		return
	}
	a := authFrom(r)
	var req pb.BatchRequest
	if err := decode(w, r, &req, s.cfg.MaxRequestBytes); err != nil {
		writeErr(w, r, err)
		return
	}
	if len(req.Ops) == 0 || len(req.Ops) > s.cfg.MaxBatchOps {
		writeErr(w, r, errBadRequest("a batch needs 1.."+strconv.Itoa(s.cfg.MaxBatchOps)+" ops"))
		return
	}
	ops := make([]store.WriteOp, len(req.Ops))
	seen := map[string]bool{}
	for i, op := range req.Ops {
		if len(op.OpId) != 16 || !recordIDRe.MatchString(op.RecordId) || len(op.Payload) == 0 {
			writeErr(w, r, errBadRequest("op "+strconv.Itoa(i)+": needs a 16-byte op_id, a valid record_id and a payload"))
			return
		}
		if seen[string(op.OpId)] {
			writeErr(w, r, errBadRequest("op "+strconv.Itoa(i)+": duplicate op_id in batch"))
			return
		}
		seen[string(op.OpId)] = true
		if op.TtlSeconds > 366*24*3600 {
			writeErr(w, r, errBadRequest("op "+strconv.Itoa(i)+": ttl too long"))
			return
		}
		ops[i] = store.WriteOp{OpID: op.OpId, RecordID: op.RecordId, ExpectedVersion: op.ExpectedVersion, Deleted: op.Deleted, Payload: op.Payload, TTLSeconds: op.TtlSeconds}
	}
	results, head, err := s.store.ApplyBatch(r.Context(), a.accountID, coll, ops, store.BatchLimits{
		MaxRecordBytes: s.cfg.MaxRecordBytes, MaxCollections: s.cfg.MaxCollections, QuotaBytes: s.cfg.QuotaBytes, QuotaRecords: s.cfg.QuotaRecords,
	})
	if errors.Is(err, store.ErrTooMany) {
		writeErr(w, r, errf(http.StatusInsufficientStorage, "quota_exceeded", "too many collections"))
		return
	} else if err != nil {
		s.log.Error("batch failed", "err", err)
		writeErr(w, r, errInternal)
		return
	}
	resp := &pb.BatchResponse{Seq: head}
	applied := false
	for i, res := range results {
		wr := &pb.WriteResult{OpId: req.Ops[i].OpId, Version: res.Version, Seq: res.Seq, Error: res.Error, Replayed: res.Replayed}
		switch res.Status {
		case store.Applied:
			wr.Status = pb.WriteResult_APPLIED
			applied = applied || !res.Replayed
		case store.Conflict:
			wr.Status = pb.WriteResult_CONFLICT
			if res.Current != nil {
				wr.Current = recordMsg(res.Current)
			}
		default:
			wr.Status = pb.WriteResult_REJECTED
		}
		resp.Results = append(resp.Results, wr)
	}
	if applied {
		s.hub.publish(a.accountID, event{name: "change", data: map[string]any{"collection": coll, "seq": head}})
	}
	writeMsg(w, r, http.StatusOK, resp)
}

func (s *Server) handleResetCollection(w http.ResponseWriter, r *http.Request) {
	coll, ok := collectionParam(w, r)
	if !ok {
		return
	}
	a := authFrom(r)
	c, err := s.store.ResetCollection(r.Context(), a.accountID, coll)
	if err != nil {
		writeErr(w, r, errInternal)
		return
	}
	s.log.Info("collection reset")
	s.hub.publish(a.accountID, event{name: "change", data: map[string]any{"collection": coll, "seq": c.Seq, "reset": true}})
	writeMsg(w, r, http.StatusOK, &pb.CollectionInfo{Name: coll, Seq: c.Seq, PurgedSeq: c.PurgedSeq})
}
