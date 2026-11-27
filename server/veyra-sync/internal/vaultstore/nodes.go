package vaultstore

import (
	"bytes"
	"context"
	"database/sql"
	"errors"
	"regexp"

	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/vaultcrypto"
)

// Node is a Vault tree entry as the server sees it (§5.1, api.proto Node).
type Node struct {
	NodeID      string
	ParentID    string
	Folder      bool
	Version     uint64
	Seq         uint64
	NameTag     string
	Meta        []byte
	MetaGen     uint32
	ContentID   string
	ThumbID     string
	StoredBytes uint64
	TrashedMs   int64
	PurgeAtMs   int64
	CreatedMs   int64
	ModifiedMs  int64
	CreatedBy   string
	ModifiedBy  string
	Versions    uint32
	Deleted     bool
	Damaged     bool

	inTrash bool
	lastOp  []byte
}

// Op kinds.
const (
	OpCreate = 1
	OpUpdate = 2
	OpPurge  = 3
)

// NodeOp is one write of a batch (§6.4).
type NodeOp struct {
	OpID            []byte
	Kind            int
	NodeID          string
	ParentID        string
	Folder          bool // create
	NameTag         string
	Meta            []byte
	ContentID       string
	ThumbID         string
	ExpectedVersion uint64 // update, purge
	Trashed         bool   // update
}

// Op result statuses (api.proto NodeOpResult.Status).
const (
	Applied  = 1
	Conflict = 2
	Rejected = 3
)

// OpResult is api.proto NodeOpResult.
type OpResult struct {
	Status         int
	Node           *Node
	Current        *Node
	Error          string
	ExistingNodeID string
	Replayed       bool
	PurgedNodes    uint32
}

var nameTagRe = regexp.MustCompile(`^[A-Za-z0-9_-]{22}$`)

const nodeCols = `n.node_id, n.parent_id, n.folder, n.version, n.seq, n.name_tag, n.meta, n.meta_gen, n.content_id, n.thumb_id, n.trashed_ms,
 n.created_ms, n.modified_ms, n.created_by, n.modified_by, n.deleted, n.in_trash, n.last_op,
 (SELECT COUNT(*) FROM versions v WHERE v.account_id = n.account_id AND v.node_id = n.node_id),
 COALESCE((SELECT cipher_size FROM contents c WHERE c.content_id = n.content_id), 0) + COALESCE((SELECT cipher_size FROM contents c WHERE c.content_id = n.thumb_id), 0),
 EXISTS(SELECT 1 FROM contents c WHERE c.content_id IN (n.content_id, n.thumb_id) AND c.state = 4)`

func (s *Store) scanNode(sc scanner) (*Node, error) {
	n := &Node{}
	var folder, del, inTrash, damaged int64
	var ver, seq, gen, nv, stored int64
	if err := sc.Scan(&n.NodeID, &n.ParentID, &folder, &ver, &seq, &n.NameTag, &n.Meta, &gen, &n.ContentID, &n.ThumbID, &n.TrashedMs,
		&n.CreatedMs, &n.ModifiedMs, &n.CreatedBy, &n.ModifiedBy, &del, &inTrash, &n.lastOp, &nv, &stored, &damaged); err != nil {
		return nil, err
	}
	n.Folder, n.Deleted, n.inTrash, n.Damaged = folder != 0, del != 0, inTrash != 0, damaged != 0
	n.Version, n.Seq, n.MetaGen, n.Versions, n.StoredBytes = uint64(ver), uint64(seq), uint32(gen), uint32(nv), uint64(stored)
	if n.TrashedMs > 0 {
		n.PurgeAtMs = n.TrashedMs + s.lim.TrashRetention.Milliseconds()
	}
	if n.Deleted {
		*n = Node{NodeID: n.NodeID, Seq: n.Seq, Deleted: true, lastOp: n.lastOp}
	}
	return n, nil
}

