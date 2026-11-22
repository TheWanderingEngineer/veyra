// Covers: OSW-003, OSW-004, OSW-009, ONB-002, ONB-003 (see the header).

#include "app/services/shell/shell_registration.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>

namespace veyra::shell {
namespace {

char Lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

bool EqualsIgnoreCase(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (Lower(a[i]) != Lower(b[i])) return false;
  }
  return true;
}

std::string Join(std::string_view a, std::string_view b) {
  std::string out(a);
  out += '\\';
  out += b;
  return out;
}

bool IsValidRegistryRoot(std::string_view root) {
  if (root.empty() || root.size() > 200) return false;
  size_t start = 0;
  int index = 0;
  while (start <= root.size()) {
    const size_t end = std::min(root.find('\\', start), root.size());
    const std::string_view seg = root.substr(start, end - start);
    if (seg.empty() || seg == "." || seg == "..") return false;
    for (char c : seg) {
      const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                      c == ' ' || c == '.' || c == '_' || c == '-';
      if (!ok) return false;
    }
    // Everything lives under HKCU\Software.
    if (index == 0 && !EqualsIgnoreCase(seg, "Software")) return false;
    ++index;
    start = end + 1;
  }
  return true;
}

}  // namespace

const std::vector<std::string>& UrlSchemes() {
  static const std::vector<std::string> kSchemes = {"http", "https"};
  return kSchemes;
}

const std::vector<std::string>& FileExtensions() {
  // ONB-003: .htm/.html/.pdf/.svg/.webp, plus the other HTML spellings Chrome
  // registers.
  static const std::vector<std::string> kExtensions = {".htm", ".html", ".pdf",  ".shtml",
                                                       ".svg", ".webp", ".xht", ".xhtml"};
  return kExtensions;
}

std::string OpenCommand(std::string_view exe) {
  return "\"" + std::string(exe) + "\" --single-argument %1";
}

std::string ProgIdCommandKey(std::string_view software_root) {
  return Join(Join(Join(software_root, "Classes"), kProgId), "shell\\open\\command");
}

bool CommandTargets(std::string_view command, std::string_view exe) {
  if (exe.empty()) return false;
  const std::string quoted = "\"" + std::string(exe) + "\"";
  return command.size() >= quoted.size() &&
         EqualsIgnoreCase(command.substr(0, quoted.size()), quoted) &&
         (command.size() == quoted.size() || command[quoted.size()] == ' ');
}

RegistrationPlan BuildRegistration(std::string_view launcher_exe, std::string_view software_root) {
  RegistrationPlan plan;
  const std::string exe(launcher_exe);
  const std::string icon = exe + ",0";
  const std::string classes = Join(software_root, "Classes");

  // The ProgID: what Windows runs for a link or a file (shell\open\command),
  // its icon and name, and the app identity for toasts and the taskbar.
  const std::string prog = Join(classes, kProgId);
  plan.owned_keys.push_back(prog);
  plan.values.push_back({prog, "", "Veyra HTML Document"});
  plan.values.push_back({prog, "AppUserModelID", kAppUserModelId});
  const std::string app = Join(prog, "Application");
  plan.values.push_back({app, "ApplicationName", kAppName});
  plan.values.push_back({app, "ApplicationIcon", icon});
  plan.values.push_back({app, "ApplicationDescription", kDescription});
  plan.values.push_back({app, "ApplicationCompany", kAppName});
  plan.values.push_back({app, "AppUserModelID", kAppUserModelId});
  plan.values.push_back({Join(prog, "DefaultIcon"), "", icon});
  plan.values.push_back({ProgIdCommandKey(software_root), "", OpenCommand(exe)});

  // The browser client with its capabilities: what Default Apps lists.
  const std::string client = Join(Join(Join(software_root, "Clients"), "StartMenuInternet"), kAppName);
  const std::string caps = Join(client, "Capabilities");
  plan.owned_keys.push_back(client);
  plan.values.push_back({client, "", kAppName});
  plan.values.push_back({caps, "ApplicationName", kAppName});
  plan.values.push_back({caps, "ApplicationIcon", icon});
  plan.values.push_back({caps, "ApplicationDescription", kDescription});
  for (const std::string& ext : FileExtensions()) {
    plan.values.push_back({Join(caps, "FileAssociations"), ext, kProgId});
  }
  for (const std::string& scheme : UrlSchemes()) {
    plan.values.push_back({Join(caps, "URLAssociations"), scheme, kProgId});
  }
  plan.values.push_back({Join(caps, "StartMenu"), "StartMenuInternet", kAppName});
  plan.values.push_back({Join(client, "DefaultIcon"), "", icon});
  plan.values.push_back({Join(client, "shell\\open\\command"), "", "\"" + exe + "\""});

  // Shared keys: the list Default Apps reads, and "Open with" for each file
  // type (only Veyra's value; the user's existing choices stay untouched).
  plan.shared_values.push_back({Join(software_root, "RegisteredApplications"), kAppName, caps});
  for (const std::string& ext : FileExtensions()) {
    const std::string ext_key = Join(classes, ext);
    const std::string open_with = Join(ext_key, "OpenWithProgids");
    plan.shared_values.push_back({open_with, kProgId, ""});
    plan.prune_if_empty.push_back(open_with);
    plan.prune_if_empty.push_back(ext_key);
  }
  return plan;
}

bool IsValidSoftwareRoot(std::string_view root) { return IsValidRegistryRoot(root); }
bool IsValidAssocRoot(std::string_view root) { return IsValidRegistryRoot(root); }

std::vector<std::string> UserChoiceKeys(std::string_view assoc_root, std::string_view scheme) {
  const std::string base = Join(assoc_root, scheme);
  return {Join(base, "UserChoiceLatest"), Join(base, "UserChoice")};
}

DefaultState DetectDefault(std::string_view http_prog_id, std::string_view https_prog_id) {
  // ProgIds are case-insensitive registry names.
  const bool http = EqualsIgnoreCase(http_prog_id, kProgId);
  const bool https = EqualsIgnoreCase(https_prog_id, kProgId);
  if (http && https) return DefaultState::kDefault;
  if (http || https) return DefaultState::kPartial;
  return DefaultState::kNotDefault;
}

const char* DefaultStateName(DefaultState state) {
  switch (state) {
    case DefaultState::kDefault:
      return "default";
    case DefaultState::kPartial:
      return "partial";
    case DefaultState::kNotDefault:
      return "other";
  }
  return "other";
}

std::string AppUserModelIdFor(std::string_view user_data_override) {
  if (user_data_override.empty()) return kAppUserModelId;
  // FNV-1a over the lowercased path, separators unified: the same folder
  // spelled differently gets the same id.
  uint32_t h = 2166136261u;
  for (char c : user_data_override) {
    char l = Lower(c);
    if (l == '/') l = '\\';
    h ^= static_cast<unsigned char>(l);
    h *= 16777619u;
  }
  char hex[9];
  std::snprintf(hex, sizeof(hex), "%08x", h);
  return std::string(kAppUserModelId) + ".Data" + hex;
}

std::vector<JumpTask> JumpListTasks() {
  return {{"New window", "--veyra-new-window"}, {"New private window", "--veyra-private-window"}};
}

}  // namespace veyra::shell
