package vaultcrypto

import (
	"bytes"
	"encoding/base64"
	"encoding/hex"
	"encoding/json"
	"errors"
	"flag"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"testing"
	"time"

	"google.golang.org/protobuf/proto"

	vpb "github.com/TheWanderingEngineer/veyra/server/veyra-sync/syncpb/vaultpb"
)

// Run `go test ./vaultcrypto -run TestVectors -update` to regenerate testdata/vectors.json after an
// intentional protocol change.
var update = flag.Bool("update", false, "rewrite testdata/vectors.json")

func seq(start byte, n int) []byte {
	b := make([]byte, n)
	for i := range b {
		b[i] = start + byte(i)
	}
	return b
}

// pattern is the plaintext of the chunk vectors: byte i = i mod 251.
func pattern(n uint64) []byte {
	b := make([]byte, n)
	for i := range b {
		b[i] = byte(uint64(i) % 251)
	}
	return b
}

// chunkNonce is the fixed nonce of chunk i in the vectors: 24 consecutive bytes starting at 0x40+i.
func chunkNonce(i uint32) []byte { return seq(byte(0x40+i), 24) }

var chunkSizes = []uint64{0, 1, 255, 256, 65535, 65536, 65537, ChunkSize - 1, ChunkSize, ChunkSize + 1, 2*ChunkSize + 5}

const fullHexLimit = 65577 // chunk ciphertexts up to this length are stored in full, longer ones as SHA-256

var (
	vAccount = "CCCCCCCCCCCCCCCCCCCCCA" // canonical b64u of 16 bytes
	vParent  = b64(seq(0x70, 16))
	vNode    = b64(seq(0x71, 16))
)

func b64(b []byte) string { return base64.RawURLEncoding.EncodeToString(b) }

func testKeyring() *vpb.VaultKeyring {
	return &vpb.VaultKeyring{
		Gens:       []*vpb.KeyGeneration{{Gen: 1, Key: seq(0x10, 32), CreatedMs: 1764201600000, ArkEpoch: 1}},
		CurrentGen: 1,
		TagKey:     seq(0x55, 32),
		CreatedMs:  1764201600000,
	}
}

func contentRef() *vpb.ContentRef {
	return &vpb.ContentRef{ContentId: b64(seq(0x90, 16)), FileKey: seq(0x33, 32), PlainSize: 65537, ChunkSize: ChunkSize,
		CipherSize: CipherSize(65537), ManifestHash: seq(0xa0, 32), ContentHash: seq(0xb0, 32), Mime: "image/png"}
}

