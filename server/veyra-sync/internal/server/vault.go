package server

import (
	"context"
	"encoding/base64"
	"errors"
	"io"
	"io/fs"
	"net/http"
	"os"
	"strconv"
	"sync"
	"time"

	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/internal/vaultstore"
	vpb "github.com/TheWanderingEngineer/veyra/server/veyra-sync/syncpb/vaultpb"
	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/vaultcrypto"
)

// Veyra Vault and Stash HTTP API (docs/VAULT_SPEC.md §6). Same authentication, wire format and error
// body as Sync; chunk bodies are raw bytes.

// AttachVault enables the Vault and Stash routes on this server (nil keeps them answering 503).
func (s *Server) AttachVault(v *vaultstore.Store) { s.vault = v }

// VaultEnabled reports whether /v1/vault/* and /v1/stash/* are served.
func (s *Server) VaultEnabled() bool { return s.vault != nil }

// vaultStatus maps the codes of §13 to HTTP statuses.
var vaultStatus = map[string]int{
	"bad_request": 400, "bad_chunk_length": 400, "meta_too_large": 400, "content_wrong_area": 400,
	"not_found": 404, "content_not_found": 404,
	"version_conflict": 409, "upload_mismatch": 409, "upload_committed": 409, "chunk_mismatch": 409, "chunks_missing": 409, "item_exists": 409,
	"resync_required":     410,
	"request_too_large":   413,
	"chunk_hash_mismatch": 422, "manifest_mismatch": 422,
	"too_many_uploads": 429, "rate_limited": 429,
	"quota_exceeded": 507, "insufficient_storage": 507, "too_many_nodes": 507, "stash_full": 507,
	"vault_unavailable": 503,
}

// vaultErr turns a store error into an API error (unknown errors are logged and answer 500).
func (s *Server) vaultErr(w http.ResponseWriter, r *http.Request, err error) {
	var ae *apiError
	if errors.As(err, &ae) {
		writeErr(w, r, ae)
		return
	}
	var ve *vaultstore.Error
	if errors.As(err, &ve) {
		st, ok := vaultStatus[ve.Code]
		if !ok {
			st = http.StatusBadRequest
		}
		e := errf(st, ve.Code, ve.Msg)
		if st == http.StatusTooManyRequests {
			e.retryAfter = 5
		}
		writeErr(w, r, e)
		return
	}
	if vaultstore.IsNoSpace(err) {
		writeErr(w, r, errf(http.StatusInsufficientStorage, "insufficient_storage", "the server's disk is full"))
		return
	}
	if errors.Is(err, context.Canceled) {
		return
	}
	s.log.Error("vault request failed", "route", r.Pattern, "err", logSafe(err))
	writeErr(w, r, errInternal)
}

// logSafe is an error's text without file paths (they hold content IDs; logs never carry IDs, §10.8).
func logSafe(err error) string {
	var pe *fs.PathError
	if errors.As(err, &pe) {
		return pe.Op + ": " + pe.Err.Error()
	}
	var le *os.LinkError
	if errors.As(err, &le) {
		return le.Op + ": " + le.Err.Error()
	}
	return err.Error()
}

var errVaultOff = errf(http.StatusServiceUnavailable, "vault_unavailable", "this server has no Vault (switched off, or its folders are missing)")

// vaultRoute wraps an authenticated Vault handler: 503 while the Vault is off.
func (s *Server) vaultRoute(h http.HandlerFunc) http.Handler {
	return s.authenticated(func(w http.ResponseWriter, r *http.Request) {
		if s.vault == nil {
			writeErr(w, r, errVaultOff)
			return
		}
		h(w, r)
	})
}

