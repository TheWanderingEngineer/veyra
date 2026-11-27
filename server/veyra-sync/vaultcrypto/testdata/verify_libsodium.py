#!/usr/bin/env python3
"""Cross-checks the Veyra Vault vectors.json (made by the Go reference, vaultcrypto) against libsodium itself
via PyNaCl's low-level bindings, so the C++ client (libsodium) is known to agree (docs/VAULT_SPEC.md §4.9).

    python3 verify_libsodium.py vectors.json        # needs PyNaCl (libsodium) only

Everything is recomputed from the inputs in the file: HKDF-SHA256 (hashlib/hmac), XChaCha20-Poly1305-IETF
and sodium_pad/unpad (libsodium), BLAKE2b (libsodium crypto_generichash), SHA-256, NFC (unicodedata),
the chunk geometry and the "keep both" names (re-implemented here from the spec text).
"""
import base64
import hashlib
import hmac
import json
import sys
import unicodedata

from nacl import bindings as b

v = json.load(open(sys.argv[1]))
h = bytes.fromhex
ok = 0


def check(name, got, want):
    global ok
    if got != want:
        print("FAIL", name, got.hex() if isinstance(got, bytes) else got, want.hex() if isinstance(want, bytes) else want)
        sys.exit(1)
    ok += 1


def must_fail(name, fn):
    global ok
    try:
        fn()
    except Exception:
        ok += 1
        return
    print("FAIL (opened)", name)
    sys.exit(1)


def kdf(ikm, info):  # HKDF-SHA256, empty salt, 32 bytes
    prk = hmac.new(b"\0" * 32, ikm, hashlib.sha256).digest()
    return hmac.new(prk, info.encode() + b"\x01", hashlib.sha256).digest()


def gh(msg, size, key=b""):
    return b.crypto_generichash_blake2b_salt_personal(msg, digest_size=size, key=key)


def lp(x):
    if isinstance(x, str):
        x = x.encode()
    return len(x).to_bytes(4, "big") + x


def u32(n):
    return n.to_bytes(4, "big")


def u64(n):
    return n.to_bytes(8, "big")


def bucket(n):  # SYNC_PROTOCOL §3.2
    if n + 1 <= 65536:
        size = 64
        while size < n + 1:
            size *= 2
        return size
    return (n + 1 + 65535) // 65536 * 65536


def aead(pt, aad, nonce, key):
    return b.crypto_aead_xchacha20poly1305_ietf_encrypt(pt, aad, nonce, key)


def unaead(ct, aad, nonce, key):
    return b.crypto_aead_xchacha20poly1305_ietf_decrypt(ct, aad, nonce, key)


acc = v["account_id"]

# 1. KDF.
ark1, ark2, vk1 = h(v["ark_e1"]), h(v["ark_e2"]), h(v["vk_g1"])
check("keyring wrap e1", kdf(ark1, "veyra-vault/v1/keyring"), h(v["keyring_wrap_key_e1"]))
check("keyring wrap e2", kdf(ark2, "veyra-vault/v1/keyring"), h(v["keyring_wrap_key_e2"]))
mk, sk, pk = kdf(vk1, "veyra-vault/v1/meta"), kdf(vk1, "veyra-vault/v1/stash"), kdf(vk1, "veyra-vault/v1/prefs")
check("meta key", mk, h(v["meta_key_g1"]))
check("stash key", sk, h(v["stash_key_g1"]))
check("prefs key", pk, h(v["prefs_key_g1"]))

# 2. Keyring envelopes (raw protobuf plaintext).
nonce = h(v["keyring_nonce"])
for epoch, ark, version, proto, name in ((1, ark1, 1, "keyring_g1_proto", "keyring_e1_v1"), (2, ark2, 7, "keyring_g2_proto", "keyring_e2_v7")):
    aad = b"veyra-vault/v1/keyring" + b"\x01" + u32(epoch) + lp(acc) + u64(version)
    check(name + " aad", aad, h(v[name + "_aad"]))
    env = b"\x01" + u32(epoch) + nonce + aead(h(v[proto]), aad, nonce, kdf(ark, "veyra-vault/v1/keyring"))
    check(name, env, h(v[name]))
    check(name + " open", unaead(env[29:], aad, env[5:29], kdf(ark, "veyra-vault/v1/keyring")), h(v[proto]))