func (w *wtx) node(acc, id string) (*Node, error) {
	n, err := w.s.scanNode(w.row(`SELECT `+nodeCols+` FROM nodes n WHERE n.account_id = ? AND n.node_id = ?`, acc, id))
	if errors.Is(err, sql.ErrNoRows) {
		return nil, nil
	}
	return n, err
}

// GetNode returns a node's current state (a tombstone for a purged node) or ErrNotFound.
func (s *Store) GetNode(ctx context.Context, acc, id string) (*Node, error) {
	n, err := s.scanNode(s.r.QueryRowContext(ctx, `SELECT `+nodeCols+` FROM nodes n WHERE n.account_id = ? AND n.node_id = ?`, acc, id))
	if errors.Is(err, sql.ErrNoRows) {
		return nil, ErrNotFound
	}
	return n, err
}

// ApplyNodeOps applies a batch in order in one transaction; each op applies, conflicts or is rejected on
// its own (§6.4). Returns the results and the vault head after the batch.
func (s *Store) ApplyNodeOps(ctx context.Context, acc, dev string, ops []NodeOp) ([]OpResult, uint64, error) {
	results := make([]OpResult, len(ops))
	var head uint64
	err := s.write(ctx, func(w *wtx) error {
		if _, err := w.ensureAccount(acc); err != nil {
			return err
		}
		for i := range ops {
			r, err := w.applyNodeOp(acc, dev, &ops[i])
			if err != nil {
				return err
			}
			results[i] = *r
		}
		return w.row(`SELECT vault_seq FROM accounts WHERE account_id = ?`, acc).Scan(&head)
	})
	return results, head, err
}

func rejected(code string) *OpResult { return &OpResult{Status: Rejected, Error: code} }

// applyNodeOp runs one op inside a savepoint: an op that does not apply leaves nothing behind.
func (w *wtx) applyNodeOp(acc, dev string, op *NodeOp) (*OpResult, error) {
	var res *OpResult
	err := w.savepoint(func() (bool, error) {
		var err error
		if _, err = w.ensureAccount(acc); err != nil {
			return false, err
		}
		switch op.Kind {
		case OpCreate:
			res, err = w.createNode(acc, dev, op)
		case OpUpdate:
			res, err = w.updateNode(acc, dev, op)
		case OpPurge:
			res, err = w.purgeNode(acc, dev, op)
		default:
			res = rejected("bad_request")
		}
		if err != nil {
			return false, err
		}
		return res.Status == Applied && !res.Replayed, nil
	})
	return res, err
}

func validMeta(meta []byte) (uint32, string) {
	if len(meta) > vaultcrypto.MaxMetaBytes {
		return 0, "meta_too_large"
	}
	if len(meta) < vaultcrypto.MinEnvelope {
		return 0, "bad_request"
	}
	gen, err := vaultcrypto.EnvelopeHeaderValue(meta)
	if err != nil || gen == 0 {
		return 0, "bad_request"
	}
	return gen, ""
}

func (w *wtx) basicChecks(op *NodeOp, folder bool) (uint32, string) {
	if !vaultcrypto.ValidID(op.NodeID) || (op.ParentID != "" && !vaultcrypto.ValidID(op.ParentID)) || !nameTagRe.MatchString(op.NameTag) {
		return 0, "bad_request"
	}
	if op.ParentID == op.NodeID {
		return 0, "cycle"
	}
	if folder && (op.ContentID != "" || op.ThumbID != "") {
		return 0, "bad_request"
	}
	return validMeta(op.Meta)
}

// parentCheck: "" or a live folder of the account that is not in the trash (§5.1).
func (w *wtx) parentCheck(acc, parent string) (*Node, string, error) {
	if parent == "" {
		return nil, "", nil
	}
	p, err := w.node(acc, parent)
	if err != nil {
		return nil, "", err
	}
	switch {
	case p == nil || p.Deleted:
		return nil, "parent_not_found", nil
	case !p.Folder:
		return nil, "parent_not_folder", nil
	case p.inTrash:
		return nil, "parent_trashed", nil
	}
	return p, "", nil
}