// vectors computes every vector from fixed inputs. Keys are what tests/unit/vault_crypto_test.cc reads.
func vectors(t *testing.T) map[string]string {
	h := hex.EncodeToString
	v := map[string]string{}
	v["_doc_conventions"] = "All byte values are lowercase hex unless the key says otherwise (IDs are b64u strings, names are UTF-8 text). " +
		"lp(x) = u32be(len x) || x; u32/u64 big-endian. Fixed nonces are for vectors only. Protobuf bodies (*_proto) are Go deterministic " +
		"serializations; a C++ client should parse and compare fields, and when it re-seals use these exact bytes as the plaintext. account_id = " + vAccount + "."
	v["account_id"] = vAccount

	// 1. KDF.
	ark1, ark2 := seq(0x00, 32), seq(0x80, 32)
	vk1 := seq(0x10, 32)
	v["_doc_kdf"] = "KDF(ikm, info) = HKDF-SHA256(salt empty, ikm, info, 32). keyring_wrap_key_e1 = KDF(ark_e1, \"veyra-vault/v1/keyring\"), " +
		"keyring_wrap_key_e2 likewise with ark_e2; meta_key_g1 / stash_key_g1 / prefs_key_g1 = KDF(vk_g1, \"veyra-vault/v1/meta\" | \"veyra-vault/v1/stash\" | \"veyra-vault/v1/prefs\")."
	v["ark_e1"], v["ark_e2"], v["vk_g1"] = h(ark1), h(ark2), h(vk1)
	v["keyring_wrap_key_e1"] = h(KeyringWrapKey(ark1))
	v["keyring_wrap_key_e2"] = h(KeyringWrapKey(ark2))
	v["meta_key_g1"] = h(MetaKey(vk1))
	v["stash_key_g1"] = h(StashKey(vk1))
	v["prefs_key_g1"] = h(PrefsKey(vk1))

	// 2. Keyring envelopes.
	kr := testKeyring()
	kr1, _ := detMarshal.Marshal(kr)
	kr2m := proto.Clone(kr).(*vpb.VaultKeyring)
	kr2m.Gens = append(kr2m.Gens, &vpb.KeyGeneration{Gen: 2, Key: seq(0x20, 32), CreatedMs: 1764288000000, ArkEpoch: 2})
	kr2m.CurrentGen = 2
	kr2, _ := detMarshal.Marshal(kr2m)
	v["_doc_keyring"] = "keyring_e1_v1 = u8(1) || u32(1) || nonce || XChaCha20-Poly1305-IETF(key = keyring_wrap_key_e1, plaintext = keyring_g1_proto (VaultKeyring, " +
		"no padding, no compression byte), aad = keyring_e1_v1_aad), aad = \"veyra-vault/v1/keyring\" || u8(1) || u32(ark_epoch) || lp(account_id) || u64(version). " +
		"keyring_e2_v7 seals keyring_g2_proto (gen 1 kept, gen 2 = vk_g2 added under epoch 2, current_gen 2) under ark_e2 for version 7. Opening keyring_e1_v1 " +
		"must FAIL with account id keyring_wrong_account_id, with version 2, or with ark_e2 (and keyring_e2_v7 with ark_e1 or version 6)."
	v["keyring_nonce"] = h(seq(0x40, 24))
	v["keyring_g1_proto"] = h(kr1)
	v["keyring_g2_proto"] = h(kr2)
	v["vk_g2"] = h(seq(0x20, 32))
	v["tag_key"] = h(seq(0x55, 32))
	e1, err := SealKeyring(kr, ark1, 1, vAccount, 1, seq(0x40, 24))
	if err != nil {
		t.Fatal(err)
	}
	e2, err := SealKeyring(kr2m, ark2, 2, vAccount, 7, seq(0x40, 24))
	if err != nil {
		t.Fatal(err)
	}
	v["keyring_e1_v1_aad"] = h(KeyringAAD(1, vAccount, 1))
	v["keyring_e1_v1"] = h(e1)
	v["keyring_e2_v7_aad"] = h(KeyringAAD(2, vAccount, 7))
	v["keyring_e2_v7"] = h(e2)
	v["keyring_wrong_account_id"] = "DCCCCCCCCCCCCCCCCCCCCA"

	// 3. Node metas (compression 0).
	v["_doc_node_meta"] = "node_meta_<case> = u8(1) || u32(gen 1) || nonce || XChaCha20-Poly1305(meta_key_g1, padded(u8(0) || node_meta_<case>_proto), aad); " +
		"padded = sodium_pad to max(64, next power of two >= len+1) (Sync bucket rule); aad = \"veyra-vault/v1/node\" || u8(1) || u32(gen) || lp(account_id) " +
		"|| lp(node_id) || lp(parent_id) || u64(version) || u8(folder). node_id and parent_id per case in node_meta_<case>_node_id / _parent_id (parent \"\" = root), " +
		"version in _version, folder in _folder (1/0). Opening any of them with the folder byte flipped must FAIL. The note case has a protobuf >= 512 bytes " +
		"and still uses compression 0 (vectors never compress; real clients may)."
	file := &vpb.VaultNodeMeta{Kind: vpb.VaultNodeMeta_FILE, Name: "Report 2026.PDF", Mime: "application/pdf", Size: 65537, Content: contentRef(),
		Thumb: &vpb.Thumbnail{Content: &vpb.ContentRef{ContentId: b64(seq(0x91, 16)), FileKey: seq(0x34, 32), PlainSize: 4000, ChunkSize: ChunkSize,
			CipherSize: CipherSize(4000), ManifestHash: seq(0xa1, 32), ContentHash: seq(0xb1, 32), Mime: "image/webp"}, Width: 320, Height: 240},
		Tags: []string{"work", "Q3"}, CreatedMs: 1764201600000, ModifiedMs: 1764201660000, FileMtimeMs: 1764100000000, Source: "drop",
		OriginUrl: "https://example.com/r", AddedBy: &vpb.DeviceRef{DeviceId: "BBBBBBBBBBBBBBBBBBBBBA", DeviceName: "PC"},
		ChangedBy: &vpb.DeviceRef{DeviceId: "BBBBBBBBBBBBBBBBBBBBBA", DeviceName: "PC"}, ContentHash: seq(0xb0, 32)}
	cases := []struct {
		name    string
		m       *vpb.VaultNodeMeta
		node    string
		parent  string
		version uint64
		folder  bool
	}{
		{"folder", &vpb.VaultNodeMeta{Kind: vpb.VaultNodeMeta_FOLDER, Name: "Projects", CreatedMs: 1764201600000, ModifiedMs: 1764201600000,
			Source: "upload", AddedBy: &vpb.DeviceRef{DeviceId: "BBBBBBBBBBBBBBBBBBBBBA", DeviceName: "PC"}}, vParent, "", 1, true},
		{"file", file, vNode, vParent, 3, false},
		{"note", &vpb.VaultNodeMeta{Kind: vpb.VaultNodeMeta_NOTE, Name: "Meeting notes", Note: &vpb.NoteBody{Text: strings.Repeat("Notes line. ", 60)},
			Tags: []string{"meetings"}, CreatedMs: 1764201600000, ModifiedMs: 1764201600000, Source: "note"}, b64(seq(0x72, 16)), vParent, 2, false},
		{"link", &vpb.VaultNodeMeta{Kind: vpb.VaultNodeMeta_LINK, Name: "Veyra", Link: &vpb.LinkBody{Url: "https://example.org/veyra?x=1", Title: "Veyra", Description: "Browser"},
			CreatedMs: 1764201600000, ModifiedMs: 1764201600000, Source: "link"}, b64(seq(0x73, 16)), "", 1, false},
	}
	for i, c := range cases {
		body, _ := detMarshal.Marshal(c.m)
		if c.name == "note" && len(body) < 512 {
			t.Fatalf("note vector must be >= 512 bytes, is %d", len(body))
		}
		at := NodePlace{AccountID: vAccount, NodeID: c.node, ParentID: c.parent, Version: c.version, Folder: c.folder}
		nonce := seq(byte(0x48+i), 24)
		env, err := SealNodeMeta(kr, c.m, at, None, nonce)
		if err != nil {
			t.Fatal(err)
		}
		p := "node_meta_" + c.name
		v[p+"_proto"] = h(body)
		v[p+"_node_id"] = c.node
		v[p+"_parent_id"] = c.parent
		v[p+"_version"] = strconv.FormatUint(c.version, 10)
		v[p+"_folder"] = map[bool]string{true: "1", false: "0"}[c.folder]
		v[p+"_nonce"] = h(nonce)
		v[p+"_aad"] = h(NodeAAD(1, vAccount, c.node, c.parent, c.version, c.folder))
		v[p] = h(env)
		v[p+"_padded_size"] = strconv.Itoa(len(env) - EnvelopeHeader - 16)
	}

	// 4. Stash and prefs.
	v["_doc_stash_prefs"] = "stash_meta_text / stash_meta_file = u8(1) || u32(1) || nonce || AEAD(stash_key_g1, padded(u8(0) || *_proto), aad), aad = " +
		"\"veyra-vault/v1/stash\" || u8(1) || u32(gen) || lp(account_id) || lp(item_id) || u64(version); prefs = the same with prefs_key_g1 and aad = " +
		"\"veyra-vault/v1/prefs\" || u8(1) || u32(gen) || lp(account_id) || u64(version)."
	stashCases := []struct {
		name    string
		m       *vpb.StashItemMeta
		item    string
		version uint64
	}{
		{"text", &vpb.StashItemMeta{Kind: vpb.StashItemMeta_TEXT, Text: "remember the milk", CreatedMs: 1764201600000, Source: "type",
			AddedBy: &vpb.DeviceRef{DeviceId: "BBBBBBBBBBBBBBBBBBBBBA", DeviceName: "PC"}}, b64(seq(0x74, 16)), 1},
		{"file", &vpb.StashItemMeta{Kind: vpb.StashItemMeta_IMAGE, Name: "IMG_2041.jpg", Mime: "image/jpeg", Size: 65537, Content: contentRef(),
			CreatedMs: 1764201600000, Source: "drop", ContentHash: seq(0xb0, 32)}, b64(seq(0x75, 16)), 2},
	}
	for i, c := range stashCases {
		body, _ := detMarshal.Marshal(c.m)
		nonce := seq(byte(0x50+i), 24)
		env, err := SealStashMeta(kr, c.m, vAccount, c.item, c.version, None, nonce)
		if err != nil {
			t.Fatal(err)
		}
		p := "stash_meta_" + c.name
		v[p+"_proto"] = h(body)
		v[p+"_item_id"] = c.item
		v[p+"_version"] = strconv.FormatUint(c.version, 10)
		v[p+"_nonce"] = h(nonce)
		v[p+"_aad"] = h(StashAAD(1, vAccount, c.item, c.version))
		v[p] = h(env)
	}
	prefs := &vpb.VaultPrefs{Pins: []*vpb.Pin{{Kind: vpb.Pin_FOLDER, NodeId: vParent, PinnedMs: 1764201600000}, {Kind: vpb.Pin_TAG, Tag: "Work", PinnedMs: 1764201700000}},
		MoveToVaultFolder: vParent}
	pbody, _ := detMarshal.Marshal(prefs)
	penv, err := SealPrefs(kr, prefs, vAccount, 5, None, seq(0x58, 24))
	if err != nil {
		t.Fatal(err)
	}
	v["prefs_proto"], v["prefs_version"], v["prefs_nonce"] = h(pbody), "5", h(seq(0x58, 24))
	v["prefs_aad"] = h(PrefsAAD(1, vAccount, 5))
	v["prefs"] = h(penv)

	// 5. Chunks.
	cid := b64(seq(0x90, 16))
	fk := seq(0x33, 32)
	v["_doc_chunks"] = "For each plain_size S in chunk_sizes: plaintext byte i = i mod 251. chunk_S_n = chunk_count, _r = last chunk plaintext bytes, _p = its padded " +
		"size P, _cipher_size. Chunk i ciphertext = u8(1) || nonce_i || XChaCha20-Poly1305(chunk_file_key, plain_i (last: sodium_pad(r bytes, block P) = P bytes), aad_i), " +
		"nonce_i = 24 consecutive bytes starting at 0x40+i (vectors only), aad_i = \"veyra-vault/v1/chunk\" || u8(1) || lp(chunk_content_id) || u32(i) || u32(n) || u64(S). " +
		"_first / _last = the whole first / last chunk ciphertext when it is <= 65577 bytes, else only _first_sha256 / _last_sha256 (SHA-256 of the ciphertext) are given; " +
		"_sha256s = the concatenated SHA-256 of every chunk; _manifest = SHA-256(\"veyra-vault/v1/manifest\" || u32(n) || u64(cipher_size) || _sha256s); " +
		"_content_hash = BLAKE2b-256(plaintext), unkeyed. Content file name on disk: chunk_content_id_hex."
	v["chunk_content_id"] = cid
	v["chunk_content_id_hex"] = IDHex(cid)
	v["chunk_file_key"] = h(fk)
	var sizes []string
	for _, s := range chunkSizes {
		sizes = append(sizes, strconv.FormatUint(s, 10))
		plain := pattern(s)
		n := ChunkCount(s)
		p := "chunk_" + strconv.FormatUint(s, 10)
		v[p+"_n"] = strconv.FormatUint(uint64(n), 10)
		v[p+"_r"] = strconv.FormatUint(LastPlainSize(s), 10)
		v[p+"_p"] = strconv.FormatUint(LastPaddedSize(s), 10)
		v[p+"_cipher_size"] = strconv.FormatUint(CipherSize(s), 10)
		var shas []byte
		var total uint64
		for i := uint32(0); i < n; i++ {
			off := uint64(i) * ChunkSize
			pt := plain[off : off+ChunkPlainSize(s, i)]
			ct, err := SealChunk(fk, cid, i, s, pt, chunkNonce(i))
			if err != nil {
				t.Fatal(err)
			}
			total += uint64(len(ct))
			back, err := OpenChunk(fk, cid, i, s, ct)
			if err != nil || !bytes.Equal(back, pt) {
				t.Fatalf("chunk %d of %d: round trip failed: %v", i, s, err)
			}
			shas = append(shas, ChunkSHA256(ct)...)
			for _, which := range []string{"first", "last"} {
				if (which == "first" && i != 0) || (which == "last" && i != n-1) {
					continue
				}
				if len(ct) <= fullHexLimit {
					v[p+"_"+which] = h(ct)
				} else {
					v[p+"_"+which+"_sha256"] = h(ChunkSHA256(ct))
				}
			}
		}
		if total != CipherSize(s) {
			t.Fatalf("cipher size %d: %d != %d", s, total, CipherSize(s))
		}
		v[p+"_sha256s"] = h(shas)
		v[p+"_manifest"] = h(ManifestHash(n, total, shas))
		v[p+"_content_hash"] = h(ContentHash(plain))
	}
	v["chunk_sizes"] = strings.Join(sizes, ",")

	// 6. Name tags and fold.
	v["_doc_name_tags"] = "name_tag_<case> = b64u(BLAKE2b-128(key = tag_key, msg = \"veyra-vault/v1/name-tag\" || lp(parent_id) || lp(fold(name)))), " +
		"fold(name) = ASCII-lowercase(NFC(name)) (only A-Z change). Inputs: name_tag_<case>_name (hex of the UTF-8 bytes, NFD where noted) and _parent. " +
		"Equal tags: ascii_mixed = ascii_lower; nfd_e = nfc_e. Different: upper_a_umlaut vs lower_a_umlaut; root vs in_parent. fold_<case> = hex of fold(name)."
	tagKey := seq(0x55, 32)
	tagCases := []struct{ name, text, parent string }{
		{"ascii_lower", "report.pdf", vParent},
		{"ascii_mixed", "Report.PDF", vParent},
		{"nfc_e", "caf\u00e9.txt", vParent},
		{"nfd_e", "cafe\u0301.txt", vParent},
		{"upper_a_umlaut", "\u00c4.txt", vParent},
		{"lower_a_umlaut", "\u00e4.txt", vParent},
		{"root", "notes", ""},
		{"in_parent", "notes", vParent},
	}
	for _, c := range tagCases {
		v["name_tag_"+c.name+"_name"] = h([]byte(c.text))
		v["name_tag_"+c.name+"_parent"] = c.parent
		v["name_tag_"+c.name] = NameTag(tagKey, c.parent, c.text)
		v["fold_"+c.name] = h([]byte(Fold(c.text)))
	}

	// 7. Keep-both names.
	v["_doc_keep_both"] = "keep_both_<i>_in -> keep_both_<i>_out for n = 2: stem (2).ext, the extension being the part after the last '.' when it is 1-10 characters " +
		"and the name does not start with that dot. conflict_name_out = conflict copy name of conflict_name_in from device conflict_device at local time 2026-11-27 14:05."
	for i, c := range [][2]string{{"a.txt", "a (2).txt"}, {".bashrc", ".bashrc (2)"}, {"archive.tar.gz", "archive.tar (2).gz"}, {"noext", "noext (2)"},
		{"photo.verylongextension", "photo.verylongextension (2)"}} {
		got := KeepBothName(c[0], 2)
		if got != c[1] {
			t.Fatalf("keep both %q: %q, want %q", c[0], got, c[1])
		}
		v["keep_both_"+strconv.Itoa(i)+"_in"] = c[0]
		v["keep_both_"+strconv.Itoa(i)+"_out"] = got
	}
	v["conflict_name_in"], v["conflict_device"] = "Budget.xlsx", "Mac"
	v["conflict_name_out"] = ConflictName("Budget.xlsx", "Mac", time.Date(2026, 11, 27, 14, 5, 0, 0, time.UTC))
	return v
}

