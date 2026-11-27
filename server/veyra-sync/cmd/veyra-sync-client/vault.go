package main

import (
	"bytes"
	"context"
	"crypto/sha256"
	"encoding/binary"
	"encoding/hex"
	"errors"
	"fmt"
	"hash"
	"io"
	"slices"
	"time"

	"google.golang.org/protobuf/proto"

	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/syncclient"
	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/synccrypto"
	vpb "github.com/TheWanderingEngineer/veyra/server/veyra-sync/syncpb/vaultpb"
	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/vaultclient"
	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/vaultcrypto"
)

// vaultSmoke runs Veyra Vault and Stash end to end against a server (docs/VAULT_SPEC.md §15) with a
// throwaway account (registered, deleted at the end): keyring, a multi-chunk upload interrupted and
// resumed, download and verification on a second device, a rename conflict between the two devices,
// trash / restore / purge, a stash item expiring with a short lifetime, a stash file moved to the Vault
// without uploading again, and the SSE events of all of it. perfMB > 0 also measures a large upload and
// download. Use a throwaway server started with VEYRA_STASH_MIN_TTL=5 so the expiry step takes seconds.
func vaultSmoke(ctx context.Context, server, username string, perfMB int, keep bool) error {
	t0 := time.Now()
	step := func(format string, args ...any) {
		fmt.Printf("[%6.2fs] %s\n", time.Since(t0).Seconds(), fmt.Sprintf(format, args...))
	}
	info, err := syncclient.Info(ctx, server)
	if err != nil {
		return err
	}
	if !slices.Contains(info.Features, "vault") {
		return fmt.Errorf("server %s has no vault feature (features %v)", info.ServerVersion, info.Features)
	}
	step("server %s, features %v", info.ServerVersion, info.Features)
	if username == "" {
		username = "veyratest-" + hex.EncodeToString(synccrypto.Random(4))
	}
	password := "vault smoke " + hex.EncodeToString(synccrypto.Random(8))
	pa, _, err := syncclient.Register(ctx, server, username, password, "smoke-PC", "windows-x64", syncclient.ModerateLimits, "")
	if err != nil {
		return fmt.Errorf("register: %w", err)
	}
	deleted := false
	defer func() {
		if !deleted && !keep {
			if err := pa.DeleteAccount(context.Background(), password); err != nil {
				fmt.Printf("WARNING: could not delete throwaway account %s (%s): %v\n", username, pa.AccountID, err)
			}
		}
	}()
	pb2, err := syncclient.SignIn(ctx, server, username, password, "smoke-Mac", "macos-arm64")
	if err != nil {
		return fmt.Errorf("sign in: %w", err)
	}
	a, b := vaultclient.New(pa, "PC"), vaultclient.New(pb2, "Mac")
	step("account %s with two devices", username)

	// Keyring: A creates, B loads the same one.
	if err := a.EnsureKeyring(ctx); err != nil {
		return fmt.Errorf("keyring A: %w", err)
	}
	if err := b.EnsureKeyring(ctx); err != nil {
		return fmt.Errorf("keyring B: %w", err)
	}
	if !bytes.Equal(a.Keyring.TagKey, b.Keyring.TagKey) || a.KeyringVersion != 1 {
		return errors.New("devices hold different keyrings")
	}
	step("keyring v%d created by A, opened by B", a.KeyringVersion)

	evs, err := b.Events(ctx)
	if err != nil {
		return fmt.Errorf("events: %w", err)
	}
	if _, err := vaultclient.WaitEvent(evs, "hello", 0, 10*time.Second); err != nil {
		return err
	}
	vaultEvents, stashEvents := 0, 0
	wait := func(name string, seq uint64) error {
		_, err := vaultclient.WaitEvent(evs, name, seq, 20*time.Second)
		if err == nil {
			if name == "vault" {
				vaultEvents++
			} else if name == "stash" {
				stashEvents++
			}
		}
		return err
	}

	// Folder + multi-chunk file, interrupted after 2 chunks and resumed.
	fop, err := a.CreateOp(vaultcrypto.NewID(), "", &vpb.VaultNodeMeta{Kind: vpb.VaultNodeMeta_FOLDER, Name: "Smoke", Source: "upload"})
	if err != nil {
		return err
	}
	fr, err := a.One(ctx, fop)
	if err != nil || fr.Status != vpb.NodeOpResult_APPLIED {
		return fmt.Errorf("create folder: %v %v", fr, err)
	}
	folder := fr.Node
	data := synccrypto.Random(3*vaultcrypto.ChunkSize + 4321)
	u := vaultclient.NewUpload(vpb.Area_VAULT, uint64(len(data)), "application/octet-stream")
	if err := a.Send(ctx, u, vaultclient.BytesSource(data), 2); !errors.Is(err, vaultclient.ErrInterrupted) {
		return fmt.Errorf("interrupted send: %v", err)
	}
	st, err := a.UploadStatus(ctx, u.ContentID)
	if err != nil || st.ReceivedCount != 2 {
		return fmt.Errorf("upload status after interruption: %v %v", st, err)
	}
	ch, err := b.Changes(ctx, 0, 0, 0)
	if err != nil {
		return err
	}
	for _, n := range ch.Nodes {
		if n.ContentId == u.ContentID {
			return errors.New("B sees the unfinished upload")
		}
	}
	step("upload of %d bytes (4 chunks) interrupted after 2 chunks: server has 2, B sees nothing", len(data))
	if err := a.Send(ctx, u, vaultclient.BytesSource(data), 0); err != nil {
		return fmt.Errorf("resume: %w", err)
	}
	file, err := a.CommitFile(ctx, u, folder.NodeId, "smoke.bin")
	if err != nil {
		return err
	}
	if err := wait("vault", file.Seq); err != nil {
		return err
	}
	step("resumed (2 chunks sent), committed; B got the vault event")
	bn, err := b.GetNode(ctx, file.NodeId)
	if err != nil {
		return err
	}
	bm, err := b.OpenNode(bn)
	if err != nil {
		return fmt.Errorf("B opens the meta: %w", err)
	}
	var got bytes.Buffer
	if err := b.Download(ctx, bm.Content, &got); err != nil {
		return fmt.Errorf("download: %w", err)
	}
	if sha256.Sum256(got.Bytes()) != sha256.Sum256(data) || bm.Name != "smoke.bin" {
		return errors.New("downloaded bytes differ")
	}
	step("B downloaded and verified (chunk hashes, AEAD, manifest, content hash, SHA-256 %x…)", sha256.Sum256(data))

	// Rename conflict between the two devices.
	am, _ := a.OpenNode(file)
	m1, m2 := proto.Clone(am).(*vpb.VaultNodeMeta), proto.Clone(am).(*vpb.VaultNodeMeta)
	m1.Name, m2.Name = "smoke-from-PC.bin", "smoke-from-Mac.bin"
	o1, _ := a.UpdateOp(file, folder.NodeId, false, m1)
	o2, _ := b.UpdateOp(bn, folder.NodeId, false, m2)
	r1, err := a.One(ctx, o1)
	if err != nil || r1.Status != vpb.NodeOpResult_APPLIED {
		return fmt.Errorf("rename A: %v %v", r1, err)
	}
	r2, err := b.One(ctx, o2)
	if err != nil || r2.Status != vpb.NodeOpResult_CONFLICT || r2.Error != "version_conflict" {
		return fmt.Errorf("rename B should conflict: %v %v", r2, err)
	}
	cur, err := b.OpenNode(r2.Current)
	if err != nil {
		return err
	}
	cur.Name = m2.Name
	o3, _ := b.UpdateOp(r2.Current, folder.NodeId, false, cur)
	r3, err := b.One(ctx, o3)
	if err != nil || r3.Status != vpb.NodeOpResult_APPLIED || r3.Node.Version != 3 {
		return fmt.Errorf("rebased rename: %v %v", r3, err)
	}
	if err := wait("vault", r3.Node.Seq); err != nil {
		return err
	}
	step("rename conflict: A applied v2, B got version_conflict, rebased → v3 %q", m2.Name)

	// Trash / restore / purge.
	nop, _ := a.CreateOp(vaultcrypto.NewID(), folder.NodeId, &vpb.VaultNodeMeta{Kind: vpb.VaultNodeMeta_NOTE, Name: "Note", Note: &vpb.NoteBody{Text: "smoke note"}, Source: "note"})
	nr, err := a.One(ctx, nop)
	if err != nil || nr.Status != vpb.NodeOpResult_APPLIED {
		return fmt.Errorf("note: %v %v", nr, err)
	}
	nm, _ := a.OpenNode(nr.Node)
	t1, _ := a.UpdateOp(nr.Node, folder.NodeId, true, nm)
	tr, err := a.One(ctx, t1)
	if err != nil || tr.Status != vpb.NodeOpResult_APPLIED || tr.Node.TrashedAtMs == 0 {
		return fmt.Errorf("trash: %v %v", tr, err)
	}
	t2, _ := a.UpdateOp(tr.Node, folder.NodeId, false, nm)
	rr, err := a.One(ctx, t2)
	if err != nil || rr.Status != vpb.NodeOpResult_APPLIED || rr.Node.TrashedAtMs != 0 {
		return fmt.Errorf("restore: %v %v", rr, err)
	}
	t3, _ := a.UpdateOp(rr.Node, folder.NodeId, true, nm)
	tr, err = a.One(ctx, t3)
	if err != nil || tr.Status != vpb.NodeOpResult_APPLIED {
		return fmt.Errorf("trash again: %v %v", tr, err)
	}
	pr, err := a.One(ctx, vaultclient.PurgeOp(tr.Node))
	if err != nil || pr.Status != vpb.NodeOpResult_APPLIED || !pr.Node.Deleted {
		return fmt.Errorf("purge: %v %v", pr, err)
	}
	if err := wait("vault", pr.Node.Seq); err != nil {
		return err
	}
	if n, err := b.GetNode(ctx, nr.Node.NodeId); err != nil || !n.Deleted {
		return fmt.Errorf("B sees no tombstone: %v %v", n, err)
	}
	step("trash → restore → trash → purge; B sees the tombstone")

	// Stash file moved to the Vault without uploading again.
	img := synccrypto.Random(vaultcrypto.ChunkSize + 777)
	item, su, err := a.StashFile(ctx, "photo.jpg", "image/jpeg", img)
	if err != nil {
		return fmt.Errorf("stash file: %w", err)
	}
	if err := wait("stash", item.Seq); err != nil {
		return err
	}
	sc, err := b.StashChanges(ctx, 0)
	if err != nil || len(sc.Items) != 1 {
		return fmt.Errorf("B stash feed: %v %v", sc, err)
	}
	mv, err := b.MoveToVault(ctx, sc.Items[0], folder.NodeId)
	if err != nil || mv.Status != vpb.NodeOpResult_APPLIED || mv.Node.ContentId != su.ContentID {
		return fmt.Errorf("move to vault: %v %v", mv, err)
	}
	mm, err := a.OpenNode(mv.Node)
	if err != nil {
		return err
	}
	got.Reset()
	if err := a.Download(ctx, mm.Content, &got); err != nil || !bytes.Equal(got.Bytes(), img) {
		return fmt.Errorf("download of the moved file: %v", err)
	}
	step("stash file moved to the Vault by B: same content ID, no upload, A downloads it")

	// Stash item with a short lifetime expires on the server.
	set, err := a.StashSettings(ctx)
	if err != nil {
		return err
	}
	if set.MinTtlSeconds > 120 {
		step("SKIP expiry wait: the server's minimum lifetime is %d s (start the throwaway server with VEYRA_STASH_MIN_TTL=5)", set.MinTtlSeconds)
	} else {
		if _, err := a.SetStashTTL(ctx, set.MinTtlSeconds); err != nil {
			return err
		}
		txt, err := a.StashText(ctx, "expires soon")
		if err != nil {
			return err
		}
		if err := wait("stash", txt.Seq); err != nil {
			return err
		}
		start := time.Now()
		if err := wait("stash", txt.Seq+1); err != nil {
			return fmt.Errorf("expiry: %w", err)
		}
		sc, err = b.StashChanges(ctx, txt.Seq)
		if err != nil || len(sc.Items) != 1 || !sc.Items[0].Deleted {
			return fmt.Errorf("expired item not a tombstone: %v %v", sc, err)
		}
		step("stash text with a %d s lifetime deleted by the server after %.1f s; B got the event", set.MinTtlSeconds, time.Since(start).Seconds())
		if _, err := a.SetStashTTL(ctx, set.DefaultTtlSeconds); err != nil {
			return err
		}
	}
	step("events seen by B: %d vault, %d stash", vaultEvents, stashEvents)

	if perfMB > 0 {
		if err := vaultPerf(ctx, a, b, perfMB, step); err != nil {
			return err
		}
	}
	vi, err := a.Info(ctx)
	if err != nil {
		return err
	}
	step("usage: %d bytes used, %d available, capacity %d", vi.Usage.UsedBytes, vi.Usage.AvailableBytes, vi.Usage.CapacityBytes)
	if keep {
		step("kept throwaway account %s (%s): delete it with `veyra-sync admin delete-account %s`", username, pa.AccountID, username)
		fmt.Println("PASS")
		return nil
	}
	if err := pa.DeleteAccount(ctx, password); err != nil {
		return fmt.Errorf("delete account: %w", err)
	}
	deleted = true
	step("throwaway account deleted (its Vault and Stash data go with it)")
	fmt.Println("PASS")
	return nil
}