// depthAndCycle walks up from parent (<= max depth + 1 steps): the depth the parent has (root children
// have depth 1, so a node under parent has depth+1) and whether node is among parent's ancestors.
func (w *wtx) depthAndCycle(acc, parent, node string) (depth int, cycle bool, err error) {
	cur := parent
	for cur != "" {
		if cur == node {
			return depth, true, nil
		}
		depth++
		if depth > w.s.lim.MaxDepth+1 {
			return depth, false, nil
		}
		if err := w.row(`SELECT parent_id FROM nodes WHERE account_id = ? AND node_id = ?`, acc, cur).Scan(&cur); err != nil {
			if errors.Is(err, sql.ErrNoRows) {
				return depth, false, nil
			}
			return 0, false, err
		}
	}
	return depth, false, nil
}

// height of a node's subtree (0 for a file or an empty folder).
func (w *wtx) height(acc, node string) (int, error) {
	var h sql.NullInt64
	err := w.row(`WITH RECURSIVE sub(id, d) AS (SELECT ?2, 0 UNION ALL SELECT n.node_id, sub.d + 1 FROM nodes n JOIN sub ON n.parent_id = sub.id
		WHERE n.account_id = ?1 AND n.deleted = 0 AND sub.d < ?3) SELECT MAX(d) FROM sub`, acc, node, w.s.lim.MaxDepth+1).Scan(&h)
	return int(h.Int64), err
}

func (w *wtx) nameHolder(acc, parent, tag, self string) (string, error) {
	var id string
	err := w.row(`SELECT node_id FROM nodes WHERE account_id = ? AND parent_id = ? AND name_tag = ? AND deleted = 0 AND trashed_ms = 0 AND node_id != ?`,
		acc, parent, tag, self).Scan(&id)
	if errors.Is(err, sql.ErrNoRows) {
		return "", nil
	}
	return id, err
}

// contentChecks validates new references and the quota for contents not counted yet (their bytes are
// already on the disk, so only the account quota applies, §10.4).
func (w *wtx) contentChecks(acc string, ids ...string) (string, error) {
	var add uint64
	seen := map[string]bool{}
	for _, id := range ids {
		if id == "" || seen[id] {
			continue
		}
		seen[id] = true
		c, code, err := w.refCheck(acc, id, AreaVault)
		if err != nil || code != "" {
			return code, err
		}
		if c.Refs == 0 {
			add += c.CipherSize
		}
	}
	if add == 0 {
		return "", nil
	}
	a, err := w.ensureAccount(acc)
	if err != nil {
		return "", err
	}
	if q := w.s.effectiveQuota(a.quota); q > 0 && uint64(max(a.used, 0))+add > q {
		return "quota_exceeded", nil
	}
	return "", nil
}

func (w *wtx) createNode(acc, dev string, op *NodeOp) (*OpResult, error) {
	gen, code := w.basicChecks(op, op.Folder)
	if code != "" {
		return rejected(code), nil
	}
	cur, err := w.node(acc, op.NodeID)
	if err != nil {
		return nil, err
	}
	if cur != nil {
		if bytes.Equal(cur.lastOp, op.OpID) {
			return &OpResult{Status: Applied, Node: cur, Replayed: true}, nil
		}
		return &OpResult{Status: Conflict, Error: "node_exists", Current: cur}, nil
	}
	a, err := w.ensureAccount(acc)
	if err != nil {
		return nil, err
	}
	if a.liveNodes >= w.s.lim.MaxNodes {
		return rejected("too_many_nodes"), nil
	}
	if _, code, err := w.parentCheck(acc, op.ParentID); err != nil || code != "" {
		return rejected(code), err
	}
	depth, _, err := w.depthAndCycle(acc, op.ParentID, op.NodeID)
	if err != nil {
		return nil, err
	}
	if depth+1 > w.s.lim.MaxDepth {
		return rejected("too_deep"), nil
	}
	if code, err := w.contentChecks(acc, op.ContentID, op.ThumbID); err != nil || code != "" {
		return rejected(code), err
	}
	holder, err := w.nameHolder(acc, op.ParentID, op.NameTag, op.NodeID)
	if err != nil {
		return nil, err
	}
	if holder != "" {
		return &OpResult{Status: Conflict, Error: "name_taken", ExistingNodeID: holder}, nil
	}
	seq, err := w.nextVaultSeq(acc)
	if err != nil {
		return nil, err
	}
	if _, err := w.exec(`INSERT INTO nodes(account_id, node_id, parent_id, folder, version, seq, name_tag, meta, meta_gen, content_id, thumb_id,
		created_ms, modified_ms, created_by, modified_by, last_op) VALUES(?, ?, ?, ?, 1, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)`,
		acc, op.NodeID, op.ParentID, b2i(op.Folder), int64(seq), op.NameTag, op.Meta, int64(gen), op.ContentID, op.ThumbID,
		w.now, w.now, dev, dev, nonNil(op.OpID)); err != nil {
		return nil, err
	}
	for _, id := range []string{op.ContentID, op.ThumbID} {
		if err := w.addRef(id, 1); err != nil {
			return nil, err
		}
	}
	if _, err := w.exec(`UPDATE accounts SET live_nodes = live_nodes + 1 WHERE account_id = ?`, acc); err != nil {
		return nil, err
	}
	n, err := w.node(acc, op.NodeID)
	return &OpResult{Status: Applied, Node: n}, err
}

