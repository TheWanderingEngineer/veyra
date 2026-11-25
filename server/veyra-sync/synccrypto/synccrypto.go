// Package synccrypto is the reference implementation of the client-side cryptography of the Veyra
// Sync protocol v1 (docs/SYNC_PROTOCOL.md §3, §7, §8). Every function maps to libsodium primitives so the
// C++ client (libsodium) can be checked byte for byte against the test vectors in testdata/vectors.json.
//
// The server uses only the signed-message builders and constants from here (to verify device and
// recovery signatures); it never holds a key that could decrypt a record.
package synccrypto

import (
	"bytes"
	"crypto/ed25519"
	"crypto/hkdf"
	"crypto/rand"
	"crypto/sha256"
	"encoding/base64"
	"encoding/binary"
	"errors"
	"fmt"
	"strings"
	"sync"

	"github.com/klauspost/compress/zstd"
	"golang.org/x/crypto/argon2"
	"golang.org/x/crypto/blake2b"
	"golang.org/x/crypto/chacha20poly1305"
	"golang.org/x/crypto/nacl/box"
)

const (
	// FormatV1 is the record envelope format byte.
	FormatV1 = 1
	// KeySize is the size of the ARK, vault key and all derived symmetric keys.
	KeySize = 32
	// HeaderSize is format(1) + epoch(4) + nonce(24).
	HeaderSize = 1 + 4 + chacha20poly1305.NonceSizeX
	// Overhead of the envelope over the padded plaintext.
	Overhead = HeaderSize + chacha20poly1305.Overhead

	CompressionNone = 0
	CompressionZstd = 1

	// KDFArgon2id13 is RecoveryWrap.kdf for crypto_pwhash_ALG_ARGON2ID13.
	KDFArgon2id13 = 1
	// Argon2id "moderate" limits (crypto_pwhash_OPSLIMIT_MODERATE / MEMLIMIT_MODERATE).
	RecoveryOpsLimit = 3
	RecoveryMemLimit = 268435456
	SaltSize         = 16
)

var (
	ErrDecrypt   = errors.New("synccrypto: authentication failed")
	ErrFormat    = errors.New("synccrypto: malformed envelope")
	ErrPadding   = errors.New("synccrypto: bad padding")
	ErrRecovery  = errors.New("synccrypto: malformed recovery key")
	ErrSignature = errors.New("synccrypto: bad signature")
)

// Random returns n random bytes (randombytes_buf).
func Random(n int) []byte {
	b := make([]byte, n)
	if _, err := rand.Read(b); err != nil {
		panic(err)
	}
	return b
}

// LP is the length-prefixed encoding lp(x) = u32be(len(x)) || x.
func LP(x []byte) []byte {
	out := make([]byte, 4+len(x))
	binary.BigEndian.PutUint32(out, uint32(len(x)))
	copy(out[4:], x)
	return out
}

func cat(parts ...[]byte) []byte {
	var b bytes.Buffer
	for _, p := range parts {
		b.Write(p)
	}
	return b.Bytes()
}

func u32(v uint32) []byte { b := make([]byte, 4); binary.BigEndian.PutUint32(b, v); return b }
func u64(v uint64) []byte { b := make([]byte, 8); binary.BigEndian.PutUint64(b, v); return b }

// KDF is HKDF-SHA256 with an empty salt and the given info, 32 bytes of output
// (crypto_kdf_hkdf_sha256_extract with salt NULL/0, then _expand).
func KDF(ikm []byte, info string) []byte {
	k, err := hkdf.Key(sha256.New, ikm, nil, info, KeySize)
	if err != nil {
		panic(err)
	}
	return k
}

// CollectionKeys derives the encryption and record-ID keys of a collection for one key epoch. root is
// the ARK (or the vault key for the passwords collection).
func CollectionKeys(root []byte, collection string, epoch uint32) (enc, id []byte) {
	base := fmt.Sprintf("veyra-sync/v1/collection/%s/epoch/%d/", collection, epoch)
	return KDF(root, base+"enc"), KDF(root, base+"id")
}

// RecordID is b64u(BLAKE2b-128(key = idKey, msg = naturalID)) (crypto_generichash, outlen 16).
func RecordID(idKey []byte, naturalID string) string {
	h, err := blake2b.New(16, idKey)
	if err != nil {
		panic(err)
	}
	h.Write([]byte(naturalID))
	return base64.RawURLEncoding.EncodeToString(h.Sum(nil))
}

func keyedHash256(key, msg []byte) []byte {
	h, err := blake2b.New256(key)
	if err != nil {
		panic(err)
	}
	h.Write(msg)
	return h.Sum(nil)
}

