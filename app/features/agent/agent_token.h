// The connector's bearer token (AGT-002): 256 random bits, hex, one per profile, kept in the OS keystore
// (DPAPI files on Windows, the Keychain on macOS; app/services/crypto/crypto.h) as "agent.token.<profile dir>".
// Never in prefs, logs, events or the endpoint file. Blocking (keystore): UI thread is fine (a few ms).

#pragma once

#include <string>

namespace veyra::agent {

// The profile folder name from FeatureHost::DataDir() (<user data>/<profile dir>/Veyra).
std::string ProfileDirOf(const std::string& data_dir);
// The keystore item name for a profile folder.
std::string TokenKeystoreName(const std::string& profile_dir);

// The token, created on first use. "" with |error| if the keystore refused (never regenerated then: a refused
// read is not a missing item).
std::string LoadOrCreateToken(const std::string& profile_dir, std::string* error);
// A new token replaces the old one (Settings -> Regenerate).
std::string RegenerateToken(const std::string& profile_dir, std::string* error);
// The token if it exists (the stdio shim); never creates one.
std::string ReadToken(const std::string& profile_dir);

}  // namespace veyra::agent