func (w *wtx) updateNode(acc, dev string, op *NodeOp) (*OpResult, error) {
	if !vaultcrypto.ValidID(op.NodeID) {
		return rejected("bad_request"), nil
	}
	cur, err := w.node(acc, op.NodeID)
	if err != nil {
		return nil, err
	}
	if cur == nil {
		return rejected("not_found"), nil
	}
	if cur.Deleted {
		if bytes.Equal(cur.lastOp, op.OpID) {
			return &OpResult{Status: Applied, Node: cur, Replayed: true}, nil
		}
		return &OpResult{Status: Rejected, Error: "not_found", Current: cur}, nil
	}
	if bytes.Equal(cur.lastOp, op.OpID) {
		return &OpResult{Status: Applied, Node: cur, Replayed: true}, nil
	}
	if cur.Version != op.ExpectedVersion {
		return &OpResult{Status: Conflict, Error: "version_conflict", Current: cur}, nil
	}
	if cur.inTrash && cur.TrashedMs == 0 {
		return &OpResult{Status: Rejected, Error: "in_trash", Current: cur}, nil
	}
	gen, code := w.basicChecks(op, cur.Folder)
	if code != "" {
		return rejected(code), nil
	}
	moved := op.ParentID != cur.ParentID
	restoring := cur.TrashedMs != 0 && !op.Trashed
	trashing := cur.TrashedMs == 0 && op.Trashed
	if moved || restoring {
		if _, code, err := w.parentCheck(acc, op.ParentID); err != nil || code != "" {
			return &OpResult{Status: Rejected, Error: code, Current: cur}, err
		}
	}
	if moved {
		depth, cycle, err := w.depthAndCycle(acc, op.ParentID, op.NodeID)
		if err != nil {
			return nil, err
		}
		if cycle {
			return &OpResult{Status: Rejected, Error: "cycle", Current: cur}, nil
		}
		h := 0
		if cur.Folder {
			if h, err = w.height(acc, op.NodeID); err != nil {
				return nil, err
			}
		}
		if depth+1+h > w.s.lim.MaxDepth {
			return &OpResult{Status: Rejected, Error: "too_deep", Current: cur}, nil
		}
	}
	if !op.Trashed && (moved || restoring || op.NameTag != cur.NameTag) {
		holder, err := w.nameHolder(acc, op.ParentID, op.NameTag, op.NodeID)
		if err != nil {
			return nil, err
		}
		if holder != "" {
			return &OpResult{Status: Conflict, Error: "name_taken", ExistingNodeID: holder, Current: cur}, nil
		}
	}
	var adds []string
	if op.ContentID != cur.ContentID {
		adds = append(adds, op.ContentID)
	}
	if op.ThumbID != cur.ThumbID {
		adds = append(adds, op.ThumbID)
	}
	if code, err := w.contentChecks(acc, adds...); err != nil || code != "" {
		return &OpResult{Status: Rejected, Error: code, Current: cur}, err
	}

	// Apply.
	if op.ContentID != cur.ContentID {
		if err := w.keepVersion(acc, dev, cur); err != nil {
			return nil, err
		}
	}
	seq, err := w.nextVaultSeq(acc)
	if err != nil {
		return nil, err
	}
	trashedMs := cur.TrashedMs
	if trashing {
		trashedMs = w.now
	} else if restoring {
		trashedMs = 0
	}
	if _, err := w.exec(`UPDATE nodes SET parent_id = ?, name_tag = ?, meta = ?, meta_gen = ?, content_id = ?, thumb_id = ?, trashed_ms = ?,
		version = version + 1, seq = ?, modified_ms = ?, modified_by = ?, last_op = ? WHERE account_id = ? AND node_id = ?`,
		op.ParentID, op.NameTag, op.Meta, int64(gen), op.ContentID, op.ThumbID, trashedMs, int64(seq), w.now, dev, nonNil(op.OpID), acc, op.NodeID); err != nil {
		return nil, err
	}
	for _, d := range []struct {
		id    string
		delta int64
	}{{op.ContentID, 1}, {op.ThumbID, 1}, {cur.ContentID, -1}, {cur.ThumbID, -1}} {
		if err := w.addRef(d.id, d.delta); err != nil {
			return nil, err
		}
	}
	switch {
	case trashing:
		if err := w.setSubtreeTrash(acc, op.NodeID, true); err != nil {
			return nil, err
		}
	case restoring:
		if err := w.setSubtreeTrash(acc, op.NodeID, false); err != nil {
			return nil, err
		}
	}
	n, err := w.node(acc, op.NodeID)
	return &OpResult{Status: Applied, Node: n}, err
}

