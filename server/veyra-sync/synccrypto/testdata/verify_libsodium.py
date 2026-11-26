#!/usr/bin/env python3
"""Cross-checks vectors.json (made by the Go reference, synccrypto) against libsodium itself via PyNaCl's
low-level bindings, so the C++ client (libsodium) is known to agree before it is written.

    python3 verify_libsodium.py vectors.json        # needs PyNaCl (libsodium) only

Run 2026-11-26 in a throwaway Alpine 3.20 container (py3-pynacl 1.5.0 with its libsodium): all 34 checks
passed; with the round-11 account, vault and per-profile vectors (same container type): all 78 checks
passed.
"""
import hashlib
import hmac
import json
import sys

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


def kdf(ikm, info):  # HKDF-SHA256, empty salt, 32 bytes (RFC 5869)
    prk = hmac.new(b"\0" * 32, ikm, hashlib.sha256).digest()
    return hmac.new(prk, info.encode() + b"\x01", hashlib.sha256).digest()


def gh(msg, size, key=b""):  # crypto_generichash (BLAKE2b)
    return b.crypto_generichash_blake2b_salt_personal(msg, digest_size=size, key=key)


def lp(x):
    return len(x).to_bytes(4, "big") + x


ark = h(v["ark"])
enc = kdf(ark, "veyra-sync/v1/collection/bookmarks/epoch/1/enc")
idk = kdf(ark, "veyra-sync/v1/collection/bookmarks/epoch/1/id")
check("enc key", enc, h(v["bookmarks_epoch1_enc_key"]))
check("id key", idk, h(v["bookmarks_epoch1_id_key"]))
import base64
rid = base64.urlsafe_b64encode(gh(v["record_id_natural"].encode(), 16, idk)).rstrip(b"=").decode()
check("record id", rid, v["record_id"])
check("key check", gh(b"veyra-sync/v1/key-check", 32, kdf(ark, "veyra-sync/v1/key-check"))[:16], h(v["key_check"]))

# Record envelope: sodium_pad to 64, XChaCha20-Poly1305 with the AAD.
inner = b"\x00" + h(v["record_body"])
padded = b.sodium_pad(inner, 64)
check("padded size", len(padded), int(v["record_padded_size"]))
aad = b"veyra-sync/v1/record" + b"\x01" + (1).to_bytes(4, "big") + lp(b"bookmarks") + lp(rid.encode()) + int(v["record_version"]).to_bytes(8, "big")
check("aad", aad, h(v["record_aad"]))
nonce = h(v["record_nonce"])
ct = b.crypto_aead_xchacha20poly1305_ietf_encrypt(padded, aad, nonce, enc)
check("envelope", b"\x01" + (1).to_bytes(4, "big") + nonce + ct, h(v["record_envelope"]))
check("unpad", b.sodium_unpad(b.crypto_aead_xchacha20poly1305_ietf_decrypt(ct, aad, nonce, enc), 64), inner)

# Device keys, certificate, auth signature.
pk, sk = b.crypto_sign_seed_keypair(h(v["device_sign_seed"]))
check("sign pub", pk, h(v["device_sign_pub"]))
check("box pub", b.crypto_scalarmult_base(h(v["device_box_priv"])), h(v["device_box_pub"]))
boxpub = h(v["device_box_pub"])
check("device cert", gh(b"veyra-sync/v1/device-cert" + lp(pk) + lp(boxpub), 32, kdf(ark, "veyra-sync/v1/device-cert")), h(v["device_cert"]))
msg = b"veyra-sync/v1/auth" + lp(v["server_id"].encode()) + lp(v["device_id"].encode()) + lp(h(v["auth_challenge"]))
check("auth message", msg, h(v["auth_message"]))
check("auth signature", b.crypto_sign(msg, sk)[:64], h(v["auth_signature"]))

# Recovery: Argon2id via crypto_pwhash, wrap, enroll signature.
raw = h(v["recovery_raw"])
alphabet = "0123456789ABCDEFGHJKMNPQRSTVWXYZ"
n = int.from_bytes(raw, "big")
key = "".join(alphabet[(n >> (5 * (31 - i))) & 31] for i in range(32))
check("recovery key text", "-".join(key[i:i + 4] for i in range(0, 32, 4)), v["recovery_key"])
m = b.crypto_pwhash_alg(32, key.encode(), h(v["recovery_salt"]), int(v["recovery_opslimit"]), int(v["recovery_memlimit"]), b.crypto_pwhash_ALG_ARGON2ID13)
check("recovery master", m, h(v["recovery_master"]))
wk = kdf(m, "veyra-sync/v1/recovery/wrap")
check("recovery wrap key", wk, h(v["recovery_wrap_key"]))
apk, ask = b.crypto_sign_seed_keypair(kdf(m, "veyra-sync/v1/recovery/auth"))
check("recovery auth pub", apk, h(v["recovery_auth_pub"]))
wn = h(v["recovery_wrapped_ark"])[:24]
wrapped = wn + b.crypto_aead_xchacha20poly1305_ietf_encrypt(ark, b"veyra-sync/v1/recovery-wrap" + (1).to_bytes(4, "big"), wn, wk)
check("wrapped ark", wrapped, h(v["recovery_wrapped_ark"]))
rmsg = (b"veyra-sync/v1/recovery-enroll" + lp(v["server_id"].encode()) + lp(v["account_id"].encode()) + lp(h(v["auth_challenge"]))
        + lp(pk) + lp(boxpub))