// genSource is a deterministic pseudo-random plaintext of any size (splitmix64 per 8 bytes), so a 1 GiB
// test needs no memory.
type genSource struct {
	size int64
	seed uint64
}

func (g genSource) word(w uint64) uint64 {
	z := g.seed + w*0x9E3779B97F4A7C15
	z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9
	z = (z ^ (z >> 27)) * 0x94D049BB133111EB
	return z ^ (z >> 31)
}

func (g genSource) ReadAt(p []byte, off int64) (int, error) {
	if off+int64(len(p)) > g.size {
		return 0, io.ErrUnexpectedEOF
	}
	var buf [8]byte
	for i := 0; i < len(p); {
		pos := off + int64(i)
		binary.LittleEndian.PutUint64(buf[:], g.word(uint64(pos/8)))
		n := copy(p[i:], buf[pos%8:])
		i += n
	}
	return len(p), nil
}

type hashWriter struct{ h hash.Hash }

func (w hashWriter) Write(p []byte) (int, error) { return w.h.Write(p) }

func vaultPerf(ctx context.Context, a, b *vaultclient.Client, mb int, step func(string, ...any)) error {
	size := int64(mb) << 20
	src := genSource{size: size, seed: 0x5eed}
	t := time.Now()
	n, u, err := a.UploadFile(ctx, "", "perf.bin", "application/octet-stream", src, uint64(size))
	if err != nil {
		return fmt.Errorf("perf upload: %w", err)
	}
	up := time.Since(t)
	step("perf: uploaded %d MiB in %.1f s = %.1f MB/s (%d chunks, %d in flight)", mb, up.Seconds(), float64(size)/1e6/up.Seconds(), vaultcrypto.ChunkCount(uint64(size)), a.Parallel)
	bn, err := b.GetNode(ctx, n.NodeId)
	if err != nil {
		return err
	}
	m, err := b.OpenNode(bn)
	if err != nil {
		return err
	}
	h := sha256.New()
	t = time.Now()
	if err := b.Download(ctx, m.Content, hashWriter{h}); err != nil {
		return fmt.Errorf("perf download: %w", err)
	}
	down := time.Since(t)
	ref := sha256.New()
	buf := make([]byte, 4<<20)
	for off := int64(0); off < size; off += int64(len(buf)) {
		k := min(int64(len(buf)), size-off)
		src.ReadAt(buf[:k], off)
		ref.Write(buf[:k])
	}
	if !bytes.Equal(h.Sum(nil), ref.Sum(nil)) || !bytes.Equal(m.ContentHash, u.ContentHash) {
		return errors.New("perf: downloaded bytes differ")
	}
	step("perf: downloaded + verified %d MiB in %.1f s = %.1f MB/s", mb, down.Seconds(), float64(size)/1e6/down.Seconds())
	return nil
}