e1 = h(v["keyring_e1_v1"])
wk1 = kdf(ark1, "veyra-vault/v1/keyring")
must_fail("keyring wrong account", lambda: unaead(e1[29:], b"veyra-vault/v1/keyring\x01" + u32(1) + lp(v["keyring_wrong_account_id"]) + u64(1), e1[5:29], wk1))
must_fail("keyring wrong version", lambda: unaead(e1[29:], b"veyra-vault/v1/keyring\x01" + u32(1) + lp(acc) + u64(2), e1[5:29], wk1))
must_fail("keyring wrong ark", lambda: unaead(e1[29:], b"veyra-vault/v1/keyring\x01" + u32(1) + lp(acc) + u64(1), e1[5:29], kdf(ark2, "veyra-vault/v1/keyring")))
must_fail("keyring wrong epoch", lambda: unaead(e1[29:], b"veyra-vault/v1/keyring\x01" + u32(2) + lp(acc) + u64(1), e1[5:29], wk1))


# 3. Node metas.
def seal_meta(key, gen, body, aad, nonce):
    inner = b"\x00" + body
    padded = b.sodium_pad(inner, bucket(len(inner)))
    return b"\x01" + u32(gen) + nonce + aead(padded, aad, nonce, key)


for case in ("folder", "file", "note", "link"):
    p = "node_meta_" + case
    folder = int(v[p + "_folder"])
    aad = (b"veyra-vault/v1/node" + b"\x01" + u32(1) + lp(acc) + lp(v[p + "_node_id"]) + lp(v[p + "_parent_id"]) + u64(int(v[p + "_version"]))
           + bytes([folder]))
    check(p + " aad", aad, h(v[p + "_aad"]))
    body = h(v[p + "_proto"])
    env = seal_meta(mk, 1, body, aad, h(v[p + "_nonce"]))
    check(p, env, h(v[p]))
    check(p + " padded size", len(env) - 29 - 16, int(v[p + "_padded_size"]))
    padded = unaead(env[29:], aad, env[5:29], mk)
    check(p + " unpad", b.sodium_unpad(padded, len(padded)), b"\x00" + body)
    flipped = aad[:-1] + bytes([1 - folder])
    must_fail(p + " folder flipped", lambda: unaead(env[29:], flipped, env[5:29], mk))
    if case == "note":
        check("note body >= 512", len(body) >= 512, True)

# 4. Stash and prefs.
for case in ("text", "file"):
    p = "stash_meta_" + case
    aad = b"veyra-vault/v1/stash" + b"\x01" + u32(1) + lp(acc) + lp(v[p + "_item_id"]) + u64(int(v[p + "_version"]))
    check(p + " aad", aad, h(v[p + "_aad"]))
    check(p, seal_meta(sk, 1, h(v[p + "_proto"]), aad, h(v[p + "_nonce"])), h(v[p]))
aad = b"veyra-vault/v1/prefs" + b"\x01" + u32(1) + lp(acc) + u64(int(v["prefs_version"]))
check("prefs aad", aad, h(v["prefs_aad"]))
check("prefs", seal_meta(pk, 1, h(v["prefs_proto"]), aad, h(v["prefs_nonce"])), h(v["prefs"]))

# 5. Chunks.
CS = 4194304
STRIDE = CS + 41
cid = v["chunk_content_id"]
check("content id hex", base64.urlsafe_b64decode(cid + "==").hex(), v["chunk_content_id_hex"])
fk = h(v["chunk_file_key"])
pattern_cache = bytes(i % 251 for i in range(251))


def pattern(n):
    reps = n // 251 + 1
    return (pattern_cache * reps)[:n]


def padded_size(r):
    L = r + 1
    if L <= 65536:
        p = 256
        while p < L:
            p *= 2
        return p
    return (L + 65535) // 65536 * 65536


