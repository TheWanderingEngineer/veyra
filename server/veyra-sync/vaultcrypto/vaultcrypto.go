// Package vaultcrypto is the reference implementation of the client-side cryptography of Veyra Vault and
// Stash v1 (docs/VAULT_SPEC.md §3.2, §3.3, §4): key derivation, the keyring envelope, node / stash / prefs
// meta envelopes, content chunks and their geometry, hashes and name tags. Every function maps to libsodium
// primitives (the same ones as Sync, SYNC_PROTOCOL §3), so the C++ client is checked byte for byte against
// testdata/vectors.json (`go test ./vaultcrypto -run TestVectors -update` regenerates it;
// testdata/verify_libsodium.py cross-checks it with libsodium).
//
// The server uses only the geometry and hash helpers (chunk lengths, manifest hash); it never holds a key.
package vaultcrypto

import (
	"bytes"
	"crypto/rand"
	"crypto/sha256"
	"encoding/base64"
	"encoding/binary"
	"encoding/hex"
	"errors"
	"fmt"
	"hash"
	"sync"

	"github.com/klauspost/compress/zstd"
	"golang.org/x/crypto/blake2b"
	"golang.org/x/crypto/chacha20poly1305"
	"google.golang.org/protobuf/proto"

	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/synccrypto"
	vpb "github.com/TheWanderingEngineer/veyra/server/veyra-sync/syncpb/vaultpb"
)

const (
	FormatV1 = 1
	KeySize  = 32
	IDBytes  = 16 // node, content, item and op IDs
	IDChars  = 22 // b64u of 16 bytes

	// Content chunks (§4.6).
	ChunkSize      = 4194304            // CS: plaintext bytes per chunk
	ChunkOverhead  = 1 + 24 + 16        // format, nonce, tag
	ChunkStride    = ChunkSize + 41     // 4194345: ciphertext offset step
	MaxLastPadded  = ChunkSize + 65536  // largest padded last chunk
	MaxChunkCipher = MaxLastPadded + 41 // 4259881: largest chunk ciphertext (max chunk PUT body)
	MinLastCipher  = 256 + 41           // 297: smallest chunk ciphertext (empty file)
	MaxChunks      = 16384              // 64 GiB

	// Envelopes (§4.2-§4.5).
	EnvelopeHeader = 1 + 4 + 24                          // format, gen (or ark epoch), nonce
	MinEnvelope    = EnvelopeHeader + 64 + 16            // smallest padded bucket + tag
	MinKeyring     = EnvelopeHeader + 16                 // raw protobuf, may be tiny
	MaxPaddedMeta  = 65536                               // padded plaintext of a meta / stash / prefs envelope
	MaxMetaBytes   = MaxPaddedMeta + EnvelopeHeader + 16 // 65581: whole envelope (64 KiB of padded plaintext)
	MaxDecompress  = 1 << 20                             // zstd inner bodies

	CompressionNone = 0
	CompressionZstd = 1
)

// Labels (KDF info strings and AAD prefixes), ASCII without terminator.
const (
	LabelKeyring  = "veyra-vault/v1/keyring" // KDF info and AAD label
	LabelMeta     = "veyra-vault/v1/meta"    // KDF info
	LabelStash    = "veyra-vault/v1/stash"   // KDF info and AAD label
	LabelPrefs    = "veyra-vault/v1/prefs"   // KDF info and AAD label
	LabelNode     = "veyra-vault/v1/node"    // AAD label
	LabelChunk    = "veyra-vault/v1/chunk"   // AAD label
	LabelManifest = "veyra-vault/v1/manifest"
	LabelNameTag  = "veyra-vault/v1/name-tag"
)

var (
	ErrDecrypt   = errors.New("vaultcrypto: authentication failed")
	ErrFormat    = errors.New("vaultcrypto: malformed envelope or chunk")
	ErrTooLarge  = errors.New("vaultcrypto: envelope larger than 64 KiB")
	ErrGen       = errors.New("vaultcrypto: unknown key generation")
	ErrIntegrity = errors.New("vaultcrypto: meta contradicts the server's fields")
	ErrGeometry  = errors.New("vaultcrypto: chunk length does not match the geometry")
)

