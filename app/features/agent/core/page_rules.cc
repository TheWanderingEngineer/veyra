#include "app/features/agent/core/page_rules.h"

#include <cctype>
#include <vector>

namespace veyra::agent {
namespace {

std::string Lower(std::string_view s) {
  std::string out(s);
  for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

bool StartsWith(std::string_view s, std::string_view prefix) {
  return s.size() >= prefix.size() && Lower(s.substr(0, prefix.size())) == prefix;
}

std::string_view Trim(std::string_view s) {
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
  return s;
}

}  // namespace

bool IsAgentWebUrl(std::string_view url) {
  if (url == "about:blank") return true;
  if (!StartsWith(url, "http://") && !StartsWith(url, "https://")) return false;
  const size_t host_start = url.find("://") + 3;
  return host_start < url.size() && url[host_start] != '/';
}

bool NormalizeNavigateUrl(std::string_view text, std::string* url, std::string* error) {
  text = Trim(text);
  auto fail = [&](const std::string& why) {
    if (error) *error = why;
    return false;
  };
  if (text.empty()) return fail("url is empty.");
  if (text.size() > 8192) return fail("url is longer than 8192 characters.");
  for (char c : text) {
    if (static_cast<unsigned char>(c) < 0x20 || c == ' ') return fail("url has spaces or control characters.");
  }
  if (text == "about:blank") {
    *url = "about:blank";
    return true;
  }
  const size_t colon = text.find(':');
  const size_t slash = text.find('/');
  const bool has_scheme =
      colon != std::string_view::npos && (slash == std::string_view::npos || colon < slash) &&
      !(colon + 1 < text.size() && std::isdigit(static_cast<unsigned char>(text[colon + 1])));  // host:port
  std::string candidate;
  if (has_scheme) {
    if (!StartsWith(text, "http://") && !StartsWith(text, "https://")) {
      return fail("Only http(s) web addresses can be opened by agents (not " + Lower(text.substr(0, colon + 1)) +
                  " addresses: Veyra's own pages, browser pages, files and scripts are off limits).");
    }
    candidate = std::string(text);
  } else {
    const std::string host = Lower(text.substr(0, std::min(text.find_first_of("/:?#"), text.size())));
    if (host.empty() || (host.find('.') == std::string::npos && host != "localhost")) {
      return fail("\"" + std::string(text.substr(0, 100)) +
                  "\" is not a web address. Pass a full url such as https://example.com/ (to search, open a search "
                  "engine's results url).");
    }
    const bool local = host == "localhost" || host == "127.0.0.1";
    candidate = (local ? "http://" : "https://") + std::string(text);
  }
  if (!IsAgentWebUrl(candidate)) return fail("Not a valid web address: " + candidate.substr(0, 100));
  *url = candidate;
  return true;
}

bool ParseKeyCombo(std::string_view combo, KeySpec* out, std::string* error) {
  auto fail = [&](const std::string& why) {
    if (error) *error = why;
    return false;
  };
  combo = Trim(combo);
  if (combo.empty() || combo.size() > 40) return fail("key is empty or too long.");
  // Split on '+', but a trailing "+" is the plus key ("Shift++").
  std::vector<std::string> parts;
  std::string cur;
  for (size_t i = 0; i < combo.size(); ++i) {
    if (combo[i] == '+' && !cur.empty()) {
      parts.push_back(cur);
      cur.clear();
    } else {
      cur.push_back(combo[i]);
    }
  }
  if (cur.empty()) return fail("key is missing after '+'.");
  parts.push_back(cur);
  KeySpec k;
  for (size_t i = 0; i + 1 < parts.size(); ++i) {
    const std::string m = Lower(parts[i]);
    if (m == "shift") k.modifiers |= kModShift;
    else if (m == "control" || m == "ctrl") k.modifiers |= kModControl;
    else if (m == "alt" || m == "option") k.modifiers |= kModAlt;
    else if (m == "meta" || m == "cmd" || m == "command") k.modifiers |= kModMeta;
    else return fail("Unknown modifier \"" + parts[i] + "\" (use Shift, Control, Alt, Meta).");
  }
  const std::string name = parts.back();
  const std::string lname = Lower(name);
  struct Named {
    const char* name;
    const char* key;
    const char* code;
    int key_code;
    const char* text;
  };
  static const Named kNamed[] = {
      {"enter", "Enter", "Enter", 13, "\r"},        {"tab", "Tab", "Tab", 9, ""},
      {"escape", "Escape", "Escape", 27, ""},       {"esc", "Escape", "Escape", 27, ""},
      {"backspace", "Backspace", "Backspace", 8, ""}, {"delete", "Delete", "Delete", 46, ""},
      {"arrowleft", "ArrowLeft", "ArrowLeft", 37, ""}, {"arrowup", "ArrowUp", "ArrowUp", 38, ""},
      {"arrowright", "ArrowRight", "ArrowRight", 39, ""}, {"arrowdown", "ArrowDown", "ArrowDown", 40, ""},
      {"left", "ArrowLeft", "ArrowLeft", 37, ""},   {"up", "ArrowUp", "ArrowUp", 38, ""},
      {"right", "ArrowRight", "ArrowRight", 39, ""}, {"down", "ArrowDown", "ArrowDown", 40, ""},
      {"home", "Home", "Home", 36, ""},             {"end", "End", "End", 35, ""},
      {"pageup", "PageUp", "PageUp", 33, ""},       {"pagedown", "PageDown", "PageDown", 34, ""},
      {"space", " ", "Space", 32, " "},
  };
  bool found = false;
  for (const Named& n : kNamed) {
    if (lname == n.name) {
      k.key = n.key;
      k.code = n.code;
      k.key_code = n.key_code;
      k.text = n.text;
      found = true;
      break;
    }
  }
  if (!found) {
    if (lname.size() >= 2 && lname[0] == 'f' && std::isdigit(static_cast<unsigned char>(lname[1]))) {
      return fail("Function keys are browser shortcuts (reload, full screen, developer tools): not available to "
                  "agents.");
    }
    if (name.size() != 1 || static_cast<unsigned char>(name[0]) < 0x20 || static_cast<unsigned char>(name[0]) > 0x7e) {
      return fail("Unknown key \"" + name.substr(0, 40) +
                  "\". Use Enter, Tab, Escape, Backspace, Delete, ArrowUp/Down/Left/Right, Home, End, PageUp, "
                  "PageDown, Space, or one printable character (to type text, use type).");
    }
    const char c = name[0];
    k.text = std::string(1, (k.modifiers & kModShift) && std::isalpha(static_cast<unsigned char>(c))
                                ? static_cast<char>(std::toupper(static_cast<unsigned char>(c)))
                                : c);
    k.key = k.text;
    if (std::isalpha(static_cast<unsigned char>(c))) {
      const char up = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
      k.code = std::string("Key") + up;
      k.key_code = up;
    } else if (std::isdigit(static_cast<unsigned char>(c))) {
      k.code = std::string("Digit") + c;
      k.key_code = c;
    }
  }
  // Shortcuts. Control / Meta: only select all, undo and redo; Alt: only with arrows (history in the page).
  const bool primary = (k.modifiers & (kModControl | kModMeta)) != 0;
  if (primary) {
    const bool letter = k.key.size() == 1 && std::isalpha(static_cast<unsigned char>(k.key[0]));
    const char l = letter ? static_cast<char>(std::tolower(static_cast<unsigned char>(k.key[0]))) : 0;
    if ((k.modifiers & kModAlt) || !(l == 'a' || l == 'z' || l == 'y')) {
      if (l == 'v') return fail("Pasting is not available to agents (it would paste the user's clipboard). Use type.");
      if (l == 'c' || l == 'x') {
        return fail("Copying is not available to agents (it would change the user's clipboard). Use read_page.");
      }
      return fail("Only Control/Meta + A, Z or Y are allowed (select all, undo, redo): other shortcuts reach the "
                  "browser or the system.");
    }
    k.text.clear();
  }
  if ((k.modifiers & kModAlt) && !primary) {
    if (k.key.rfind("Arrow", 0) != 0) {
      return fail("Alt is only allowed with the arrow keys (Alt+key combinations are browser and system shortcuts).");
    }
  }
  *out = k;
  return true;
}

}  // namespace veyra::agent