check("recovery enroll message", rmsg, h(v["recovery_enroll_message"]))
check("recovery enroll signature", b.crypto_sign(rmsg, ask)[:64], h(v["recovery_enroll_signature"]))

# Pairing: commit, SAS, crypto_box_easy; crypto_box_seal_open.
ipub = b.crypto_scalarmult_base(h(v["pairing_initiator_priv"]))
check("initiator pub", ipub, h(v["pairing_initiator_pub"]))
en, nn = h(v["pairing_initiator_nonce"]), h(v["pairing_joiner_nonce"])
check("commit", gh(b"veyra-sync/v1/pairing/commit" + lp(boxpub) + lp(pk) + lp(nn), 32), h(v["pairing_commit"]))
s = gh(b"veyra-sync/v1/pairing/sas" + lp(v["server_id"].encode()) + lp(v["pairing_id"].encode()) + lp(ipub) + lp(boxpub) + lp(pk) + lp(en) + lp(nn), 32)
check("sas", "%06d" % (int.from_bytes(s[:8], "big") % 1000000), v["pairing_sas"])
bn = h(v["pairing_box_nonce"])
check("pairing sealed", bn + b.crypto_box(h(v["pairing_payload"]), bn, boxpub, h(v["pairing_initiator_priv"])), h(v["pairing_sealed"]))
check("sealed to device", b.crypto_box_seal_open(h(v["sealed_to_device"]), boxpub, h(v["device_box_priv"])), bytes(range(32)))

def bucket(n):  # SYNC_PROTOCOL §3.2
    if n + 1 <= 65536:
        size = 64
        while size < n + 1:
            size *= 2
        return size
    return (n + 1 + 65535) // 65536 * 65536


for k, want in v.items():
    if k.startswith("bucket_"):
        n = int(k[7:])
        check(k, len(b.sodium_pad(b"\0" * n, bucket(n))), int(want))

# ---- Round 11: accounts with username and password, vault key, per-profile collections ----
import re
import unicodedata

check("username", v["username_input"].encode("ascii").lower().decode(), v["username"])
urx = re.compile(r"^[a-z0-9][a-z0-9._-]{2,31}$")
check("username format", bool(urx.match(v["username"])), True)
for k in ("username_invalid_1", "username_invalid_2", "username_invalid_3", "username_invalid_4"):
    lowered = "".join(c.lower() if "A" <= c <= "Z" else c for c in v[k])
    check(k, bool(urx.match(lowered)), False)

pw = h(v["login_password_utf8"]).decode("utf-8")
check("password nfc", unicodedata.normalize("NFC", pw).encode("utf-8"), h(v["login_password_nfc_utf8"]))


def login(pw_utf8, salt):
    lm = b.crypto_pwhash_alg(32, unicodedata.normalize("NFC", pw_utf8.decode("utf-8")).encode("utf-8"), salt,
                             int(v["login_opslimit"]), int(v["login_memlimit"]), b.crypto_pwhash_ALG_ARGON2ID13)
    lpk, lsk = b.crypto_sign_seed_keypair(kdf(lm, "veyra-sync/v1/login/auth"))
    return lm, kdf(lm, "veyra-sync/v1/login/wrap"), kdf(lm, "veyra-sync/v1/login/auth"), lpk, lsk


lm, lwk, lseed, lpk, lsk = login(h(v["login_password_utf8"]), h(v["login_salt"]))
check("login master", lm, h(v["login_master"]))
check("login wrap key", lwk, h(v["login_wrap_key"]))
check("login auth seed", lseed, h(v["login_auth_seed"]))
check("login auth pub", lpk, h(v["login_auth_pub"]))
laad = b"veyra-sync/v1/login-wrap" + (1).to_bytes(4, "big")
check("login wrap aad", laad, h(v["login_wrap_aad"]))
lwn = h(v["login_wrap_nonce"])
check("login wrapped ark", lwn + b.crypto_aead_xchacha20poly1305_ietf_encrypt(ark, laad, lwn, lwk), h(v["login_wrapped_ark"]))

user = v["username"].encode()
ch = h(v["auth_challenge"])
lemsg = b"veyra-sync/v1/login-enroll" + lp(v["server_id"].encode()) + lp(user) + lp(ch) + lp(pk) + lp(boxpub)
check("login enroll message", lemsg, h(v["login_enroll_message"]))
check("login enroll signature", b.crypto_sign(lemsg, lsk)[:64], h(v["login_enroll_signature"]))
remsg = b"veyra-sync/v1/recovery-enroll-username" + lp(v["server_id"].encode()) + lp(user) + lp(ch) + lp(pk) + lp(boxpub)
check("recovery enroll username message", remsg, h(v["recovery_enroll_username_message"]))
check("recovery enroll username signature", b.crypto_sign(remsg, ask)[:64], h(v["recovery_enroll_username_signature"]))