func (s *Server) vaultRoutes(mux *http.ServeMux) {
	v := s.vaultRoute
	mux.Handle("GET /v1/vault/info", v(s.handleVaultInfo))
	mux.Handle("GET /v1/vault/keyring", v(s.handleGetKeyring))
	mux.Handle("PUT /v1/vault/keyring", v(s.handlePutKeyring))
	mux.Handle("GET /v1/vault/prefs", v(s.handleGetPrefs))
	mux.Handle("PUT /v1/vault/prefs", v(s.handlePutPrefs))
	mux.Handle("POST /v1/vault/uploads", v(s.handleCreateUpload))
	mux.Handle("GET /v1/vault/uploads/{content_id}", v(s.handleGetUpload))
	mux.Handle("PUT /v1/vault/uploads/{content_id}/chunks/{index}", v(s.handlePutChunk))
	mux.Handle("POST /v1/vault/uploads/{content_id}/commit", v(s.handleCommit))
	mux.Handle("DELETE /v1/vault/uploads/{content_id}", v(s.handleAbortUpload))
	mux.Handle("GET /v1/vault/contents/{content_id}", v(s.handleGetContent))
	mux.Handle("GET /v1/vault/contents/{content_id}/chunks/{index}", v(s.handleGetChunk))
	mux.Handle("POST /v1/vault/contents/small", v(s.handleSmallContents))
	mux.Handle("GET /v1/vault/changes", v(s.handleVaultChanges))
	mux.Handle("GET /v1/vault/nodes/{node_id}", v(s.handleGetNode))
	mux.Handle("GET /v1/vault/nodes/{node_id}/versions", v(s.handleVersions))
	mux.Handle("POST /v1/vault/nodes/batch", v(s.handleNodeBatch))
	mux.Handle("DELETE /v1/vault/trash", v(s.handleEmptyTrash))

	mux.Handle("GET /v1/stash/settings", v(s.handleGetStashSettings))
	mux.Handle("PUT /v1/stash/settings", v(s.handlePutStashSettings))
	mux.Handle("GET /v1/stash/changes", v(s.handleStashChanges))
	mux.Handle("POST /v1/stash/items", v(s.handleCreateStashItem))
	mux.Handle("PATCH /v1/stash/items/{item_id}", v(s.handleUpdateStashItem))
	mux.Handle("DELETE /v1/stash/items/{item_id}", v(s.handleDeleteStashItem))
	mux.Handle("DELETE /v1/stash/items", v(s.handleClearStash))
	mux.Handle("POST /v1/stash/items/{item_id}/to-vault", v(s.handleStashToVault))
}

// ---- events ----

func (s *Server) vaultEvent(acc string, seq uint64) {
	if seq > 0 {
		s.hub.publishVault(acc, event{name: "vault", data: map[string]uint64{"seq": seq}})
	}
}

func (s *Server) stashEvent(acc string, seq uint64, ttl uint32) {
	if seq > 0 {
		s.hub.publishVault(acc, event{name: "stash", data: map[string]uint64{"seq": seq, "ttl_seconds": uint64(ttl)}})
	}
}

func (s *Server) stashTTL(ctx context.Context, acc string) uint32 {
	h, err := s.vault.Heads(ctx, acc)
	if err != nil {
		return 0
	}
	return h.StashTTL
}

// ---- chunk concurrency (§6.1: 6 chunk transfers per device; 32 chunk writes server-wide) ----

type chunkSlots struct {
	mu sync.Mutex
	m  map[string]int
}

func (c *chunkSlots) acquire(dev string, limit int) bool {
	c.mu.Lock()
	defer c.mu.Unlock()
	if c.m == nil {
		c.m = map[string]int{}
	}
	if c.m[dev] >= limit {
		return false
	}
	c.m[dev]++
	return true
}

func (c *chunkSlots) release(dev string) {
	c.mu.Lock()
	defer c.mu.Unlock()
	if c.m[dev]--; c.m[dev] <= 0 {
		delete(c.m, dev)
	}
}

func (s *Server) chunkSlot(w http.ResponseWriter, r *http.Request) (func(), bool) {
	dev := authFrom(r).deviceID
	if !s.chunks.acquire(dev, s.cfg.ChunkTransfersPerDevice) {
		writeErr(w, r, &apiError{status: http.StatusTooManyRequests, code: "rate_limited", msg: "too many chunk transfers at once for this device", retryAfter: 1})
		return nil, false
	}
	return func() { s.chunks.release(dev) }, true
}