// Random returns n random bytes (randombytes_buf).
func Random(n int) []byte {
	b := make([]byte, n)
	if _, err := rand.Read(b); err != nil {
		panic(err)
	}
	return b
}

// NewID returns 16 random bytes as b64u (22 characters): node, content and stash item IDs.
func NewID() string { return base64.RawURLEncoding.EncodeToString(Random(IDBytes)) }

// IDBytesOf decodes a b64u ID; ok is false unless it is 22 characters that decode to exactly 16 bytes
// with zero padding bits (the canonical form NewID produces).
func IDBytesOf(id string) ([]byte, bool) {
	if len(id) != IDChars {
		return nil, false
	}
	b, err := base64.RawURLEncoding.Strict().DecodeString(id)
	if err != nil || len(b) != IDBytes {
		return nil, false
	}
	return b, true
}

// ValidID reports whether id is a canonical 16-byte b64u ID.
func ValidID(id string) bool { _, ok := IDBytesOf(id); return ok }

// IDHex is the lowercase hex of the raw ID bytes: the content file name on disk (§3).
func IDHex(id string) string {
	b, ok := IDBytesOf(id)
	if !ok {
		return ""
	}
	return hex.EncodeToString(b)
}

func u32(v uint32) []byte { b := make([]byte, 4); binary.BigEndian.PutUint32(b, v); return b }
func u64(v uint64) []byte { b := make([]byte, 8); binary.BigEndian.PutUint64(b, v); return b }
func lp(s string) []byte  { return synccrypto.LP([]byte(s)) }

func cat(parts ...[]byte) []byte {
	var b bytes.Buffer
	for _, p := range parts {
		b.Write(p)
	}
	return b.Bytes()
}

// ---- key derivation (§4.1) ----

// KeyringWrapKey = KDF(ARK_e, "veyra-vault/v1/keyring").
func KeyringWrapKey(ark []byte) []byte { return synccrypto.KDF(ark, LabelKeyring) }

// MetaKey M_g = KDF(VK_g, "veyra-vault/v1/meta").
func MetaKey(vk []byte) []byte { return synccrypto.KDF(vk, LabelMeta) }

// StashKey S_g = KDF(VK_g, "veyra-vault/v1/stash").
func StashKey(vk []byte) []byte { return synccrypto.KDF(vk, LabelStash) }

// PrefsKey P_g = KDF(VK_g, "veyra-vault/v1/prefs").
func PrefsKey(vk []byte) []byte { return synccrypto.KDF(vk, LabelPrefs) }

// ---- chunk geometry (§4.6) ----

// ChunkCount n = max(1, ceil(plain_size / CS)).
func ChunkCount(plainSize uint64) uint32 {
	if plainSize == 0 {
		return 1
	}
	return uint32((plainSize + ChunkSize - 1) / ChunkSize)
}

// LastPlainSize r = plain_size - (n-1)*CS.
func LastPlainSize(plainSize uint64) uint64 {
	return plainSize - uint64(ChunkCount(plainSize)-1)*ChunkSize
}

// PaddedSize is P for a last chunk of r plaintext bytes: L = r+1; L <= 65536: max(256, next power of two
// >= L); else L rounded up to a multiple of 65536.
func PaddedSize(r uint64) uint64 {
	l := r + 1
	if l <= 65536 {
		p := uint64(256)
		for p < l {
			p <<= 1
		}
		return p
	}
	return (l + 65535) / 65536 * 65536
}

// LastPaddedSize is P of a content of plainSize bytes.
func LastPaddedSize(plainSize uint64) uint64 { return PaddedSize(LastPlainSize(plainSize)) }

// ChunkPlainSize is the plaintext length of chunk index (before padding).
func ChunkPlainSize(plainSize uint64, index uint32) uint64 {
	if index+1 < ChunkCount(plainSize) {
		return ChunkSize
	}
	return LastPlainSize(plainSize)
}

