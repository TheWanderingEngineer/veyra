#include "app/features/certdata/core/crx3.h"

#include <algorithm>
#include <optional>
#include <vector>

#include "app/services/update/sha256.h"

namespace veyra::certdata {
namespace {

constexpr size_t kMaxHeaderSize = 1 << 20;
constexpr char kSignatureContext[] = "CRX3 SignedData";  // + its NUL byte.

uint32_t ReadLe32(std::string_view s, size_t at) {
  const auto* p = reinterpret_cast<const uint8_t*>(s.data() + at);
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
         (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

bool ReadVarint(std::string_view* in, uint64_t* out) {
  uint64_t v = 0;
  for (int shift = 0; shift < 64; shift += 7) {
    if (in->empty()) return false;
    const auto b = static_cast<uint8_t>((*in)[0]);
    in->remove_prefix(1);
    v |= static_cast<uint64_t>(b & 0x7f) << shift;
    if (!(b & 0x80)) {
      *out = v;
      return true;
    }
  }
  return false;
}

// One protobuf field: number and, for length-delimited fields, the bytes.
struct Field {
  uint64_t number = 0;
  int wire_type = 0;
  std::string_view bytes;
};

// Splits a protobuf message into its fields; false on malformed input.
bool ReadFields(std::string_view in, std::vector<Field>* out) {
  while (!in.empty()) {
    uint64_t key = 0;
    if (!ReadVarint(&in, &key)) return false;
    Field f;
    f.number = key >> 3;
    f.wire_type = static_cast<int>(key & 7);
    if (f.number == 0) return false;
    uint64_t skip = 0;
    switch (f.wire_type) {
      case 0:
        if (!ReadVarint(&in, &skip)) return false;
        break;
      case 1:
        if (in.size() < 8) return false;
        in.remove_prefix(8);
        break;
      case 2: {
        uint64_t len = 0;
        if (!ReadVarint(&in, &len) || len > in.size()) return false;
        f.bytes = in.substr(0, static_cast<size_t>(len));
        in.remove_prefix(static_cast<size_t>(len));
        break;
      }
      case 5:
        if (in.size() < 4) return false;
        in.remove_prefix(4);
        break;
      default:
        return false;  // Groups (3, 4) are not used by CRX headers.
    }
    out->push_back(f);
  }
  return true;
}

CrxCheck Fail(const char* why) {
  CrxCheck r;
  r.error = why;
  return r;
}

bool Contains(std::string_view hay, std::string_view needle) {
  return hay.find(needle) != std::string_view::npos;
}

}  // namespace

std::string CrxIdFromKeyHash(const KeyHash& key_hash) {
  std::string id;
  for (size_t i = 0; i < 16; ++i) {
    id += static_cast<char>('a' + (key_hash[i] >> 4));
    id += static_cast<char>('a' + (key_hash[i] & 0x0f));
  }
  return id;
}

CrxCheck VerifyCrx3(std::string_view crx, const KeyHash& key_hash) {
  if (crx.size() < 12 || crx.substr(0, 4) != "Cr24") return Fail("not a CRX file");
  if (ReadLe32(crx, 4) != 3) return Fail("not a CRX3 file");
  const uint32_t header_size = ReadLe32(crx, 8);
  if (header_size > kMaxHeaderSize || header_size > crx.size() - 12) return Fail("bad header size");
  const std::string_view header = crx.substr(12, header_size);
  const std::string_view archive = crx.substr(12 + header_size);
  if (archive.size() < 22) return Fail("no archive");
  // As Chromium: ZIP end-of-central-directory tokens in the header could make
  // a ZIP reader see a different archive than the one that was signed.
  if (Contains(header, std::string_view("PK\x05\x06", 4)) ||
      Contains(header, std::string_view("PK\x06\x06", 4)) ||
      Contains(header, std::string_view("PK\x06\x07", 4))) {
    return Fail("ZIP marker in the header");
  }

  std::vector<Field> fields;
  if (!ReadFields(header, &fields)) return Fail("malformed header");
  std::optional<std::string_view> signed_data;
  std::vector<std::string_view> rsa_proofs;
  for (const Field& f : fields) {
    if (f.number == 10000 && f.wire_type == 2) {
      if (signed_data) return Fail("two signed headers");
      signed_data = f.bytes;
    } else if (f.number == 2 && f.wire_type == 2) {
      rsa_proofs.push_back(f.bytes);
    }
  }
  if (!signed_data) return Fail("no signed header");

  // SignedData { bytes crx_id = 1; }: must name this component.
  std::vector<Field> sd;
  if (!ReadFields(*signed_data, &sd)) return Fail("malformed signed header");
  std::optional<std::string_view> crx_id;
  for (const Field& f : sd) {
    if (f.number == 1 && f.wire_type == 2) crx_id = f.bytes;
  }
  if (!crx_id || crx_id->size() != 16 ||
      std::string_view(reinterpret_cast<const char*>(key_hash.data()), 16) != *crx_id) {
    return Fail("signed for another component");
  }

  // The proof of the pinned key: AsymmetricKeyProof { bytes public_key = 1; bytes signature = 2; }.
  std::optional<std::string_view> key, signature;
  for (std::string_view proof : rsa_proofs) {
    std::vector<Field> pf;
    if (!ReadFields(proof, &pf)) return Fail("malformed proof");
    std::optional<std::string_view> k, s;
    for (const Field& f : pf) {
      if (f.wire_type != 2) continue;
      if (f.number == 1) k = f.bytes;
      if (f.number == 2) s = f.bytes;
    }
    if (!k || !s) continue;
    const update::Sha256Digest h = update::Sha256Of(*k);
    if (std::equal(h.begin(), h.end(), key_hash.begin())) {
      if (key) return Fail("two proofs of the component key");
      key = k;
      signature = s;
    }
  }
  if (!key) return Fail("no proof of the component key");

  update::Sha256 hash;
  hash.Update(kSignatureContext, sizeof(kSignatureContext));  // With the NUL byte.
  const auto n = static_cast<uint32_t>(signed_data->size());
  const uint8_t size_le[4] = {static_cast<uint8_t>(n), static_cast<uint8_t>(n >> 8),
                              static_cast<uint8_t>(n >> 16), static_cast<uint8_t>(n >> 24)};
  hash.Update(size_le, sizeof(size_le));
  hash.Update(*signed_data);
  hash.Update(archive);
  const Digest digest = hash.Final();
  if (!VerifyRsaPkcs1Sha256(*key, digest, *signature)) return Fail("bad signature");

  CrxCheck r;
  r.ok = true;
  r.archive = archive;
  return r;
}

}  // namespace veyra::certdata