// ---- conversions ----

func nodeMsg(n *vaultstore.Node) *vpb.Node {
	if n == nil {
		return nil
	}
	if n.Deleted {
		return &vpb.Node{NodeId: n.NodeID, Seq: n.Seq, Deleted: true}
	}
	return &vpb.Node{NodeId: n.NodeID, ParentId: n.ParentID, Folder: n.Folder, Version: n.Version, Seq: n.Seq, NameTag: n.NameTag, Meta: n.Meta,
		MetaGen: n.MetaGen, ContentId: n.ContentID, ThumbId: n.ThumbID, StoredBytes: n.StoredBytes, TrashedAtMs: n.TrashedMs, PurgeAtMs: n.PurgeAtMs,
		CreatedAtMs: n.CreatedMs, ModifiedAtMs: n.ModifiedMs, CreatedBy: n.CreatedBy, ModifiedBy: n.ModifiedBy, Versions: n.Versions, Damaged: n.Damaged}
}

func opResultMsg(opID []byte, r *vaultstore.OpResult) *vpb.NodeOpResult {
	if r == nil {
		return nil
	}
	return &vpb.NodeOpResult{OpId: opID, Status: vpb.NodeOpResult_Status(r.Status), Node: nodeMsg(r.Node), Current: nodeMsg(r.Current),
		Error: r.Error, ExistingNodeId: r.ExistingNodeID, Replayed: r.Replayed, PurgedNodes: r.PurgedNodes}
}

func stashMsg(it *vaultstore.StashItem) *vpb.StashItem {
	if it == nil {
		return nil
	}
	if it.Deleted {
		return &vpb.StashItem{ItemId: it.ItemID, Seq: it.Seq, Deleted: true}
	}
	return &vpb.StashItem{ItemId: it.ItemID, Version: it.Version, Seq: it.Seq, Meta: it.Meta, MetaGen: it.MetaGen, ContentId: it.ContentID,
		ThumbId: it.ThumbID, StoredBytes: it.StoredBytes, CreatedAtMs: it.CreatedMs, ExpiresAtMs: it.ExpiresMs, CreatedBy: it.CreatedBy}
}

func uploadMsg(st *vaultstore.UploadStatus) *vpb.UploadStatus {
	return &vpb.UploadStatus{ContentId: st.ContentID, Area: vpb.Area(st.Area), CipherSize: st.CipherSize, ChunkCount: st.ChunkCount,
		State: vpb.UploadStatus_State(st.State), Received: st.Received, ReceivedCount: st.ReceivedCount, ExpiresAtMs: st.ExpiresMs}
}

func contentMsg(c *vaultstore.Content, hashes bool) *vpb.Content {
	m := &vpb.Content{ContentId: c.ContentID, Area: vpb.Area(c.Area), State: vpb.Content_State(c.State), CipherSize: c.CipherSize,
		ChunkCount: c.ChunkCount, ManifestHash: c.ManifestHash, CommittedAtMs: c.CommittedMs}
	if hashes && c.State != vaultstore.StateUploading {
		m.ChunkHashes = c.ChunkHashes
	}
	return m
}

// nodeOpFrom converts a wire op; ok is false for a malformed op (no op_id, no op).
func nodeOpFrom(op *vpb.NodeOp) (vaultstore.NodeOp, bool) {
	if op == nil || len(op.OpId) != 16 {
		return vaultstore.NodeOp{}, false
	}
	o := vaultstore.NodeOp{OpID: op.OpId}
	switch {
	case op.GetCreate() != nil:
		c := op.GetCreate()
		o.Kind, o.NodeID, o.ParentID, o.Folder, o.NameTag, o.Meta, o.ContentID, o.ThumbID = vaultstore.OpCreate, c.NodeId, c.ParentId, c.Folder, c.NameTag, c.Meta, c.ContentId, c.ThumbId
	case op.GetUpdate() != nil:
		u := op.GetUpdate()
		o.Kind, o.NodeID, o.ExpectedVersion, o.ParentID, o.NameTag, o.Meta, o.ContentID, o.ThumbID, o.Trashed = vaultstore.OpUpdate, u.NodeId, u.ExpectedVersion, u.ParentId, u.NameTag, u.Meta, u.ContentId, u.ThumbId, u.Trashed
	case op.GetPurge() != nil:
		p := op.GetPurge()
		o.Kind, o.NodeID, o.ExpectedVersion = vaultstore.OpPurge, p.NodeId, p.ExpectedVersion
	default:
		return o, false
	}
	return o, true
}

