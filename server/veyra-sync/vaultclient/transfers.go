package vaultclient

import (
	"bytes"
	"context"
	"encoding/base64"
	"errors"
	"fmt"
	"io"
	"net/http"
	"slices"
	"strconv"
	"sync"
	"time"

	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/syncclient"
	vpb "github.com/TheWanderingEngineer/veyra/server/veyra-sync/syncpb/vaultpb"
	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/vaultcrypto"
)

// Upload is one content being uploaded. Persist it (FK sealed locally) to resume after a crash (§7.1):
// ChunkSHA keeps the SHA-256 of every chunk the server acknowledged, which the manifest needs because a
// resumed upload never re-sends (or re-seals) those chunks.
type Upload struct {
	ContentID   string
	FileKey     []byte
	Area        vpb.Area
	PlainSize   uint64
	Mime        string
	ContentHash []byte // set once every chunk's plaintext has been read

	mu       sync.Mutex
	ChunkSHA map[uint32][]byte
}

// NewUpload picks a content ID and a file key for size plaintext bytes.
func NewUpload(area vpb.Area, size uint64, mime string) *Upload {
	return &Upload{ContentID: vaultcrypto.NewID(), FileKey: vaultcrypto.Random(vaultcrypto.KeySize), Area: area, PlainSize: size, Mime: mime, ChunkSHA: map[uint32][]byte{}}
}

func (u *Upload) count() uint32  { return vaultcrypto.ChunkCount(u.PlainSize) }
func (u *Upload) cipher() uint64 { return vaultcrypto.CipherSize(u.PlainSize) }

// Manifest is the manifest hash of the chunks sent (all of them must have been acknowledged).
func (u *Upload) Manifest() ([]byte, error) {
	u.mu.Lock()
	defer u.mu.Unlock()
	var all []byte
	for i := uint32(0); i < u.count(); i++ {
		s, ok := u.ChunkSHA[i]
		if !ok {
			return nil, fmt.Errorf("chunk %d not sent", i)
		}
		all = append(all, s...)
	}
	return vaultcrypto.ManifestHash(u.count(), u.cipher(), all), nil
}

// Ref is the ContentRef that goes into a meta.
func (u *Upload) Ref() (*vpb.ContentRef, error) {
	m, err := u.Manifest()
	if err != nil {
		return nil, err
	}
	return &vpb.ContentRef{ContentId: u.ContentID, FileKey: u.FileKey, PlainSize: u.PlainSize, ChunkSize: vaultcrypto.ChunkSize,
		CipherSize: u.cipher(), ManifestHash: m, ContentHash: u.ContentHash, Mime: u.Mime}, nil
}

// ErrInterrupted is returned by Send when stopAfter chunks were sent (a simulated crash).
var ErrInterrupted = errors.New("upload interrupted (simulated)")

// Send creates (or resumes) the upload and sends every chunk the server does not have, Parallel at a
// time, reading the plaintext from src. stopAfter > 0 stops after that many newly sent chunks. The
// content hash is computed over the whole plaintext (already-sent chunks are re-read locally only).
func (v *Client) Send(ctx context.Context, u *Upload, src io.ReaderAt, stopAfter int) error {
	var st vpb.UploadStatus
	if err := v.call(ctx, http.MethodPost, "/v1/vault/uploads", &vpb.CreateUploadRequest{ContentId: u.ContentID, Area: u.Area,
		CipherSize: u.cipher(), ChunkCount: u.count()}, &st); err != nil {
		return err
	}
	n := u.count()
	have := func(i uint32) bool {
		return st.State == vpb.UploadStatus_COMMITTED || (int(i/8) < len(st.Received) && st.Received[i/8]&(1<<(i%8)) != 0)
	}
	type job struct{ i uint32 }
	jobs := make(chan job)
	errc := make(chan error, 1)
	var sent int
	var sentMu sync.Mutex
	stopped := false
	ctx, cancel := context.WithCancel(ctx)
	defer cancel()
	var wg sync.WaitGroup
	par := max(1, v.Parallel)
	for w := 0; w < par; w++ {
		wg.Add(1)
		go func() {
			defer wg.Done()
			buf := make([]byte, vaultcrypto.ChunkSize)
			for j := range jobs {
				if err := v.sendChunk(ctx, u, src, j.i, buf[:vaultcrypto.ChunkPlainSize(u.PlainSize, j.i)]); err != nil {
					select {
					case errc <- err:
					default:
					}
					cancel()
					continue
				}
			}
		}()
	}
	hasher := vaultcrypto.NewContentHasher()
	hbuf := make([]byte, 1<<20)
	var feedErr error
	for i := uint32(0); i < n && feedErr == nil; i++ {
		if !have(i) && !stopped {
			sentMu.Lock()
			if stopAfter > 0 && sent >= stopAfter {
				stopped = true
			} else {
				sent++
			}
			sentMu.Unlock()
			if !stopped {
				select {
				case jobs <- job{i}:
				case <-ctx.Done():
					feedErr = ctx.Err()
				}
			}
		}
		// content_hash over the plaintext, in order.
		off := int64(i) * vaultcrypto.ChunkSize
		left := int64(vaultcrypto.ChunkPlainSize(u.PlainSize, i))
		for left > 0 && feedErr == nil {
			k := min(left, int64(len(hbuf)))
			if _, err := src.ReadAt(hbuf[:k], off); err != nil && !errors.Is(err, io.EOF) {
				feedErr = err
			}
			hasher.Write(hbuf[:k])
			off += k
			left -= k
		}
	}
	close(jobs)
	wg.Wait()
	select {
	case err := <-errc:
		return err
	default:
	}
	if feedErr != nil {
		return feedErr
	}
	u.ContentHash = hasher.Sum(nil)
	if stopped {
		return ErrInterrupted
	}
	// Chunks the server had before this call (resume) must be known locally.
	for i := uint32(0); i < n; i++ {
		u.mu.Lock()
		_, ok := u.ChunkSHA[i]
		u.mu.Unlock()
		if !ok {
			return fmt.Errorf("chunk %d is on the server but its hash was not kept locally", i)
		}
	}
	return nil
}