for s in [int(x) for x in v["chunk_sizes"].split(",")]:
    p = "chunk_%d" % s
    n = max(1, (s + CS - 1) // CS)
    r = s - (n - 1) * CS
    P = padded_size(r)
    check(p + " n", n, int(v[p + "_n"]))
    check(p + " r", r, int(v[p + "_r"]))
    check(p + " P", P, int(v[p + "_p"]))
    check(p + " cipher size", (n - 1) * STRIDE + P + 41, int(v[p + "_cipher_size"]))
    plain = pattern(s)
    shas = b""
    for i in range(n):
        pt = plain[i * CS:(i + 1) * CS] if i < n - 1 else plain[(n - 1) * CS:]
        if i == n - 1:
            pt = b.sodium_pad(pt, P)
            check(p + " padded len", len(pt), P)
        nonce = bytes((0x40 + i + k) & 0xff for k in range(24))
        aad = b"veyra-vault/v1/chunk" + b"\x01" + lp(cid) + u32(i) + u32(n) + u64(s)
        ct = b"\x01" + nonce + aead(pt, aad, nonce, fk)
        sha = hashlib.sha256(ct).digest()
        shas += sha
        for which, idx in (("first", 0), ("last", n - 1)):
            if i != idx:
                continue
            if p + "_" + which in v:
                check(p + " " + which, ct, h(v[p + "_" + which]))
            else:
                check(p + " " + which + " sha", sha, h(v[p + "_" + which + "_sha256"]))
        if i == n - 1:
            back = unaead(ct[25:], aad, ct[1:25], fk)
            check(p + " unpad last", b.sodium_unpad(back, P), plain[(n - 1) * CS:])
    check(p + " sha256s", shas, h(v[p + "_sha256s"]))
    manifest = hashlib.sha256(b"veyra-vault/v1/manifest" + u32(n) + u64((n - 1) * STRIDE + P + 41) + shas).digest()
    check(p + " manifest", manifest, h(v[p + "_manifest"]))
    check(p + " content hash", gh(plain, 32), h(v[p + "_content_hash"]))


# 6. Name tags.
def fold(name):
    n = unicodedata.normalize("NFC", name)
    return "".join(chr(ord(c) + 32) if "A" <= c <= "Z" else c for c in n)


tag_key = h(v["tag_key"])
cases = sorted({k[len("name_tag_"):-len("_name")] for k in v if k.startswith("name_tag_") and k.endswith("_name")})
for c in cases:
    name = h(v["name_tag_" + c + "_name"]).decode("utf-8")
    parent = v["name_tag_" + c + "_parent"]
    check("fold " + c, fold(name).encode().hex(), v["fold_" + c])
    tag = base64.urlsafe_b64encode(gh(b"veyra-vault/v1/name-tag" + lp(parent) + lp(fold(name).encode()), 16, tag_key)).rstrip(b"=").decode()
    check("name tag " + c, tag, v["name_tag_" + c])
check("tag mixed == lower", v["name_tag_ascii_mixed"], v["name_tag_ascii_lower"])
check("tag nfd == nfc", v["name_tag_nfd_e"], v["name_tag_nfc_e"])
check("tag A-umlaut != a-umlaut", v["name_tag_upper_a_umlaut"] != v["name_tag_lower_a_umlaut"], True)
check("tag root != parent", v["name_tag_root"] != v["name_tag_in_parent"], True)


# 7. Keep-both names.
def split_ext(name):
    i = name.rfind(".")
    if i <= 0:
        return name, ""
    e = name[i + 1:]
    if not 1 <= len(e) <= 10:
        return name, ""
    return name[:i], e


def keep_both(name, n):
    stem, ext = split_ext(name)
    return stem + " (%d)" % n + ("." + ext if ext else "")


i = 0
while "keep_both_%d_in" % i in v:
    check("keep both %d" % i, keep_both(v["keep_both_%d_in" % i], 2), v["keep_both_%d_out" % i])
    i += 1
stem, ext = split_ext(v["conflict_name_in"])
check("conflict name", stem + " (conflict from " + v["conflict_device"][:40] + " 2026-11-27 14-05)" + ("." + ext if ext else ""), v["conflict_name_out"])

print("all %d checks passed" % ok)