func stashCreateFrom(r *vpb.CreateStashItemRequest) *vaultstore.StashCreate {
	return &vaultstore.StashCreate{OpID: r.OpId, ItemID: r.ItemId, Meta: r.Meta, ContentID: r.ContentId, ThumbID: r.ThumbId}
}

func (s *Server) nowMs() int64 { return s.cfg.Now().UnixMilli() }

// ---- info, keyring, prefs ----

func (s *Server) vaultLimits() *vpb.VaultLimits {
	l := s.vault.Limits()
	return &vpb.VaultLimits{
		ChunkSize: vaultcrypto.ChunkSize, MaxFileBytes: l.MaxFileBytes, MaxStashItemBytes: l.MaxStashItemBytes, MaxMetaBytes: vaultcrypto.MaxMetaBytes,
		MaxBatchOps: uint32(s.cfg.MaxNodeOps), MaxNodes: uint64(l.MaxNodes), MaxDepth: uint32(l.MaxDepth), MaxOpenUploads: uint32(l.MaxOpenUploads),
		UploadExpirySeconds: uint32(l.UploadExpiry.Seconds()), TrashRetentionSeconds: uint32(l.TrashRetention.Seconds()),
		VersionRetentionSeconds: uint32(l.VersionRetention.Seconds()), MaxVersions: uint32(l.MaxVersions),
		MaxParallelChunks: uint32(s.cfg.ChunkTransfersPerDevice), MaxStashItems: uint32(l.MaxStashItems),
		StashMinTtlSeconds: uint32(l.StashMinTTL.Seconds()), StashMaxTtlSeconds: uint32(l.StashMaxTTL.Seconds()),
		StashDefaultTtlSeconds: uint32(l.StashDefaultTTL.Seconds()), MaxSmallContents: uint32(l.MaxSmallContents),
		MaxSmallContentBytes: uint32(l.MaxSmallContentBytes), MaxPage: uint32(s.cfg.MaxPage),
	}
}

func usageMsg(u *vaultstore.Usage) *vpb.Usage {
	return &vpb.Usage{VaultBytes: u.VaultBytes, TrashBytes: u.TrashBytes, VersionsBytes: u.VersionsBytes, StashBytes: u.StashBytes,
		UploadsBytes: u.UploadsBytes, UsedBytes: u.UsedBytes, QuotaBytes: u.QuotaBytes, DiskTotalBytes: u.DiskTotal, DiskFreeBytes: u.DiskFree,
		ReserveBytes: u.Reserve, AvailableBytes: u.Available, CapacityBytes: u.Capacity, StashQuotaBytes: u.StashQuota, DamagedContents: u.Damaged}
}

func (s *Server) handleVaultInfo(w http.ResponseWriter, r *http.Request) {
	a := authFrom(r)
	h, err := s.vault.Heads(r.Context(), a.accountID)
	if err != nil {
		s.vaultErr(w, r, err)
		return
	}
	u, err := s.vault.Usage(r.Context(), a.accountID)
	if err != nil {
		s.vaultErr(w, r, err)
		return
	}
	writeMsg(w, r, http.StatusOK, &vpb.VaultInfo{Enabled: true, Limits: s.vaultLimits(), Usage: usageMsg(u), VaultSeq: h.VaultSeq, StashSeq: h.StashSeq,
		KeyringVersion: h.KeyringVersion, PrefsVersion: h.PrefsVersion, NowMs: s.nowMs(), StashTtlSeconds: h.StashTTL})
}