func (v *Client) sendChunk(ctx context.Context, u *Upload, src io.ReaderAt, i uint32, plain []byte) error {
	if _, err := src.ReadAt(plain, int64(i)*vaultcrypto.ChunkSize); err != nil && !errors.Is(err, io.EOF) {
		return err
	}
	ct, err := vaultcrypto.SealChunk(u.FileKey, u.ContentID, i, u.PlainSize, plain, nil)
	if err != nil {
		return err
	}
	sha := vaultcrypto.ChunkSHA256(ct)
	err = retry(ctx, func() error { return v.PutChunk(ctx, u.ContentID, i, ct, sha) }, "chunk_hash_mismatch")
	if err != nil {
		return err
	}
	u.mu.Lock()
	u.ChunkSHA[i] = sha
	u.mu.Unlock()
	return nil
}

// retry runs fn again on 429 (after Retry-After, at least 1 s) and on the extra retryable codes, up
// to 20 times.
func retry(ctx context.Context, fn func() error, codes ...string) error {
	for attempt := 0; ; attempt++ {
		err := fn()
		var ae *syncclient.APIError
		if err == nil || attempt >= 20 || !errors.As(err, &ae) {
			return err
		}
		wait := time.Duration(0)
		switch {
		case ae.Code == "rate_limited" || ae.Status == http.StatusTooManyRequests:
			wait = time.Duration(max(1, ae.RetryAfter)) * time.Second
		case slices.Contains(codes, ae.Code):
		default:
			return err
		}
		select {
		case <-ctx.Done():
			return ctx.Err()
		case <-time.After(wait):
		}
	}
}

// PutChunk sends one sealed chunk.
func (v *Client) PutChunk(ctx context.Context, contentID string, i uint32, ct, sha []byte) error {
	hdr := http.Header{"Content-Type": {"application/octet-stream"}, "Accept": {"application/x-protobuf"}, "Veyra-Chunk-Sha256": {b64u(sha)}}
	res, err := v.do(ctx, http.MethodPut, "/v1/vault/uploads/"+contentID+"/chunks/"+strconv.FormatUint(uint64(i), 10), bytes.NewReader(ct), hdr)
	if err != nil {
		return err
	}
	defer res.Body.Close()
	if res.StatusCode != http.StatusOK {
		return apiError(res)
	}
	_, _ = io.Copy(io.Discard, res.Body)
	return nil
}

// UploadStatus is GET /v1/vault/uploads/{id}.
func (v *Client) UploadStatus(ctx context.Context, id string) (*vpb.UploadStatus, error) {
	var st vpb.UploadStatus
	return &st, v.call(ctx, http.MethodGet, "/v1/vault/uploads/"+id, nil, &st)
}

// Abort deletes an unfinished upload.
func (v *Client) Abort(ctx context.Context, id string) error {
	return v.call(ctx, http.MethodDelete, "/v1/vault/uploads/"+id, nil, &vpb.UploadStatus{})
}

// Commit verifies and commits the upload, with an optional node op or stash item in the same transaction.
func (v *Client) Commit(ctx context.Context, u *Upload, op *vpb.NodeOp, item *vpb.CreateStashItemRequest) (*vpb.CommitUploadResponse, error) {
	m, err := u.Manifest()
	if err != nil {
		return nil, err
	}
	var r vpb.CommitUploadResponse
	return &r, v.call(ctx, http.MethodPost, "/v1/vault/uploads/"+u.ContentID+"/commit", &vpb.CommitUploadRequest{ManifestHash: m, Node: op, StashItem: item}, &r)
}