func TestVectors(t *testing.T) {
	got := vectors(t)
	path := filepath.Join("testdata", "vectors.json")
	if *update {
		var buf bytes.Buffer
		enc := json.NewEncoder(&buf)
		enc.SetEscapeHTML(false)
		enc.SetIndent("", "  ")
		if err := enc.Encode(got); err != nil {
			t.Fatal(err)
		}
		if err := os.MkdirAll("testdata", 0o755); err != nil {
			t.Fatal(err)
		}
		if err := os.WriteFile(path, buf.Bytes(), 0o644); err != nil {
			t.Fatal(err)
		}
		return
	}
	raw, err := os.ReadFile(path)
	if err != nil {
		t.Fatal(err)
	}
	var want map[string]string
	if err := json.Unmarshal(raw, &want); err != nil {
		t.Fatal(err)
	}
	for k, w := range want {
		if got[k] != w {
			t.Errorf("%s:\n got  %.200s\n want %.200s", k, got[k], w)
		}
	}
	for k := range got {
		if _, ok := want[k]; !ok {
			t.Errorf("vector %s missing from %s (run with -update)", k, path)
		}
	}
}

// TestVectorNegatives checks the failure cases the vectors document.
func TestVectorNegatives(t *testing.T) {
	kr := testKeyring()
	ark1, ark2 := seq(0x00, 32), seq(0x80, 32)
	e1, _ := SealKeyring(kr, ark1, 1, vAccount, 1, seq(0x40, 24))
	if _, err := OpenKeyring(e1, ark1, vAccount, 1); err != nil {
		t.Fatal(err)
	}
	for _, bad := range []func() error{
		func() error { _, err := OpenKeyring(e1, ark1, "DCCCCCCCCCCCCCCCCCCCCA", 1); return err },
		func() error { _, err := OpenKeyring(e1, ark1, vAccount, 2); return err },
		func() error { _, err := OpenKeyring(e1, ark2, vAccount, 1); return err },
		func() error {
			c := bytes.Clone(e1)
			c[4] = 2 // epoch 2 in the header: AAD mismatch
			_, err := OpenKeyring(c, ark1, vAccount, 1)
			return err
		},
	} {
		if bad() == nil {
			t.Fatal("keyring opened with a wrong AAD or key")
		}
	}
	// Round trip with reseal under a new epoch (rotation).
	AddGeneration(kr, 2, 1)
	e2, _ := SealKeyring(kr, ark2, 2, vAccount, 2, nil)
	back, err := OpenKeyring(e2, ark2, vAccount, 2)
	if err != nil || back.CurrentGen != 2 || GenKey(back, 1) == nil {
		t.Fatalf("rotation round trip: %v", err)
	}
	// Folder flag flip.
	at := NodePlace{AccountID: vAccount, NodeID: vParent, ParentID: "", Version: 1, Folder: true}
	env, _ := SealNodeMeta(kr, &vpb.VaultNodeMeta{Kind: vpb.VaultNodeMeta_FOLDER, Name: "x"}, at, None, nil)
	if _, err := OpenNodeMeta(kr, env, at); err != nil {
		t.Fatal(err)
	}
	at.Folder = false
	if _, err := OpenNodeMeta(kr, env, at); err == nil {
		t.Fatal("folder flip opened")
	}
	// Kind/folder contradiction with a correct AAD: a FILE sealed as folder.
	at.Folder = true
	env, _ = SealNodeMeta(kr, &vpb.VaultNodeMeta{Kind: vpb.VaultNodeMeta_FILE, Name: "x"}, at, None, nil)
	if _, err := OpenNodeMeta(kr, env, at); !errors.Is(err, ErrIntegrity) {
		t.Fatalf("kind contradiction: %v", err)
	}
	// Moved node: wrong parent in the AAD.
	at = NodePlace{AccountID: vAccount, NodeID: vNode, ParentID: vParent, Version: 3}
	env, _ = SealNodeMeta(kr, &vpb.VaultNodeMeta{Kind: vpb.VaultNodeMeta_NOTE, Name: "n"}, at, Auto, nil)
	at.ParentID = ""
	if _, err := OpenNodeMeta(kr, env, at); err == nil {
		t.Fatal("moved node opened")
	}
}