func (s *Server) handleGetKeyring(w http.ResponseWriter, r *http.Request) {
	o, err := s.vault.GetKeyring(r.Context(), authFrom(r).accountID)
	if err != nil {
		s.vaultErr(w, r, err)
		return
	}
	writeMsg(w, r, http.StatusOK, &vpb.Keyring{Version: o.Version, Envelope: o.Envelope, ModifiedAtMs: o.ModifiedMs, ModifiedBy: o.ModifiedBy})
}

func (s *Server) handlePutKeyring(w http.ResponseWriter, r *http.Request) {
	a := authFrom(r)
	var req vpb.PutKeyringRequest
	if err := decode(w, r, &req, 128<<10); err != nil {
		writeErr(w, r, err)
		return
	}
	o, err := s.vault.PutKeyring(r.Context(), a.accountID, a.deviceID, req.ExpectedVersion, req.Envelope)
	if err != nil {
		s.vaultErr(w, r, err)
		return
	}
	s.hub.publishVault(a.accountID, event{name: "keyring", data: map[string]uint64{"version": o.Version}})
	writeMsg(w, r, http.StatusOK, &vpb.Keyring{Version: o.Version, Envelope: o.Envelope, ModifiedAtMs: o.ModifiedMs, ModifiedBy: o.ModifiedBy})
}

func (s *Server) handleGetPrefs(w http.ResponseWriter, r *http.Request) {
	o, err := s.vault.GetPrefs(r.Context(), authFrom(r).accountID)
	if err != nil {
		s.vaultErr(w, r, err)
		return
	}
	writeMsg(w, r, http.StatusOK, &vpb.Prefs{Version: o.Version, Envelope: o.Envelope, ModifiedAtMs: o.ModifiedMs, ModifiedBy: o.ModifiedBy})
}

func (s *Server) handlePutPrefs(w http.ResponseWriter, r *http.Request) {
	a := authFrom(r)
	var req vpb.PutPrefsRequest
	if err := decode(w, r, &req, 128<<10); err != nil {
		writeErr(w, r, err)
		return
	}
	o, err := s.vault.PutPrefs(r.Context(), a.accountID, a.deviceID, req.ExpectedVersion, req.Envelope)
	if err != nil {
		s.vaultErr(w, r, err)
		return
	}
	s.hub.publishVault(a.accountID, event{name: "prefs", data: map[string]uint64{"version": o.Version}})
	writeMsg(w, r, http.StatusOK, &vpb.Prefs{Version: o.Version, Envelope: o.Envelope, ModifiedAtMs: o.ModifiedMs, ModifiedBy: o.ModifiedBy})
}

// ---- uploads ----

func (s *Server) handleCreateUpload(w http.ResponseWriter, r *http.Request) {
	a := authFrom(r)
	var req vpb.CreateUploadRequest
	if err := decode(w, r, &req, 4<<10); err != nil {
		writeErr(w, r, err)
		return
	}
	st, err := s.vault.CreateUpload(r.Context(), a.accountID, req.ContentId, int(req.Area), req.CipherSize, req.ChunkCount)
	if err != nil {
		s.vaultErr(w, r, err)
		return
	}
	writeMsg(w, r, http.StatusOK, uploadMsg(st))
}

func (s *Server) handleGetUpload(w http.ResponseWriter, r *http.Request) {
	st, err := s.vault.GetUpload(r.Context(), authFrom(r).accountID, r.PathValue("content_id"))
	if err != nil {
		s.vaultErr(w, r, err)
		return
	}
	writeMsg(w, r, http.StatusOK, uploadMsg(st))
}

func chunkIndex(r *http.Request) (uint32, bool) {
	n, err := strconv.ParseUint(r.PathValue("index"), 10, 32)
	return uint32(n), err == nil && n < vaultcrypto.MaxChunks
}