// setSubtreeTrash marks a trash root's subtree in the trash, or (restore) out of it, stopping at nested
// trash roots (they stay in the trash).
func (w *wtx) setSubtreeTrash(acc, root string, in bool) error {
	_, err := w.exec(`WITH RECURSIVE sub(id) AS (SELECT ?2 UNION SELECT n.node_id FROM nodes n JOIN sub ON n.parent_id = sub.id
		WHERE n.account_id = ?1 AND n.deleted = 0 AND (?3 = 1 OR n.trashed_ms = 0))
		UPDATE nodes SET in_trash = ?3 WHERE account_id = ?1 AND node_id IN (SELECT id FROM sub)`, acc, root, b2i(in))
	return err
}

// keepVersion stores a node's state before its content changes (§5.3) and drops versions beyond the
// per-node maximum (oldest first).
func (w *wtx) keepVersion(acc, dev string, cur *Node) error {
	if _, err := w.exec(`INSERT OR REPLACE INTO versions(account_id, node_id, version, parent_id, folder, meta, content_id, thumb_id, replaced_ms, replaced_by)
		VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?)`, acc, cur.NodeID, int64(cur.Version), cur.ParentID, b2i(cur.Folder), cur.Meta, cur.ContentID, cur.ThumbID, w.now, dev); err != nil {
		return err
	}
	if err := w.addRef(cur.ContentID, 1); err != nil {
		return err
	}
	if err := w.addRef(cur.ThumbID, 1); err != nil {
		return err
	}
	rows, err := w.tx.QueryContext(w.ctx, `SELECT version FROM versions WHERE account_id = ? AND node_id = ? ORDER BY version DESC LIMIT -1 OFFSET ?`,
		acc, cur.NodeID, w.s.lim.MaxVersions)
	if err != nil {
		return err
	}
	var old []int64
	for rows.Next() {
		var v int64
		if err := rows.Scan(&v); err != nil {
			rows.Close()
			return err
		}
		old = append(old, v)
	}
	rows.Close()
	for _, v := range old {
		if err := w.dropVersion(acc, cur.NodeID, v); err != nil {
			return err
		}
	}
	return rows.Err()
}