// KeyCheck is the 16-byte key check value of an ARK (SYNC_PROTOCOL §3.1).
func KeyCheck(ark []byte) []byte {
	return keyedHash256(KDF(ark, "veyra-sync/v1/key-check"), []byte("veyra-sync/v1/key-check"))[:16]
}

// DeviceCert vouches for a device's keys with the ARK (SYNC_PROTOCOL §3.5).
func DeviceCert(ark, signPub, boxPub []byte) []byte {
	return keyedHash256(KDF(ark, "veyra-sync/v1/device-cert"), cat([]byte("veyra-sync/v1/device-cert"), LP(signPub), LP(boxPub)))
}

// VerifyDeviceCert reports whether cert is valid for the keys under ark.
func VerifyDeviceCert(ark, signPub, boxPub, cert []byte) bool {
	return len(cert) == 32 && bytes.Equal(DeviceCert(ark, signPub, boxPub), cert)
}

// ---- padding (sodium_pad / sodium_unpad, ISO/IEC 7816-4) ----

// BucketSize returns the padded size for an inner plaintext of n bytes (SYNC_PROTOCOL §3.2).
func BucketSize(n int) int {
	need := n + 1
	if need <= 65536 {
		b := 64
		for b < need {
			b <<= 1
		}
		return b
	}
	return (need + 65535) / 65536 * 65536
}

// Pad appends 0x80 and zero bytes up to the bucket size.
func Pad(inner []byte) []byte {
	b := BucketSize(len(inner))
	out := make([]byte, b)
	copy(out, inner)
	out[len(inner)] = 0x80
	return out
}

// Unpad removes ISO/IEC 7816-4 padding.
func Unpad(p []byte) ([]byte, error) {
	for i := len(p) - 1; i >= 0; i-- {
		switch p[i] {
		case 0x00:
			continue
		case 0x80:
			return p[:i], nil
		default:
			return nil, ErrPadding
		}
	}
	return nil, ErrPadding
}

// ---- record envelope (SYNC_PROTOCOL §3.2) ----

// RecordAAD is the additional data binding a ciphertext to its place.
func RecordAAD(epoch uint32, collection, recordID string, version uint64) []byte {
	return cat([]byte("veyra-sync/v1/record"), []byte{FormatV1}, u32(epoch), LP([]byte(collection)), LP([]byte(recordID)), u64(version))
}

// SealRecord encrypts a serialized PlainRecord. version is the version the record will have after the
// write (expected version + 1). compression is CompressionNone or CompressionZstd (body is compressed
// here). nonce nil = random (it must be nil outside test vectors).
func SealRecord(encKey []byte, epoch uint32, collection, recordID string, version uint64, body []byte, compression byte, nonce []byte) ([]byte, error) {
	data := body
	if compression == CompressionZstd {
		data = compressZstd(body)
	} else if compression != CompressionNone {
		return nil, fmt.Errorf("synccrypto: unknown compression %d", compression)
	}
	inner := append([]byte{compression}, data...)
	aead, err := chacha20poly1305.NewX(encKey)
	if err != nil {
		return nil, err
	}
	if nonce == nil {
		nonce = Random(chacha20poly1305.NonceSizeX)
	}
	if len(nonce) != chacha20poly1305.NonceSizeX {
		return nil, ErrFormat
	}
	out := cat([]byte{FormatV1}, u32(epoch), nonce)
	return aead.Seal(out, nonce, Pad(inner), RecordAAD(epoch, collection, recordID, version)), nil
}

// EnvelopeEpoch reads the key epoch of an envelope without decrypting it.
func EnvelopeEpoch(payload []byte) (uint32, error) {
	if len(payload) < Overhead || payload[0] != FormatV1 {
		return 0, ErrFormat
	}
	return binary.BigEndian.Uint32(payload[1:5]), nil
}

// OpenRecord decrypts an envelope and returns the PlainRecord bytes.
func OpenRecord(encKey []byte, collection, recordID string, version uint64, payload []byte) ([]byte, error) {
	epoch, err := EnvelopeEpoch(payload)
	if err != nil {
		return nil, err
	}
	aead, err := chacha20poly1305.NewX(encKey)
	if err != nil {
		return nil, err
	}
	padded, err := aead.Open(nil, payload[5:HeaderSize], payload[HeaderSize:], RecordAAD(epoch, collection, recordID, version))
	if err != nil {
		return nil, ErrDecrypt
	}
	inner, err := Unpad(padded)
	if err != nil {
		return nil, err
	}
	if len(inner) < 1 {
		return nil, ErrFormat
	}
	switch inner[0] {
	case CompressionNone:
		return inner[1:], nil
	case CompressionZstd:
		return decompressZstd(inner[1:])
	default:
		return nil, ErrFormat
	}
}