func (s *Server) handlePutChunk(w http.ResponseWriter, r *http.Request) {
	a := authFrom(r)
	index, ok := chunkIndex(r)
	if !ok {
		writeErr(w, r, errBadRequest("invalid chunk index"))
		return
	}
	sha, err := base64.RawURLEncoding.DecodeString(r.Header.Get("Veyra-Chunk-Sha256"))
	if err != nil || len(sha) != 32 {
		writeErr(w, r, errBadRequest("Veyra-Chunk-Sha256 must be the b64u SHA-256 of the body"))
		return
	}
	if r.ContentLength < 0 || r.ContentLength > vaultcrypto.MaxChunkCipher {
		writeErr(w, r, errf(http.StatusBadRequest, "bad_chunk_length", "a chunk needs an exact Content-Length of at most 4,259,881 bytes"))
		return
	}
	release, ok := s.chunkSlot(w, r)
	if !ok {
		return
	}
	defer release()
	select {
	case s.chunkWrites <- struct{}{}:
		defer func() { <-s.chunkWrites }()
	case <-r.Context().Done():
		return
	}
	rc := http.NewResponseController(w)
	_ = rc.SetReadDeadline(time.Now().Add(s.cfg.ChunkTimeout))
	_ = rc.SetWriteDeadline(time.Now().Add(s.cfg.ChunkTimeout))
	ack, err := s.vault.PutChunk(r.Context(), a.accountID, r.PathValue("content_id"), index, r.ContentLength, sha, r.Body)
	if err != nil {
		if vaultstore.CodeOf(err) == "chunk_hash_mismatch" || vaultstore.CodeOf(err) == "bad_chunk_length" {
			_, _ = io.Copy(io.Discard, io.LimitReader(r.Body, r.ContentLength)) // keep the connection usable
		}
		s.vaultErr(w, r, err)
		return
	}
	writeMsg(w, r, http.StatusOK, &vpb.ChunkAck{Index: ack.Index, ReceivedCount: ack.ReceivedCount, Replayed: ack.Replayed})
}

func (s *Server) handleCommit(w http.ResponseWriter, r *http.Request) {
	a := authFrom(r)
	var req vpb.CommitUploadRequest
	if err := decode(w, r, &req, s.cfg.MaxRequestBytes); err != nil {
		writeErr(w, r, err)
		return
	}
	var op *vaultstore.NodeOp
	if req.Node != nil {
		o, ok := nodeOpFrom(req.Node)
		if !ok {
			writeErr(w, r, errBadRequest("node op needs a 16-byte op_id and an op"))
			return
		}
		op = &o
	}
	var item *vaultstore.StashCreate
	if req.StashItem != nil {
		item = stashCreateFrom(req.StashItem)
	}
	res, err := s.vault.Commit(r.Context(), a.accountID, a.deviceID, r.PathValue("content_id"), req.ManifestHash, op, item)
	if err != nil {
		s.vaultErr(w, r, err)
		return
	}
	s.vaultEvent(a.accountID, res.VaultSeq)
	if res.StashSeq > 0 {
		s.stashEvent(a.accountID, res.StashSeq, s.stashTTL(r.Context(), a.accountID))
	}
	resp := &vpb.CommitUploadResponse{Content: contentMsg(res.Content, false), StashItem: stashMsg(res.StashItem), StashError: res.StashError}
	if op != nil {
		resp.NodeResult = opResultMsg(op.OpID, res.NodeResult)
	}
	if res.StashError != "" {
		resp.StashItem = nil
	}
	writeMsg(w, r, http.StatusOK, resp)
}

func (s *Server) handleAbortUpload(w http.ResponseWriter, r *http.Request) {
	st, err := s.vault.AbortUpload(r.Context(), authFrom(r).accountID, r.PathValue("content_id"))
	if err != nil {
		s.vaultErr(w, r, err)
		return
	}
	writeMsg(w, r, http.StatusOK, uploadMsg(st))
}

// ---- contents ----

func (s *Server) handleGetContent(w http.ResponseWriter, r *http.Request) {
	c, err := s.vault.GetContent(r.Context(), authFrom(r).accountID, r.PathValue("content_id"))
	if err != nil {
		s.vaultErr(w, r, err)
		return
	}
	writeMsg(w, r, http.StatusOK, contentMsg(c, r.URL.Query().Get("hashes") == "1"))
}