lm2, lwk2, _, lpk2, _ = login(h(v["login2_password_utf8"]), h(v["login2_salt"]))
check("login2 master", lm2, h(v["login2_master"]))
check("login2 wrap key", lwk2, h(v["login2_wrap_key"]))
check("login2 auth pub", lpk2, h(v["login2_auth_pub"]))
lwn2 = h(v["login2_wrap_nonce"])
check("login2 wrapped ark", lwn2 + b.crypto_aead_xchacha20poly1305_ietf_encrypt(ark, laad, lwn2, lwk2), h(v["login2_wrapped_ark"]))
acc = v["account_id"].encode()
sid_b = v["server_id"].encode()
lcmsg = b"veyra-sync/v1/login-change" + lp(sid_b) + lp(acc) + lp(lpk2)
check("login change message", lcmsg, h(v["login_change_message"]))
check("login change signature", b.crypto_sign(lcmsg, lsk)[:64], h(v["login_change_signature"]))
lrmsg = b"veyra-sync/v1/login-reset" + lp(sid_b) + lp(acc) + lp(lpk2)
check("login reset message", lrmsg, h(v["login_reset_message"]))
check("login reset signature", b.crypto_sign(lrmsg, ask)[:64], h(v["login_reset_signature"]))
admsg = b"veyra-sync/v1/account-delete" + lp(sid_b) + lp(acc)
check("account delete message", admsg, h(v["account_delete_message"]))
check("account delete signature", b.crypto_sign(admsg, lsk)[:64], h(v["account_delete_signature"]))
check("account delete recovery signature", b.crypto_sign(admsg, ask)[:64], h(v["account_delete_recovery_signature"]))

vault = h(v["vault_key"])
vwk = kdf(ark, "veyra-sync/v1/vault-wrap")
check("vault wrap key", vwk, h(v["vault_wrap_key"]))
vn = h(v["vault_wrap_nonce"])
check("vault wrapped", vn + b.crypto_aead_xchacha20poly1305_ietf_encrypt(vault, b"veyra-sync/v1/vault-wrap" + (1).to_bytes(4, "big"), vn, vwk),
      h(v["vault_wrapped"]))


def ckeys(root, coll):
    return (kdf(root, "veyra-sync/v1/collection/%s/epoch/1/enc" % coll), kdf(root, "veyra-sync/v1/collection/%s/epoch/1/id" % coll))


def rid_of(idk, natural):
    return base64.urlsafe_b64encode(gh(natural.encode(), 16, idk)).rstrip(b"=").decode()


sid = v["profile_sync_id"]
be, bi = ckeys(ark, "bookmarks_" + sid)
check("profile bookmarks collection", v["profile_bookmarks_collection"], "bookmarks_" + sid)
check("profile bookmarks enc", be, h(v["profile_bookmarks_enc_key"]))
check("profile bookmarks id", bi, h(v["profile_bookmarks_id_key"]))
check("profile bookmarks record id", rid_of(bi, "00000000-0000-4000-8000-000000000001"), v["profile_bookmarks_record_id"])
check("profile history_deletes id", ckeys(ark, "history_deletes_" + sid)[1], h(v["profile_history_deletes_id_key"]))
pe_, pi_ = ckeys(vault, "passwords_" + sid)
check("profile passwords enc", pe_, h(v["profile_passwords_enc_key"]))
check("profile passwords id", pi_, h(v["profile_passwords_id_key"]))
check("profile passwords record id", rid_of(pi_, v["password_entry_id"]), v["profile_passwords_record_id"])
pre, pri = ckeys(ark, "profiles")
check("profiles enc", pre, h(v["profiles_enc_key"]))
check("profiles id", pri, h(v["profiles_id_key"]))
check("profiles record id", rid_of(pri, sid), v["profiles_record_id"])


def envelope(enc, coll, rid, version, body, nonce):
    inner = b"\x00" + body
    padded = b.sodium_pad(inner, bucket(len(inner)))
    aad = b"veyra-sync/v1/record" + b"\x01" + (1).to_bytes(4, "big") + lp(coll.encode()) + lp(rid.encode()) + version.to_bytes(8, "big")
    return b"\x01" + (1).to_bytes(4, "big") + nonce + b.crypto_aead_xchacha20poly1305_ietf_encrypt(padded, aad, nonce, enc)


check("profile record envelope", envelope(pre, "profiles", v["profiles_record_id"], 1, h(v["profile_record_body"]), h(v["profile_record_nonce"])),
      h(v["profile_record_envelope"]))
check("password record envelope", envelope(pe_, "passwords_" + sid, v["profile_passwords_record_id"], 1, h(v["password_record_body"]),
                                           h(v["password_record_nonce"])), h(v["password_record_envelope"]))
# The profile body carries field 17 (SyncProfile) of PlainRecord: tag (17 << 3 | 2) = 0x8a 0x01.
check("profile body has field 17", b"\x8a\x01" in h(v["profile_record_body"]), True)

print("libsodium: all %d checks passed" % ok)