// ChunkCipherSize is the ciphertext length of chunk index.
func ChunkCipherSize(plainSize uint64, index uint32) uint64 {
	if index+1 < ChunkCount(plainSize) {
		return ChunkStride
	}
	return LastPaddedSize(plainSize) + ChunkOverhead
}

// CipherSize = (n-1)*stride + P + 41.
func CipherSize(plainSize uint64) uint64 {
	return uint64(ChunkCount(plainSize)-1)*ChunkStride + LastPaddedSize(plainSize) + ChunkOverhead
}

// PlausibleGeometry is the server's check of CreateUpload (§6.3), without keys: chunk_count in
// 1..MaxChunks and a last chunk ciphertext between 297 and 4,259,881 bytes.
func PlausibleGeometry(cipherSize uint64, chunkCount uint32) bool {
	if chunkCount < 1 || chunkCount > MaxChunks {
		return false
	}
	head := uint64(chunkCount-1) * ChunkStride
	if cipherSize <= head {
		return false
	}
	last := cipherSize - head
	return last >= MinLastCipher && last <= MaxChunkCipher
}

// StoredChunkLen is the ciphertext length of chunk index of a stored content (server side, from the
// declared cipher_size and chunk_count; 0 if index is out of range).
func StoredChunkLen(cipherSize uint64, chunkCount, index uint32) uint64 {
	if index >= chunkCount {
		return 0
	}
	if index+1 < chunkCount {
		return ChunkStride
	}
	return cipherSize - uint64(chunkCount-1)*ChunkStride
}

// ---- chunks ----

// ChunkAAD = "veyra-vault/v1/chunk" || u8(1) || lp(content_id) || u32(index) || u32(chunk_count) || u64(plain_size).
func ChunkAAD(contentID string, index, chunkCount uint32, plainSize uint64) []byte {
	return cat([]byte(LabelChunk), []byte{FormatV1}, lp(contentID), u32(index), u32(chunkCount), u64(plainSize))
}

func padTo(b []byte, size uint64) []byte {
	out := make([]byte, size)
	copy(out, b)
	out[len(b)] = 0x80
	return out
}

// unpadBlock is sodium_unpad: the 0x80 marker must lie within the last blockSize bytes.
func unpadBlock(p []byte, blockSize int) ([]byte, error) {
	if blockSize <= 0 || len(p) < blockSize || len(p)%blockSize != 0 {
		return nil, ErrFormat
	}
	stop := len(p) - blockSize
	for i := len(p) - 1; i >= stop; i-- {
		switch p[i] {
		case 0x00:
			continue
		case 0x80:
			return p[:i], nil
		default:
			return nil, ErrFormat
		}
	}
	return nil, ErrFormat
}

// SealChunk encrypts chunk index of a content: plain must be exactly ChunkPlainSize bytes; the last chunk
// is padded to P here. nonce nil = random (it must be nil outside test vectors). Returns
// u8(1) || nonce(24) || ciphertext+tag.
func SealChunk(fileKey []byte, contentID string, index uint32, plainSize uint64, plain, nonce []byte) ([]byte, error) {
	n := ChunkCount(plainSize)
	if index >= n || uint64(len(plain)) != ChunkPlainSize(plainSize, index) {
		return nil, ErrGeometry
	}
	aead, err := chacha20poly1305.NewX(fileKey)
	if err != nil {
		return nil, err
	}
	if nonce == nil {
		nonce = Random(chacha20poly1305.NonceSizeX)
	}
	if len(nonce) != chacha20poly1305.NonceSizeX {
		return nil, ErrFormat
	}
	body := plain
	if index == n-1 {
		body = padTo(plain, LastPaddedSize(plainSize))
	}
	out := make([]byte, 0, 1+24+len(body)+16)
	out = append(out, FormatV1)
	out = append(out, nonce...)
	return aead.Seal(out, nonce, body, ChunkAAD(contentID, index, n, plainSize)), nil
}