func TestChunkTamper(t *testing.T) {
	fk := seq(0x33, 32)
	cid := b64(seq(0x90, 16))
	s := uint64(2*ChunkSize + 5)
	plain := pattern(s)
	c0, _ := SealChunk(fk, cid, 0, s, plain[:ChunkSize], nil)
	c2, _ := SealChunk(fk, cid, 2, s, plain[2*ChunkSize:], nil)
	if _, err := OpenChunk(fk, cid, 1, s, c0); err == nil {
		t.Fatal("chunk 0 opened as chunk 1")
	}
	if _, err := OpenChunk(fk, cid, 2, s+1, c2); err == nil {
		t.Fatal("last chunk opened with another plain size")
	}
	if _, err := OpenChunk(fk, b64(seq(0x91, 16)), 0, s, c0); err == nil {
		t.Fatal("chunk opened under another content id")
	}
	c0[100] ^= 1
	if _, err := OpenChunk(fk, cid, 0, s, c0); err == nil {
		t.Fatal("tampered chunk opened")
	}
	for _, sz := range chunkSizes {
		if !PlausibleGeometry(CipherSize(sz), ChunkCount(sz)) {
			t.Fatalf("geometry of %d not plausible", sz)
		}
	}
	if PlausibleGeometry(296, 1) || PlausibleGeometry(MaxChunkCipher+1, 1) || PlausibleGeometry(ChunkStride, 2) {
		t.Fatal("implausible geometry accepted")
	}
}