// Created on first use, so importers that never compress (the server) pay nothing.
var (
	zenc = sync.OnceValue(func() *zstd.Encoder {
		e, _ := zstd.NewWriter(nil, zstd.WithEncoderLevel(zstd.SpeedDefault))
		return e
	})
	zdec = sync.OnceValue(func() *zstd.Decoder {
		d, _ := zstd.NewReader(nil, zstd.WithDecoderMaxMemory(64<<20))
		return d
	})
)

func compressZstd(b []byte) []byte { return zenc().EncodeAll(b, nil) }

func decompressZstd(b []byte) ([]byte, error) {
	out, err := zdec().DecodeAll(b, nil)
	if err != nil {
		return nil, ErrFormat
	}
	return out, nil
}

// ChooseCompression applies the client rule: zstd only for bodies ≥ 512 bytes when it is smaller.
func ChooseCompression(body []byte) byte {
	if len(body) >= 512 && len(compressZstd(body)) < len(body) {
		return CompressionZstd
	}
	return CompressionNone
}

// ---- key wrapping (recovery wrap, vault wrap) ----

// WrapKey encrypts a 32-byte key: nonce(24) || XChaCha20-Poly1305(key, AAD = label || u32(epoch)).
func WrapKey(wrapKey, key []byte, label string, epoch uint32, nonce []byte) ([]byte, error) {
	aead, err := chacha20poly1305.NewX(wrapKey)
	if err != nil {
		return nil, err
	}
	if nonce == nil {
		nonce = Random(chacha20poly1305.NonceSizeX)
	}
	return aead.Seal(append([]byte{}, nonce...), nonce, key, cat([]byte(label), u32(epoch))), nil
}

// UnwrapKey reverses WrapKey.
func UnwrapKey(wrapKey, wrapped []byte, label string, epoch uint32) ([]byte, error) {
	if len(wrapped) < chacha20poly1305.NonceSizeX+chacha20poly1305.Overhead {
		return nil, ErrFormat
	}
	aead, err := chacha20poly1305.NewX(wrapKey)
	if err != nil {
		return nil, err
	}
	n := chacha20poly1305.NonceSizeX
	k, err := aead.Open(nil, wrapped[:n], wrapped[n:], cat([]byte(label), u32(epoch)))
	if err != nil {
		return nil, ErrDecrypt
	}
	return k, nil
}

const (
	RecoveryWrapLabel = "veyra-sync/v1/recovery-wrap"
	VaultWrapLabel    = "veyra-sync/v1/vault-wrap"
)

// ---- recovery key (SYNC_PROTOCOL §3.1, §7.3) ----

const crockford = "0123456789ABCDEFGHJKMNPQRSTVWXYZ"

// EncodeRecoveryKey encodes 20 bytes as 32 Crockford base32 characters in groups of 4.
func EncodeRecoveryKey(raw []byte) string {
	if len(raw) != 20 {
		panic("recovery key must be 20 bytes")
	}
	var sb strings.Builder
	var acc uint64
	bits := 0
	n := 0
	for _, b := range raw {
		acc = acc<<8 | uint64(b)
		bits += 8
		for bits >= 5 {
			bits -= 5
			if n > 0 && n%4 == 0 {
				sb.WriteByte('-')
			}
			sb.WriteByte(crockford[(acc>>uint(bits))&31])
			n++
		}
	}
	return sb.String()
}

// NewRecoveryKey generates a recovery key (160 random bits).
func NewRecoveryKey() string { return EncodeRecoveryKey(Random(20)) }

// NormalizeRecoveryKey uppercases, removes spaces/dashes and maps O→0, I/L→1.
func NormalizeRecoveryKey(s string) (string, error) {
	var sb strings.Builder
	for _, r := range strings.ToUpper(s) {
		switch {
		case r == ' ' || r == '-' || r == '\t':
			continue
		case r == 'O':
			r = '0'
		case r == 'I' || r == 'L':
			r = '1'
		}
		if !strings.ContainsRune(crockford, r) {
			return "", ErrRecovery
		}
		sb.WriteRune(r)
	}
	if sb.Len() != 32 {
		return "", ErrRecovery
	}
	return sb.String(), nil
}

// RecoveryKeys are derived from the recovery key and the account's salt.
type RecoveryKeys struct {
	Master   []byte
	WrapKey  []byte
	AuthPriv ed25519.PrivateKey
	AuthPub  ed25519.PublicKey
}