// OpenChunk decrypts chunk index and returns its plaintext (unpadded for the last chunk), checking the
// lengths against the geometry.
func OpenChunk(fileKey []byte, contentID string, index uint32, plainSize uint64, ct []byte) ([]byte, error) {
	n := ChunkCount(plainSize)
	if index >= n || uint64(len(ct)) != ChunkCipherSize(plainSize, index) || ct[0] != FormatV1 {
		return nil, ErrGeometry
	}
	aead, err := chacha20poly1305.NewX(fileKey)
	if err != nil {
		return nil, err
	}
	pt, err := aead.Open(nil, ct[1:25], ct[25:], ChunkAAD(contentID, index, n, plainSize))
	if err != nil {
		return nil, ErrDecrypt
	}
	if index < n-1 {
		return pt, nil
	}
	p := LastPaddedSize(plainSize)
	out, err := unpadBlock(pt, int(p))
	if err != nil {
		return nil, err
	}
	if uint64(len(out)) != LastPlainSize(plainSize) {
		return nil, ErrGeometry
	}
	return out, nil
}

// ---- hashes (§4.7) ----

// ChunkSHA256 = SHA-256(chunk ciphertext).
func ChunkSHA256(ct []byte) []byte { s := sha256.Sum256(ct); return s[:] }

// ManifestHash = SHA-256("veyra-vault/v1/manifest" || u32(chunk_count) || u64(cipher_size) || sha_0 || ...).
// hashes is the concatenation of the n chunk hashes (n*32 bytes).
func ManifestHash(chunkCount uint32, cipherSize uint64, hashes []byte) []byte {
	h := sha256.New()
	h.Write([]byte(LabelManifest))
	h.Write(u32(chunkCount))
	h.Write(u64(cipherSize))
	h.Write(hashes)
	return h.Sum(nil)
}

// NewContentHasher streams content_hash = BLAKE2b-256(plaintext), unkeyed.
func NewContentHasher() hash.Hash {
	h, err := blake2b.New256(nil)
	if err != nil {
		panic(err)
	}
	return h
}

// ContentHash of a whole plaintext.
func ContentHash(plain []byte) []byte { s := blake2b.Sum256(plain); return s[:] }

// ---- envelopes (§4.2-§4.5) ----

var (
	zenc = sync.OnceValue(func() *zstd.Encoder {
		e, _ := zstd.NewWriter(nil, zstd.WithEncoderLevel(zstd.SpeedDefault))
		return e
	})
	zdec = sync.OnceValue(func() *zstd.Decoder {
		d, _ := zstd.NewReader(nil, zstd.WithDecoderMaxMemory(MaxDecompress), zstd.WithDecoderMaxWindow(MaxDecompress))
		return d
	})
)

// Compression of a meta body: Auto = the Sync rule (zstd when the body is >= 512 bytes and the result
// is smaller), None (test vectors), Zstd (forced, tests).
type Compression int

const (
	Auto Compression = iota
	None
	Zstd
)

func sealEnvelope(key []byte, header uint32, body, aad []byte, comp Compression, nonce []byte) ([]byte, error) {
	c := byte(CompressionNone)
	data := body
	switch comp {
	case Auto:
		if len(body) >= 512 {
			if z := zenc().EncodeAll(body, nil); len(z) < len(body) {
				c, data = CompressionZstd, z
			}
		}
	case Zstd:
		c, data = CompressionZstd, zenc().EncodeAll(body, nil)
	}
	inner := append([]byte{c}, data...)
	padded := synccrypto.Pad(inner)
	if EnvelopeHeader+len(padded)+16 > MaxMetaBytes {
		return nil, ErrTooLarge
	}
	aead, err := chacha20poly1305.NewX(key)
	if err != nil {
		return nil, err
	}
	if nonce == nil {
		nonce = Random(chacha20poly1305.NonceSizeX)
	}
	if len(nonce) != chacha20poly1305.NonceSizeX {
		return nil, ErrFormat
	}
	out := cat([]byte{FormatV1}, u32(header), nonce)
	return aead.Seal(out, nonce, padded, aad), nil
}