func TestEnvelopeLimitsAndZstd(t *testing.T) {
	kr := testKeyring()
	at := NodePlace{AccountID: vAccount, NodeID: vNode, ParentID: vParent, Version: 1}
	big := &vpb.VaultNodeMeta{Kind: vpb.VaultNodeMeta_NOTE, Name: "n", Note: &vpb.NoteBody{Text: strings.Repeat("a", 40000)}}
	env, err := SealNodeMeta(kr, big, at, Auto, nil)
	if err != nil {
		t.Fatal(err)
	}
	if len(env) > 4096 {
		t.Fatalf("zstd not applied: %d", len(env))
	}
	m, err := OpenNodeMeta(kr, env, at)
	if err != nil || len(m.Note.Text) != 40000 {
		t.Fatalf("zstd round trip: %v", err)
	}
	if _, err := SealNodeMeta(kr, big, at, None, nil); err != nil {
		t.Fatal(err) // 40 KB fits uncompressed
	}
	huge := &vpb.VaultNodeMeta{Kind: vpb.VaultNodeMeta_NOTE, Name: "n", Note: &vpb.NoteBody{Text: base64.StdEncoding.EncodeToString(Random(70000))}}
	if _, err := SealNodeMeta(kr, huge, at, Auto, nil); !errors.Is(err, ErrTooLarge) {
		t.Fatalf("70 KB meta: %v", err)
	}
	// The largest inline texts of the spec fit without compression (padded plaintext <= 64 KiB).
	text := base64.StdEncoding.EncodeToString(Random(60 * 1024 * 3 / 4))
	env, err = SealStashMeta(kr, &vpb.StashItemMeta{Kind: vpb.StashItemMeta_TEXT, Text: text, CreatedMs: 1}, vAccount, vNode, 1, None, nil)
	if err != nil || len(env) > MaxMetaBytes {
		t.Fatalf("60 KiB stash text: %v (%d bytes)", err, len(env))
	}
	if sm, err := OpenStashMeta(kr, env, vAccount, vNode, 1); err != nil || sm.Text != text {
		t.Fatalf("60 KiB stash text round trip: %v", err)
	}
}

func TestNames(t *testing.T) {
	for _, ok := range []string{"a", "Report.pdf", ".bashrc", "con2.txt", "x y"} {
		if err := ValidName(ok); err != nil {
			t.Errorf("%q: %v", ok, err)
		}
	}
	for _, bad := range []string{"", ".", "..", "a/b", "a:b", " a", "a ", "a.", "CON", "con.txt", "LPT9.tar.gz", "a\x01", strings.Repeat("x", 256)} {
		if ValidName(bad) == nil {
			t.Errorf("%q accepted", bad)
		}
	}
	if NameTag(seq(1, 32), "", "Report.PDF") != NameTag(seq(1, 32), "", "report.pdf") {
		t.Fatal("fold")
	}
	if IDHex(b64(seq(0, 16))) != "000102030405060708090a0b0c0d0e0f" || ValidID("CCCCCCCCCCCCCCCCCCCCCC") {
		t.Fatal("ids")
	}
}