func (w *wtx) dropVersion(acc, node string, version int64) error {
	var content, thumb string
	err := w.row(`DELETE FROM versions WHERE account_id = ? AND node_id = ? AND version = ? RETURNING content_id, thumb_id`, acc, node, version).Scan(&content, &thumb)
	if errors.Is(err, sql.ErrNoRows) {
		return nil
	}
	if err != nil {
		return err
	}
	if err := w.addRef(content, -1); err != nil {
		return err
	}
	return w.addRef(thumb, -1)
}

func (w *wtx) purgeNode(acc, dev string, op *NodeOp) (*OpResult, error) {
	if !vaultcrypto.ValidID(op.NodeID) {
		return rejected("bad_request"), nil
	}
	cur, err := w.node(acc, op.NodeID)
	if err != nil {
		return nil, err
	}
	if cur == nil {
		return rejected("not_found"), nil
	}
	if cur.Deleted {
		if bytes.Equal(cur.lastOp, op.OpID) {
			return &OpResult{Status: Applied, Node: cur, Replayed: true}, nil
		}
		return &OpResult{Status: Rejected, Error: "not_found", Current: cur}, nil
	}
	if cur.Version != op.ExpectedVersion {
		return &OpResult{Status: Conflict, Error: "version_conflict", Current: cur}, nil
	}
	if cur.TrashedMs == 0 {
		return &OpResult{Status: Rejected, Error: "not_trashed", Current: cur}, nil
	}
	n, err := w.purgeSubtree(acc, dev, op.NodeID, op.OpID)
	if err != nil {
		return nil, err
	}
	tomb, err := w.node(acc, op.NodeID)
	return &OpResult{Status: Applied, Node: tomb, PurgedNodes: n}, err
}

// purgeSubtree removes a trash root and everything below it: a tombstone (new seq) per node, their
// contents and versions lose those references (§5.4).
func (w *wtx) purgeSubtree(acc, dev, root string, opID []byte) (uint32, error) {
	rows, err := w.tx.QueryContext(w.ctx, `WITH RECURSIVE sub(id) AS (SELECT ?2 UNION SELECT n.node_id FROM nodes n JOIN sub ON n.parent_id = sub.id
		WHERE n.account_id = ?1 AND n.deleted = 0) SELECT n.node_id, n.content_id, n.thumb_id FROM nodes n JOIN sub ON n.node_id = sub.id
		WHERE n.account_id = ?1 AND n.deleted = 0`, acc, root)
	if err != nil {
		return 0, err
	}
	type victim struct{ id, content, thumb string }
	var vs []victim
	for rows.Next() {
		var v victim
		if err := rows.Scan(&v.id, &v.content, &v.thumb); err != nil {
			rows.Close()
			return 0, err
		}
		vs = append(vs, v)
	}
	rows.Close()
	if err := rows.Err(); err != nil {
		return 0, err
	}
	for _, v := range vs {
		vrows, err := w.tx.QueryContext(w.ctx, `SELECT version FROM versions WHERE account_id = ? AND node_id = ?`, acc, v.id)
		if err != nil {
			return 0, err
		}
		var vers []int64
		for vrows.Next() {
			var x int64
			if err := vrows.Scan(&x); err != nil {
				vrows.Close()
				return 0, err
			}
			vers = append(vers, x)
		}
		vrows.Close()
		for _, x := range vers {
			if err := w.dropVersion(acc, v.id, x); err != nil {
				return 0, err
			}
		}
		seq, err := w.nextVaultSeq(acc)
		if err != nil {
			return 0, err
		}
		last := "last_op"
		args := []any{int64(seq), w.now, dev}
		if v.id == root {
			last = "?"
			args = append(args, nonNil(opID))
		}
		args = append(args, acc, v.id)
		if _, err := w.exec(`UPDATE nodes SET deleted = 1, seq = ?, modified_ms = ?, modified_by = ?, last_op = `+last+`, meta = x'', name_tag = '',
			content_id = '', thumb_id = '', trashed_ms = 0, in_trash = 0, parent_id = '' WHERE account_id = ? AND node_id = ?`, args...); err != nil {
			return 0, err
		}
		if err := w.addRef(v.content, -1); err != nil {
			return 0, err
		}
		if err := w.addRef(v.thumb, -1); err != nil {
			return 0, err
		}
	}
	if _, err := w.exec(`UPDATE accounts SET live_nodes = MAX(0, live_nodes - ?) WHERE account_id = ?`, len(vs), acc); err != nil {
		return 0, err
	}
	return uint32(len(vs)), nil
}

