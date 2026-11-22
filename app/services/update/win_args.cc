#include "app/services/update/win_args.h"

#include <algorithm>

namespace veyra::update {
namespace {

// "--name" or "--name=value" matches |name|.
bool MatchesSwitch(std::string_view arg, std::string_view name) {
  if (arg.substr(0, 2) != "--") return false;
  arg.remove_prefix(2);
  if (arg.substr(0, name.size()) != name) return false;
  return arg.size() == name.size() || arg[name.size()] == '=';
}

}  // namespace

std::string QuoteWindowsArg(std::string_view arg) {
  if (!arg.empty() && arg.find_first_of(" \t\n\v\"") == std::string_view::npos) {
    return std::string(arg);
  }
  std::string out = "\"";
  size_t backslashes = 0;
  for (char c : arg) {
    if (c == '\\') {
      ++backslashes;
      continue;
    }
    if (c == '"') {
      out.append(backslashes * 2 + 1, '\\');
    } else {
      out.append(backslashes, '\\');
    }
    backslashes = 0;
    out.push_back(c);
  }
  out.append(backslashes * 2, '\\');  // Before the closing quote.
  out.push_back('"');
  return out;
}

std::string BuildWindowsCommandLine(std::string_view exe, const std::vector<std::string>& args) {
  // The program name is parsed differently (no backslash escapes): it only
  // needs plain quotes, and paths never contain '"'.
  std::string out = "\"" + std::string(exe) + "\"";
  for (const std::string& a : args) out += " " + QuoteWindowsArg(a);
  return out;
}

bool HasSwitch(const std::vector<std::string>& args, std::string_view name) {
  return std::any_of(args.begin(), args.end(),
                     [&](const std::string& a) { return MatchesSwitch(a, name); });
}

std::string SwitchValue(const std::vector<std::string>& args, std::string_view name) {
  for (const std::string& a : args) {
    if (MatchesSwitch(a, name) && a.size() > name.size() + 2) {
      return a.substr(name.size() + 3);
    }
  }
  return {};
}

std::vector<std::string> WithoutSwitches(const std::vector<std::string>& args,
                                         const std::vector<std::string_view>& names) {
  std::vector<std::string> out;
  for (const std::string& a : args) {
    const bool drop = std::any_of(names.begin(), names.end(),
                                  [&](std::string_view n) { return MatchesSwitch(a, n); });
    if (!drop) out.push_back(a);
  }
  return out;
}

}  // namespace veyra::update