func openEnvelope(key, env, aad []byte) ([]byte, error) {
	if len(env) < MinEnvelope || len(env) > MaxMetaBytes || env[0] != FormatV1 {
		return nil, ErrFormat
	}
	aead, err := chacha20poly1305.NewX(key)
	if err != nil {
		return nil, err
	}
	padded, err := aead.Open(nil, env[5:EnvelopeHeader], env[EnvelopeHeader:], aad)
	if err != nil {
		return nil, ErrDecrypt
	}
	inner, err := synccrypto.Unpad(padded)
	if err != nil || len(inner) < 1 {
		return nil, ErrFormat
	}
	switch inner[0] {
	case CompressionNone:
		return inner[1:], nil
	case CompressionZstd:
		out, err := zdec().DecodeAll(inner[1:], nil)
		if err != nil || len(out) > MaxDecompress {
			return nil, ErrFormat
		}
		return out, nil
	default:
		return nil, ErrFormat
	}
}

// EnvelopeHeaderValue reads the u32 after the format byte: the gen of a meta / stash / prefs envelope,
// the ARK epoch of a keyring envelope. The server uses it for meta_gen.
func EnvelopeHeaderValue(env []byte) (uint32, error) {
	if len(env) < 5 || env[0] != FormatV1 {
		return 0, ErrFormat
	}
	return binary.BigEndian.Uint32(env[1:5]), nil
}

// ---- keyring (§4.2) ----

// KeyringAAD = "veyra-vault/v1/keyring" || u8(1) || u32(ark_epoch) || lp(account_id) || u64(version).
func KeyringAAD(arkEpoch uint32, accountID string, version uint64) []byte {
	return cat([]byte(LabelKeyring), []byte{FormatV1}, u32(arkEpoch), lp(accountID), u64(version))
}

// NewKeyring makes a fresh keyring: generation 1 (current) and a new tag key.
func NewKeyring(arkEpoch uint32, nowMs int64) *vpb.VaultKeyring {
	return &vpb.VaultKeyring{
		Gens:       []*vpb.KeyGeneration{{Gen: 1, Key: Random(KeySize), CreatedMs: nowMs, ArkEpoch: arkEpoch}},
		CurrentGen: 1,
		TagKey:     Random(KeySize),
		CreatedMs:  nowMs,
	}
}

// AddGeneration adds generation current+1 made under arkEpoch and makes it current (ARK rotation).
func AddGeneration(kr *vpb.VaultKeyring, arkEpoch uint32, nowMs int64) {
	next := kr.CurrentGen + 1
	for _, g := range kr.Gens {
		if g.Gen >= next {
			next = g.Gen + 1
		}
	}
	kr.Gens = append(kr.Gens, &vpb.KeyGeneration{Gen: next, Key: Random(KeySize), CreatedMs: nowMs, ArkEpoch: arkEpoch})
	kr.CurrentGen = next
}

// GenKey returns VK_g, or nil when the keyring has no such generation.
func GenKey(kr *vpb.VaultKeyring, gen uint32) []byte {
	for _, g := range kr.Gens {
		if g.Gen == gen && len(g.Key) == KeySize {
			return g.Key
		}
	}
	return nil
}

var detMarshal = proto.MarshalOptions{Deterministic: true}

// SealKeyring = u8(1) || u32(ark_epoch) || nonce || XChaCha20-Poly1305(KeyringWrapKey(ARK), VaultKeyring
// protobuf, KeyringAAD). version is the keyring version the write will have (expected + 1). The plaintext
// is the protobuf itself (no compression byte, no padding: the keyring is small and fixed-shape).
func SealKeyring(kr *vpb.VaultKeyring, ark []byte, arkEpoch uint32, accountID string, version uint64, nonce []byte) ([]byte, error) {
	body, err := detMarshal.Marshal(kr)
	if err != nil {
		return nil, err
	}
	aead, err := chacha20poly1305.NewX(KeyringWrapKey(ark))
	if err != nil {
		return nil, err
	}
	if nonce == nil {
		nonce = Random(chacha20poly1305.NonceSizeX)
	}
	if len(nonce) != chacha20poly1305.NonceSizeX {
		return nil, ErrFormat
	}
	out := cat([]byte{FormatV1}, u32(arkEpoch), nonce)
	env := aead.Seal(out, nonce, body, KeyringAAD(arkEpoch, accountID, version))
	if len(env) > MaxMetaBytes {
		return nil, ErrTooLarge
	}
	return env, nil
}

