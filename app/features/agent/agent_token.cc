#include "app/features/agent/agent_token.h"

#include <filesystem>

#include "app/services/crypto/crypto.h"
#include "app/services/update/crypto.h"
#include "app/services/util/utf8_path.h"

namespace veyra::agent {

namespace {

std::string NewToken() {
  crypto::Bytes b = crypto::RandomBytes(32);
  std::string hex = update::ToHex(b.data(), b.size());
  crypto::Wipe(b);
  return hex;
}

bool IsValidToken(const std::string& t) {
  if (t.size() != 64) return false;
  for (char c : t) {
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  }
  return true;
}

}  // namespace

std::string ProfileDirOf(const std::string& data_dir) {
  if (data_dir.empty()) return {};
  const std::u8string name = PathFromUtf8(data_dir).parent_path().filename().u8string();
  return std::string(name.begin(), name.end());
}

std::string TokenKeystoreName(const std::string& profile_dir) {
  std::string out = "agent.token.";
  for (char c : profile_dir) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' ||
                    c == '_' || c == '-';
    out.push_back(ok ? c : '_');
  }
  return out.substr(0, 128);
}

std::string LoadOrCreateToken(const std::string& profile_dir, std::string* error) {
  if (profile_dir.empty()) {
    if (error) *error = "this profile has no folder";
    return {};
  }
  const std::string name = TokenKeystoreName(profile_dir);
  crypto::KeystoreItem item = crypto::KeystoreRead(name);
  if (item.status == crypto::KeystoreStatus::kOk) {
    std::string token(item.value.begin(), item.value.end());
    crypto::Wipe(item.value);
    if (IsValidToken(token)) return token;
    // A damaged item (not a refusal): replace it.
  } else if (item.status == crypto::KeystoreStatus::kError) {
    if (error) *error = "the system keystore refused to give Veyra the connector token";
    return {};
  }
  return RegenerateToken(profile_dir, error);
}

std::string RegenerateToken(const std::string& profile_dir, std::string* error) {
  if (profile_dir.empty()) {
    if (error) *error = "this profile has no folder";
    return {};
  }
  std::string token = NewToken();
  if (!crypto::KeystorePut(TokenKeystoreName(profile_dir), crypto::Bytes(token.begin(), token.end()))) {
    if (error) *error = "the system keystore did not save the connector token";
    return {};
  }
  return token;
}

std::string ReadToken(const std::string& profile_dir) {
  crypto::KeystoreItem item = crypto::KeystoreRead(TokenKeystoreName(profile_dir));
  if (item.status != crypto::KeystoreStatus::kOk) return {};
  std::string token(item.value.begin(), item.value.end());
  crypto::Wipe(item.value);
  return IsValidToken(token) ? token : std::string();
}

}  // namespace veyra::agent