// GetChunk downloads one chunk and checks it against the Veyra-Chunk-Sha256 header.
func (v *Client) GetChunk(ctx context.Context, contentID string, i uint32) ([]byte, error) {
	res, err := v.do(ctx, http.MethodGet, "/v1/vault/contents/"+contentID+"/chunks/"+strconv.FormatUint(uint64(i), 10), nil, nil)
	if err != nil {
		return nil, err
	}
	defer res.Body.Close()
	if res.StatusCode != http.StatusOK {
		return nil, apiError(res)
	}
	ct, err := io.ReadAll(io.LimitReader(res.Body, vaultcrypto.MaxChunkCipher+1))
	if err != nil {
		return nil, err
	}
	want, err := base64.RawURLEncoding.DecodeString(res.Header.Get("Veyra-Chunk-Sha256"))
	if err != nil || !bytes.Equal(want, vaultcrypto.ChunkSHA256(ct)) {
		return nil, errors.New("chunk does not match its Veyra-Chunk-Sha256 header")
	}
	return ct, nil
}

// Download fetches, verifies (chunk hash, AEAD, manifest, content hash) and writes a content's plaintext
// to w. Parallel chunks are fetched ahead; they are written in order. Nothing is written for a chunk
// that fails, but w may hold a prefix: real clients write to a temp file and rename (§7.2).
func (v *Client) Download(ctx context.Context, ref *vpb.ContentRef, w io.Writer) error {
	n := vaultcrypto.ChunkCount(ref.PlainSize)
	if vaultcrypto.CipherSize(ref.PlainSize) != ref.CipherSize {
		return errors.New("content ref: cipher_size does not match plain_size")
	}
	type result struct {
		ct  []byte
		err error
	}
	par := max(1, v.Parallel)
	slots := make([]chan result, n)
	for i := range slots {
		slots[i] = make(chan result, 1)
	}
	ctx, cancel := context.WithCancel(ctx)
	defer cancel()
	sem := make(chan struct{}, par)
	go func() {
		for i := uint32(0); i < n; i++ {
			select {
			case sem <- struct{}{}:
			case <-ctx.Done():
				return
			}
			go func(i uint32) {
				var ct []byte
				err := retry(ctx, func() (err error) { ct, err = v.GetChunk(ctx, ref.ContentId, i); return err })
				slots[i] <- result{ct, err}
			}(i)
		}
	}()
	var shas []byte
	h := vaultcrypto.NewContentHasher()
	for i := uint32(0); i < n; i++ {
		var r result
		select {
		case r = <-slots[i]:
		case <-ctx.Done():
			return ctx.Err()
		}
		<-sem
		if r.err != nil {
			return r.err
		}
		shas = append(shas, vaultcrypto.ChunkSHA256(r.ct)...)
		pt, err := vaultcrypto.OpenChunk(ref.FileKey, ref.ContentId, i, ref.PlainSize, r.ct)
		if err != nil {
			return fmt.Errorf("chunk %d: %w", i, err)
		}
		h.Write(pt)
		if _, err := w.Write(pt); err != nil {
			return err
		}
	}
	if !bytes.Equal(vaultcrypto.ManifestHash(n, ref.CipherSize, shas), ref.ManifestHash) {
		return errors.New("manifest hash mismatch")
	}
	if len(ref.ContentHash) > 0 && !bytes.Equal(h.Sum(nil), ref.ContentHash) {
		return errors.New("content hash mismatch")
	}
	return nil
}

// ---- convenience: whole files ----

// UploadFile uploads src (size bytes) into folder parent under name, committing with a create op. On
// name_taken it retries with "keep both" names (§7.1 step 4) without uploading again.
func (v *Client) UploadFile(ctx context.Context, parent, name, mime string, src io.ReaderAt, size uint64) (*vpb.Node, *Upload, error) {
	u := NewUpload(vpb.Area_VAULT, size, mime)
	if err := v.Send(ctx, u, src, 0); err != nil {
		return nil, u, err
	}
	n, err := v.CommitFile(ctx, u, parent, name)
	return n, u, err
}

// CommitFile commits a sent upload as a new file node (keep-both names on conflicts).
func (v *Client) CommitFile(ctx context.Context, u *Upload, parent, name string) (*vpb.Node, error) {
	ref, err := u.Ref()
	if err != nil {
		return nil, err
	}
	nodeID := vaultcrypto.NewID()
	meta := func(nm string) *vpb.VaultNodeMeta {
		return &vpb.VaultNodeMeta{Kind: vpb.VaultNodeMeta_FILE, Name: nm, Mime: u.Mime, Size: u.PlainSize, Content: ref, Source: "upload",
			CreatedMs: nowMs(), ModifiedMs: nowMs(), ContentHash: u.ContentHash}
	}
	op, err := v.CreateOp(nodeID, parent, meta(name))
	if err != nil {
		return nil, err
	}
	res, err := v.Commit(ctx, u, op, nil)
	if err != nil {
		return nil, err
	}
	r := res.NodeResult
	for k := 2; r.Status == vpb.NodeOpResult_CONFLICT && r.Error == "name_taken" && k <= 99; k++ {
		if op, err = v.CreateOp(nodeID, parent, meta(vaultcrypto.KeepBothName(name, k))); err != nil {
			return nil, err
		}
		if r, err = v.One(ctx, op); err != nil {
			return nil, err
		}
	}
	if r.Status != vpb.NodeOpResult_APPLIED {
		return nil, fmt.Errorf("create %s: %s", r.Status, r.Error)
	}
	return r.Node, nil
}