func (s *Server) handleGetChunk(w http.ResponseWriter, r *http.Request) {
	a := authFrom(r)
	index, ok := chunkIndex(r)
	if !ok {
		writeErr(w, r, errBadRequest("invalid chunk index"))
		return
	}
	id := r.PathValue("content_id")
	etag := `"` + id + "." + strconv.FormatUint(uint64(index), 10) + `"`
	release, ok := s.chunkSlot(w, r)
	if !ok {
		return
	}
	defer release()
	cr, err := s.vault.OpenChunk(r.Context(), a.accountID, id, index)
	if err != nil {
		s.vaultErr(w, r, err)
		return
	}
	defer cr.Close()
	h := w.Header()
	h.Set("ETag", etag)
	h.Set("Veyra-Chunk-Sha256", base64.RawURLEncoding.EncodeToString(cr.SHA256))
	h.Set("Cache-Control", "no-store")
	if r.Header.Get("If-None-Match") == etag {
		w.WriteHeader(http.StatusNotModified)
		return
	}
	h.Set("Content-Type", "application/octet-stream")
	h.Set("Content-Length", strconv.FormatInt(cr.Length, 10))
	rc := http.NewResponseController(w)
	_ = rc.SetWriteDeadline(time.Now().Add(s.cfg.ChunkTimeout))
	w.WriteHeader(http.StatusOK)
	bp := chunkBufPool.Get().(*[]byte)
	defer chunkBufPool.Put(bp)
	_, _ = io.CopyBuffer(w, io.LimitReader(cr, cr.Length), *bp)
}

var chunkBufPool = sync.Pool{New: func() any { b := make([]byte, 256<<10); return &b }}

func (s *Server) handleSmallContents(w http.ResponseWriter, r *http.Request) {
	a := authFrom(r)
	var req vpb.SmallContentsRequest
	if err := decode(w, r, &req, 64<<10); err != nil {
		writeErr(w, r, err)
		return
	}
	if len(req.ContentIds) == 0 || len(req.ContentIds) > s.vault.Limits().MaxSmallContents {
		writeErr(w, r, errBadRequest("1.."+strconv.Itoa(s.vault.Limits().MaxSmallContents)+" content_ids"))
		return
	}
	items, missing, err := s.vault.SmallContents(r.Context(), a.accountID, req.ContentIds)
	if err != nil {
		s.vaultErr(w, r, err)
		return
	}
	resp := &vpb.SmallContentsResponse{Missing: missing}
	for _, it := range items {
		resp.Items = append(resp.Items, &vpb.SmallContent{ContentId: it.ContentID, Chunk: it.Chunk, ChunkSha256: it.SHA256})
	}
	writeMsg(w, r, http.StatusOK, resp)
}

// ---- feed, nodes ----

// pageParams reads since, limit and purged like Sync's changes route.
func (s *Server) pageParams(r *http.Request) (since, purged uint64, limit int, err error) {
	q := r.URL.Query()
	if v := q.Get("since"); v != "" {
		if since, err = strconv.ParseUint(v, 10, 64); err != nil {
			return 0, 0, 0, errBadRequest("invalid since")
		}
	}
	limit = s.cfg.DefaultPage
	if l := q.Get("limit"); l != "" {
		n, e := strconv.Atoi(l)
		if e != nil || n < 1 {
			return 0, 0, 0, errBadRequest("invalid limit")
		}
		limit = min(n, s.cfg.MaxPage)
	}
	if p := q.Get("purged"); p != "" {
		if purged, err = strconv.ParseUint(p, 10, 64); err != nil {
			return 0, 0, 0, errBadRequest("invalid purged")
		}
	}
	return since, purged, limit, nil
}