// KeyringEpoch reads the ARK epoch from a keyring envelope's header.
func KeyringEpoch(env []byte) (uint32, error) {
	if len(env) < MinKeyring {
		return 0, ErrFormat
	}
	return EnvelopeHeaderValue(env)
}

// OpenKeyring decrypts a keyring envelope with the ARK of the epoch named in its header.
func OpenKeyring(env, ark []byte, accountID string, version uint64) (*vpb.VaultKeyring, error) {
	epoch, err := KeyringEpoch(env)
	if err != nil {
		return nil, err
	}
	aead, err := chacha20poly1305.NewX(KeyringWrapKey(ark))
	if err != nil {
		return nil, err
	}
	body, err := aead.Open(nil, env[5:EnvelopeHeader], env[EnvelopeHeader:], KeyringAAD(epoch, accountID, version))
	if err != nil {
		return nil, ErrDecrypt
	}
	var kr vpb.VaultKeyring
	if err := proto.Unmarshal(body, &kr); err != nil {
		return nil, ErrFormat
	}
	if len(kr.TagKey) != KeySize || GenKey(&kr, kr.CurrentGen) == nil {
		return nil, ErrFormat
	}
	return &kr, nil
}

// ---- node meta (§4.3) ----

// NodeAAD = "veyra-vault/v1/node" || u8(1) || u32(gen) || lp(account_id) || lp(node_id) || lp(parent_id)
// || u64(version) || u8(folder).
func NodeAAD(gen uint32, accountID, nodeID, parentID string, version uint64, folder bool) []byte {
	f := byte(0)
	if folder {
		f = 1
	}
	return cat([]byte(LabelNode), []byte{FormatV1}, u32(gen), lp(accountID), lp(nodeID), lp(parentID), u64(version), []byte{f})
}

// NodePlace is what a node meta is bound to: the node after this write.
type NodePlace struct {
	AccountID, NodeID, ParentID string
	Version                     uint64 // after this write
	Folder                      bool
}

// SealNodeMeta seals a VaultNodeMeta with the keyring's current generation.
func SealNodeMeta(kr *vpb.VaultKeyring, m *vpb.VaultNodeMeta, at NodePlace, comp Compression, nonce []byte) ([]byte, error) {
	return SealNodeMetaGen(kr, kr.CurrentGen, m, at, comp, nonce)
}

// SealNodeMetaGen seals with a given generation (vectors, tests).
func SealNodeMetaGen(kr *vpb.VaultKeyring, gen uint32, m *vpb.VaultNodeMeta, at NodePlace, comp Compression, nonce []byte) ([]byte, error) {
	vk := GenKey(kr, gen)
	if vk == nil {
		return nil, ErrGen
	}
	body, err := detMarshal.Marshal(m)
	if err != nil {
		return nil, err
	}
	return sealEnvelope(MetaKey(vk), gen, body, NodeAAD(gen, at.AccountID, at.NodeID, at.ParentID, at.Version, at.Folder), comp, nonce)
}

// OpenNodeMeta opens a node meta and checks it against the server's folder flag (kind FOLDER iff folder).
// The caller also checks content/thumb IDs and the name (§4.3).
func OpenNodeMeta(kr *vpb.VaultKeyring, env []byte, at NodePlace) (*vpb.VaultNodeMeta, error) {
	gen, err := EnvelopeHeaderValue(env)
	if err != nil {
		return nil, err
	}
	vk := GenKey(kr, gen)
	if vk == nil {
		return nil, ErrGen
	}
	body, err := openEnvelope(MetaKey(vk), env, NodeAAD(gen, at.AccountID, at.NodeID, at.ParentID, at.Version, at.Folder))
	if err != nil {
		return nil, err
	}
	var m vpb.VaultNodeMeta
	if err := proto.Unmarshal(body, &m); err != nil {
		return nil, ErrFormat
	}
	if (m.Kind == vpb.VaultNodeMeta_FOLDER) != at.Folder {
		return nil, ErrIntegrity
	}
	return &m, nil
}