// EmptyTrash purges every trash root of the account (§6.2 DELETE /v1/vault/trash).
func (s *Store) EmptyTrash(ctx context.Context, acc, dev string) (roots, nodes uint32, head uint64, err error) {
	err = s.write(ctx, func(w *wtx) error {
		if _, err := w.ensureAccount(acc); err != nil {
			return err
		}
		ids, err := w.trashRoots(acc, 0)
		if err != nil {
			return err
		}
		for _, id := range ids {
			var del int64
			if err := w.row(`SELECT deleted FROM nodes WHERE account_id = ? AND node_id = ?`, acc, id).Scan(&del); err != nil {
				return err
			}
			if del != 0 {
				continue // inside a root purged before it
			}
			n, err := w.purgeSubtree(acc, dev, id, nil)
			if err != nil {
				return err
			}
			roots++
			nodes += n
		}
		return w.row(`SELECT vault_seq FROM accounts WHERE account_id = ?`, acc).Scan(&head)
	})
	return
}

// trashRoots lists the account's trash roots trashed before cutoff (0 = all).
func (w *wtx) trashRoots(acc string, cutoff int64) ([]string, error) {
	q := `SELECT node_id FROM nodes WHERE account_id = ? AND deleted = 0 AND trashed_ms > 0`
	args := []any{acc}
	if cutoff > 0 {
		q += ` AND trashed_ms < ?`
		args = append(args, cutoff)
	}
	rows, err := w.tx.QueryContext(w.ctx, q+` ORDER BY trashed_ms`, args...)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	var ids []string
	for rows.Next() {
		var id string
		if err := rows.Scan(&id); err != nil {
			return nil, err
		}
		ids = append(ids, id)
	}
	return ids, rows.Err()
}

// Version is a kept previous state of a node (§5.3).
type Version struct {
	Version     uint64
	ParentID    string
	Folder      bool
	Meta        []byte
	ContentID   string
	ThumbID     string
	StoredBytes uint64
	ReplacedMs  int64
	ReplacedBy  string
	ExpiresMs   int64
}

// Versions lists a node's kept versions, newest first.
func (s *Store) Versions(ctx context.Context, acc, node string) ([]Version, error) {
	if _, err := s.GetNode(ctx, acc, node); err != nil {
		return nil, err
	}
	rows, err := s.r.QueryContext(ctx, `SELECT v.version, v.parent_id, v.folder, v.meta, v.content_id, v.thumb_id, v.replaced_ms, v.replaced_by,
		COALESCE((SELECT cipher_size FROM contents c WHERE c.content_id = v.content_id), 0) + COALESCE((SELECT cipher_size FROM contents c WHERE c.content_id = v.thumb_id), 0)
		FROM versions v WHERE v.account_id = ? AND v.node_id = ? ORDER BY v.version DESC`, acc, node)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	var out []Version
	for rows.Next() {
		var v Version
		var ver, folder, stored int64
		if err := rows.Scan(&ver, &v.ParentID, &folder, &v.Meta, &v.ContentID, &v.ThumbID, &v.ReplacedMs, &v.ReplacedBy, &stored); err != nil {
			return nil, err
		}
		v.Version, v.Folder, v.StoredBytes = uint64(ver), folder != 0, uint64(stored)
		v.ExpiresMs = v.ReplacedMs + s.lim.VersionRetention.Milliseconds()
		out = append(out, v)
	}
	return out, rows.Err()
}