func (s *Server) handleVaultChanges(w http.ResponseWriter, r *http.Request) {
	since, purged, limit, err := s.pageParams(r)
	if err != nil {
		writeErr(w, r, err)
		return
	}
	nodes, pg, err := s.vault.VaultChanges(r.Context(), authFrom(r).accountID, since, purged, limit)
	if err != nil {
		s.vaultErr(w, r, err)
		return
	}
	resp := &vpb.VaultChanges{More: pg.More, NextSince: pg.NextSince, HeadSeq: pg.Head, PurgedSeq: pg.Purged, NowMs: s.nowMs()}
	for _, n := range nodes {
		resp.Nodes = append(resp.Nodes, nodeMsg(n))
	}
	writeMsg(w, r, http.StatusOK, resp)
}

func (s *Server) handleGetNode(w http.ResponseWriter, r *http.Request) {
	n, err := s.vault.GetNode(r.Context(), authFrom(r).accountID, r.PathValue("node_id"))
	if err != nil {
		s.vaultErr(w, r, err)
		return
	}
	writeMsg(w, r, http.StatusOK, nodeMsg(n))
}

func (s *Server) handleVersions(w http.ResponseWriter, r *http.Request) {
	vs, err := s.vault.Versions(r.Context(), authFrom(r).accountID, r.PathValue("node_id"))
	if err != nil {
		s.vaultErr(w, r, err)
		return
	}
	resp := &vpb.VersionsResponse{}
	for _, v := range vs {
		resp.Versions = append(resp.Versions, &vpb.NodeVersion{Version: v.Version, ParentId: v.ParentID, Folder: v.Folder, Meta: v.Meta,
			ContentId: v.ContentID, ThumbId: v.ThumbID, StoredBytes: v.StoredBytes, ReplacedAtMs: v.ReplacedMs, ReplacedBy: v.ReplacedBy, ExpiresAtMs: v.ExpiresMs})
	}
	writeMsg(w, r, http.StatusOK, resp)
}

func (s *Server) handleNodeBatch(w http.ResponseWriter, r *http.Request) {
	a := authFrom(r)
	var req vpb.NodeBatchRequest
	if err := decode(w, r, &req, s.cfg.MaxRequestBytes); err != nil {
		writeErr(w, r, err)
		return
	}
	if len(req.Ops) == 0 || len(req.Ops) > s.cfg.MaxNodeOps {
		writeErr(w, r, errBadRequest("a batch needs 1.."+strconv.Itoa(s.cfg.MaxNodeOps)+" ops"))
		return
	}
	ops := make([]vaultstore.NodeOp, len(req.Ops))
	seen := map[string]bool{}
	for i, op := range req.Ops {
		o, ok := nodeOpFrom(op)
		if !ok || seen[string(op.OpId)] {
			writeErr(w, r, errBadRequest("op "+strconv.Itoa(i)+": needs a unique 16-byte op_id and an op"))
			return
		}
		seen[string(op.OpId)] = true
		ops[i] = o
	}
	results, head, err := s.vault.ApplyNodeOps(r.Context(), a.accountID, a.deviceID, ops)
	if err != nil {
		s.vaultErr(w, r, err)
		return
	}
	resp := &vpb.NodeBatchResponse{Seq: head}
	applied := false
	for i := range results {
		resp.Results = append(resp.Results, opResultMsg(ops[i].OpID, &results[i]))
		applied = applied || (results[i].Status == vaultstore.Applied && !results[i].Replayed)
	}
	if applied {
		s.vaultEvent(a.accountID, head)
	}
	writeMsg(w, r, http.StatusOK, resp)
}

func (s *Server) handleEmptyTrash(w http.ResponseWriter, r *http.Request) {
	a := authFrom(r)
	roots, nodes, head, err := s.vault.EmptyTrash(r.Context(), a.accountID, a.deviceID)
	if err != nil {
		s.vaultErr(w, r, err)
		return
	}
	if roots > 0 {
		s.vaultEvent(a.accountID, head)
	}
	writeMsg(w, r, http.StatusOK, &vpb.EmptyTrashResponse{PurgedRoots: roots, PurgedNodes: nodes, Seq: head})
}