// ---- stash item meta (§4.4) ----

// StashAAD = "veyra-vault/v1/stash" || u8(1) || u32(gen) || lp(account_id) || lp(item_id) || u64(version).
func StashAAD(gen uint32, accountID, itemID string, version uint64) []byte {
	return cat([]byte(LabelStash), []byte{FormatV1}, u32(gen), lp(accountID), lp(itemID), u64(version))
}

// SealStashMeta seals a StashItemMeta with the current generation's stash key.
func SealStashMeta(kr *vpb.VaultKeyring, m *vpb.StashItemMeta, accountID, itemID string, version uint64, comp Compression, nonce []byte) ([]byte, error) {
	vk := GenKey(kr, kr.CurrentGen)
	if vk == nil {
		return nil, ErrGen
	}
	body, err := detMarshal.Marshal(m)
	if err != nil {
		return nil, err
	}
	return sealEnvelope(StashKey(vk), kr.CurrentGen, body, StashAAD(kr.CurrentGen, accountID, itemID, version), comp, nonce)
}

// OpenStashMeta opens a stash item meta.
func OpenStashMeta(kr *vpb.VaultKeyring, env []byte, accountID, itemID string, version uint64) (*vpb.StashItemMeta, error) {
	gen, err := EnvelopeHeaderValue(env)
	if err != nil {
		return nil, err
	}
	vk := GenKey(kr, gen)
	if vk == nil {
		return nil, ErrGen
	}
	body, err := openEnvelope(StashKey(vk), env, StashAAD(gen, accountID, itemID, version))
	if err != nil {
		return nil, err
	}
	var m vpb.StashItemMeta
	if err := proto.Unmarshal(body, &m); err != nil {
		return nil, ErrFormat
	}
	return &m, nil
}

// ---- prefs (§4.5) ----

// PrefsAAD = "veyra-vault/v1/prefs" || u8(1) || u32(gen) || lp(account_id) || u64(version).
func PrefsAAD(gen uint32, accountID string, version uint64) []byte {
	return cat([]byte(LabelPrefs), []byte{FormatV1}, u32(gen), lp(accountID), u64(version))
}

// SealPrefs seals VaultPrefs with the current generation's prefs key.
func SealPrefs(kr *vpb.VaultKeyring, p *vpb.VaultPrefs, accountID string, version uint64, comp Compression, nonce []byte) ([]byte, error) {
	vk := GenKey(kr, kr.CurrentGen)
	if vk == nil {
		return nil, ErrGen
	}
	body, err := detMarshal.Marshal(p)
	if err != nil {
		return nil, err
	}
	return sealEnvelope(PrefsKey(vk), kr.CurrentGen, body, PrefsAAD(kr.CurrentGen, accountID, version), comp, nonce)
}

// OpenPrefs opens a prefs envelope.
func OpenPrefs(kr *vpb.VaultKeyring, env []byte, accountID string, version uint64) (*vpb.VaultPrefs, error) {
	gen, err := EnvelopeHeaderValue(env)
	if err != nil {
		return nil, err
	}
	vk := GenKey(kr, gen)
	if vk == nil {
		return nil, ErrGen
	}
	body, err := openEnvelope(PrefsKey(vk), env, PrefsAAD(gen, accountID, version))
	if err != nil {
		return nil, err
	}
	var p vpb.VaultPrefs
	if err := proto.Unmarshal(body, &p); err != nil {
		return nil, ErrFormat
	}
	return &p, nil
}

// ---- helpers for content refs ----

// Geometry describes a content's chunks from its plaintext size.
type Geometry struct {
	PlainSize  uint64
	ChunkCount uint32
	CipherSize uint64
}

func GeometryOf(plainSize uint64) Geometry {
	return Geometry{PlainSize: plainSize, ChunkCount: ChunkCount(plainSize), CipherSize: CipherSize(plainSize)}
}

func (g Geometry) String() string {
	return fmt.Sprintf("plain %d, %d chunks, cipher %d", g.PlainSize, g.ChunkCount, g.CipherSize)
}
