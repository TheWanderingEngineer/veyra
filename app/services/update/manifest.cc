#include "app/services/update/manifest.h"

#include "app/services/update/json.h"

namespace veyra::update {
namespace {

ManifestResult Error(std::string message) {
  ManifestResult r;
  r.error = std::move(message);
  return r;
}

bool IsPrintableAscii(std::string_view s) {
  for (char c : s) {
    if (c < 0x20 || c > 0x7e) return false;
  }
  return true;
}

bool IsLowerHex(std::string_view s) {
  for (char c : s) {
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  }
  return true;
}

const json::Value* StringMember(const json::Value& obj, std::string_view key,
                                size_t max_len) {
  const json::Value* v = obj.Find(key);
  if (!v || !v->is_string() || v->string.size() > max_len) return nullptr;
  return v;
}

}  // namespace

std::string_view ChannelName(Channel channel) {
  return channel == Channel::kDev ? "dev" : "stable";
}

std::optional<Channel> ParseChannel(std::string_view name) {
  if (name == "stable") return Channel::kStable;
  if (name == "dev") return Channel::kDev;
  return std::nullopt;
}

ManifestResult VerifyManifest(std::string_view signed_file,
                              const std::vector<PublicKey>& keys,
                              std::string_view platform, Channel channel) {
  if (signed_file.size() > kMaxManifestBytes) return Error("manifest too large");
  if (keys.empty()) return Error("no update signing key in this build");

  // --- Envelope: "<header> <key id> <signature>\n<json>" ---------------------
  const size_t nl = signed_file.find('\n');
  if (nl == std::string_view::npos) return Error("manifest is not signed");
  std::string_view line = signed_file.substr(0, nl);
  if (!line.empty() && line.back() == '\r') return Error("manifest is not signed");
  const std::string_view body = signed_file.substr(nl + 1);
  if (line.substr(0, kManifestHeader.size()) != kManifestHeader ||
      line.size() <= kManifestHeader.size() || line[kManifestHeader.size()] != ' ') {
    return Error("manifest is not signed");
  }
  line.remove_prefix(kManifestHeader.size() + 1);
  const size_t sp = line.find(' ');
  if (sp == std::string_view::npos) return Error("manifest signature is malformed");
  const std::string_view key_id = line.substr(0, sp);
  const std::string_view sig_b64 = line.substr(sp + 1);
  std::vector<uint8_t> sig_bytes;
  if (key_id.size() != 16 || !IsLowerHex(key_id) || !Base64Decode(sig_b64, &sig_bytes) ||
      sig_bytes.size() != 64) {
    return Error("manifest signature is malformed");
  }
  Signature sig;
  std::copy(sig_bytes.begin(), sig_bytes.end(), sig.begin());
  std::string message(kManifestDomain);
  message.append(body);
  // Every trusted key is tried (the key id is only a hint for the error).
  if (!VerifyWithAny(keys, message, sig)) {
    bool known = false;
    for (const PublicKey& k : keys) known = known || KeyId(k) == key_id;
    return Error(known ? "manifest signature is invalid"
                       : "manifest is signed with an unknown key (" + std::string(key_id) + ")");
  }

  // --- Signed content ----------------------------------------------------------
  std::string json_error;
  const std::optional<json::Value> root = json::Parse(body, &json_error);
  if (!root || !root->is_object()) return Error("manifest is not valid JSON: " + json_error);
  const json::Value* format = root->Find("format");
  if (!format || !format->integer || *format->integer != 1) {
    return Error("unsupported manifest format");
  }
  const json::Value* product = StringMember(*root, "product", 16);
  if (!product || product->string != "veyra") return Error("manifest is not for Veyra");

  Manifest m;
  const json::Value* plat = StringMember(*root, "platform", 32);
  if (!plat || plat->string != platform) return Error("manifest is for another platform");
  m.platform = plat->string;
  const json::Value* chan = StringMember(*root, "channel", 16);
  const std::optional<Channel> parsed_channel = chan ? ParseChannel(chan->string) : std::nullopt;
  if (!parsed_channel || *parsed_channel != channel) {
    return Error("manifest is for another channel");
  }
  m.channel = *parsed_channel;
  const json::Value* ver = StringMember(*root, "version", 32);
  const std::optional<Version> version = ver ? ParseVersion(ver->string) : std::nullopt;
  if (!version) return Error("manifest version is invalid");
  m.version = *version;

  const json::Value* cef = StringMember(*root, "cef", 128);
  const json::Value* chromium = StringMember(*root, "chromium", 64);
  const json::Value* published = StringMember(*root, "published", 40);
  if (!cef || !chromium || !published || !IsPrintableAscii(cef->string) ||
      !IsPrintableAscii(chromium->string) || !IsPrintableAscii(published->string)) {
    return Error("manifest build information is invalid");
  }
  m.cef = cef->string;
  m.chromium = chromium->string;
  m.published = published->string;
  const json::Value* critical = root->Find("critical");
  if (!critical || !critical->is_bool()) return Error("manifest critical flag is invalid");
  m.critical = critical->boolean;
  const json::Value* notes = StringMember(*root, "notes", kMaxNotesBytes);
  if (!notes) return Error("manifest release notes are invalid");
  m.notes = notes->string;

  const json::Value* pkg = root->Find("package");
  if (!pkg || !pkg->is_object()) return Error("manifest package is missing");
  const json::Value* file = StringMember(*pkg, "file", 128);
  if (!file || !IsValidPackageFileName(file->string)) return Error("package file name is invalid");
  m.package.file = file->string;
  const json::Value* size = pkg->Find("size");
  if (!size || !size->integer || *size->integer <= 0 || *size->integer > kMaxPackageBytes) {
    return Error("package size is invalid");
  }
  m.package.size = *size->integer;
  const json::Value* sha = StringMember(*pkg, "sha256", 64);
  if (!sha || sha->string.size() != 64 || !IsLowerHex(sha->string)) {
    return Error("package hash is invalid");
  }
  m.package.sha256 = sha->string;
  const json::Value* psig = StringMember(*pkg, "signature", 128);
  std::vector<uint8_t> psig_bytes;
  if (!psig || !Base64Decode(psig->string, &psig_bytes) || psig_bytes.size() != 64) {
    return Error("package signature is invalid");
  }
  std::copy(psig_bytes.begin(), psig_bytes.end(), m.package.signature.begin());

  ManifestResult r;
  r.manifest = std::move(m);
  return r;
}

std::string ManifestToJson(const Manifest& m) {
  std::string out = "{\n";
  out += "  \"format\": 1,\n";
  out += "  \"product\": \"veyra\",\n";
  out += "  \"platform\": " + json::Quote(m.platform) + ",\n";
  out += "  \"channel\": " + json::Quote(ChannelName(m.channel)) + ",\n";
  out += "  \"version\": " + json::Quote(m.version.ToString()) + ",\n";
  out += "  \"cef\": " + json::Quote(m.cef) + ",\n";
  out += "  \"chromium\": " + json::Quote(m.chromium) + ",\n";
  out += "  \"published\": " + json::Quote(m.published) + ",\n";
  out += std::string("  \"critical\": ") + (m.critical ? "true" : "false") + ",\n";
  out += "  \"notes\": " + json::Quote(m.notes) + ",\n";
  out += "  \"package\": {\n";
  out += "    \"file\": " + json::Quote(m.package.file) + ",\n";
  out += "    \"size\": " + std::to_string(m.package.size) + ",\n";
  out += "    \"sha256\": " + json::Quote(m.package.sha256) + ",\n";
  out += "    \"signature\": " +
         json::Quote(Base64Encode(m.package.signature.data(), m.package.signature.size())) + "\n";
  out += "  }\n}\n";
  return out;
}

std::string SignManifestJson(std::string_view json_text, const SecretSeed& seed) {
  std::string message(kManifestDomain);
  message.append(json_text);
  const Signature sig = Ed25519Sign(seed, message);
  std::string out(kManifestHeader);
  out += " " + KeyId(Ed25519PublicKey(seed)) + " " + Base64Encode(sig.data(), sig.size()) + "\n";
  out.append(json_text);
  return out;
}

bool IsValidPackageFileName(std::string_view name) {
  if (name.empty() || name.size() > 128 || name.front() == '.') return false;
  for (char c : name) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                    (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
    if (!ok) return false;
  }
  return name.size() > 4 && name.substr(name.size() - 4) == ".zip" &&
         name.find("..") == std::string_view::npos;
}

bool IsValidFeedUrl(std::string_view url) {
  if (url.empty()) return true;
  if (url.size() > 512) return false;
  for (char c : url) {
    if (static_cast<unsigned char>(c) <= 0x20 || c == 0x7f || c == '\\') return false;
  }
  std::string_view rest;
  if (url.substr(0, 7) == "http://") {
    rest = url.substr(7);
  } else if (url.substr(0, 8) == "https://") {
    rest = url.substr(8);
  } else {
    return false;
  }
  if (url.find_first_of("?#") != std::string_view::npos) return false;
  const std::string_view authority = rest.substr(0, rest.find('/'));
  if (authority.empty() || authority.find('@') != std::string_view::npos) return false;
  // Host[:port]; IPv6 literals in brackets.
  std::string_view host = authority;
  if (host.front() == '[') {
    const size_t close = host.find(']');
    if (close == std::string_view::npos || close == 1) return false;
    const std::string_view after = host.substr(close + 1);
    if (!after.empty() && after.front() != ':') return false;
    return true;
  }
  const size_t colon = host.find(':');
  if (colon != std::string_view::npos) {
    const std::string_view port = host.substr(colon + 1);
    host = host.substr(0, colon);
    if (port.empty() || port.size() > 5) return false;
    for (char c : port) {
      if (c < '0' || c > '9') return false;
    }
  }
  return !host.empty();
}

std::string ManifestUrl(std::string_view feed, std::string_view platform, Channel channel) {
  std::string base(feed);
  while (!base.empty() && base.back() == '/') base.pop_back();
  return base + "/" + std::string(platform) + "/" + std::string(ChannelName(channel)) + ".json";
}

std::string PackageUrl(std::string_view manifest_url, std::string_view file) {
  const size_t slash = manifest_url.rfind('/');
  return std::string(manifest_url.substr(0, slash + 1)) + std::string(file);
}

}  // namespace veyra::update