// DeriveRecovery runs Argon2id (crypto_pwhash ALG_ARGON2ID13, parallelism 1) on the normalized key.
func DeriveRecovery(recoveryKey string, salt []byte, opslimit, memlimit uint64) (*RecoveryKeys, error) {
	norm, err := NormalizeRecoveryKey(recoveryKey)
	if err != nil {
		return nil, err
	}
	if len(salt) != SaltSize || opslimit < 1 || memlimit < 8192 || memlimit > 4<<30 {
		return nil, fmt.Errorf("synccrypto: bad recovery parameters")
	}
	m := argon2.IDKey([]byte(norm), salt, uint32(opslimit), uint32(memlimit/1024), 1, KeySize)
	priv := ed25519.NewKeyFromSeed(KDF(m, "veyra-sync/v1/recovery/auth"))
	return &RecoveryKeys{Master: m, WrapKey: KDF(m, "veyra-sync/v1/recovery/wrap"), AuthPriv: priv, AuthPub: priv.Public().(ed25519.PublicKey)}, nil
}

// ---- signatures (SYNC_PROTOCOL §7.3, §8) ----

// AuthMessage is what a device signs to get an access token.
func AuthMessage(serverID, deviceID string, challenge []byte) []byte {
	return cat([]byte("veyra-sync/v1/auth"), LP([]byte(serverID)), LP([]byte(deviceID)), LP(challenge))
}

// RecoveryEnrollMessage is what the recovery auth key signs to enroll a device.
func RecoveryEnrollMessage(serverID, accountID string, challenge, signPub, boxPub []byte) []byte {
	return cat([]byte("veyra-sync/v1/recovery-enroll"), LP([]byte(serverID)), LP([]byte(accountID)), LP(challenge), LP(signPub), LP(boxPub))
}

// ---- pairing (SYNC_PROTOCOL §7.2) ----

// PairingCommit is the joiner's commitment to its keys and nonce.
func PairingCommit(boxPub, signPub, joinerNonce []byte) []byte {
	h := blake2b.Sum256(cat([]byte("veyra-sync/v1/pairing/commit"), LP(boxPub), LP(signPub), LP(joinerNonce)))
	return h[:]
}

// PairingSAS is the 6-digit comparison string both devices show.
func PairingSAS(serverID, pairingID string, initiatorPub, boxPub, signPub, initiatorNonce, joinerNonce []byte) string {
	h := blake2b.Sum256(cat([]byte("veyra-sync/v1/pairing/sas"), LP([]byte(serverID)), LP([]byte(pairingID)),
		LP(initiatorPub), LP(boxPub), LP(signPub), LP(initiatorNonce), LP(joinerNonce)))
	return fmt.Sprintf("%06d", binary.BigEndian.Uint64(h[:8])%1000000)
}

// SealPairingPayload is nonce(24) || crypto_box_easy(payload, nonce, recipientPub, senderPriv).
func SealPairingPayload(payload []byte, recipientPub, senderPriv *[32]byte, nonce []byte) []byte {
	var n [24]byte
	if nonce == nil {
		nonce = Random(24)
	}
	copy(n[:], nonce)
	return box.Seal(append([]byte{}, n[:]...), payload, &n, recipientPub, senderPriv)
}

// OpenPairingPayload reverses SealPairingPayload.
func OpenPairingPayload(sealed []byte, senderPub, recipientPriv *[32]byte) ([]byte, error) {
	if len(sealed) < 24+box.Overhead {
		return nil, ErrFormat
	}
	var n [24]byte
	copy(n[:], sealed[:24])
	out, ok := box.Open(nil, sealed[24:], &n, senderPub, recipientPriv)
	if !ok {
		return nil, ErrDecrypt
	}
	return out, nil
}

// SealToDevice is crypto_box_seal(key, boxPub) (ARK delivery after a rotation, §3.6).
func SealToDevice(key []byte, boxPub *[32]byte) []byte {
	out, err := box.SealAnonymous(nil, key, boxPub, rand.Reader)
	if err != nil {
		panic(err)
	}
	return out
}

// OpenSealed is crypto_box_seal_open.
func OpenSealed(sealed []byte, boxPub, boxPriv *[32]byte) ([]byte, error) {
	out, ok := box.OpenAnonymous(nil, sealed, boxPub, boxPriv)
	if !ok {
		return nil, ErrDecrypt
	}
	return out, nil
}

// GenerateBoxKey makes an X25519 key pair (crypto_box_keypair).
func GenerateBoxKey() (pub, priv *[32]byte) {
	pub, priv, err := box.GenerateKey(rand.Reader)
	if err != nil {
		panic(err)
	}
	return pub, priv
}
