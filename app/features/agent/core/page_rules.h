// Rules of the agent's page tools that need no browser (AGT-011; CEF-free, unit tested): which addresses
// agents may open or act on, and which keys they may press.

#pragma once

#include <string>
#include <string_view>

namespace veyra::agent {

// Pages agents may read and act on: http(s) and about:blank. Never Veyra's own pages (settings, passwords,
// Vault, ...), chrome://, devtools://, extension pages, file:, data:, blob:, view-source:, javascript:, ...
bool IsAgentWebUrl(std::string_view url);

// The address navigate opens for |text|: http(s)://... as given; "example.com/x" or "localhost:3000" get
// https:// (http:// for localhost and 127.0.0.1); about:blank. Anything else is refused with a message.
bool NormalizeNavigateUrl(std::string_view text, std::string* url, std::string* error);

// A key press for press_key: "Enter", "Tab", "Shift+Tab", "Control+a", "ArrowDown", "a", ...
struct KeySpec {
  std::string key;    // DOM key ("Enter", "a")
  std::string code;   // DOM code ("Enter", "KeyA")
  int key_code = 0;   // Windows virtual-key code
  std::string text;   // Text the key inserts ("" for non-printing keys and with Control / Meta / Alt)
  int modifiers = 0;  // Alt 1, Control 2, Meta 4, Shift 8 (DevTools Input modifiers)
};
inline constexpr int kModAlt = 1, kModControl = 2, kModMeta = 4, kModShift = 8;
// Parses |combo|. False with a message for keys agents may not press: browser and system shortcuts
// (Control+W / T / N / L, Alt+F4, ...), Control+V / Meta+V (would paste the user's clipboard into the page),
// Control+C / X (would overwrite the user's clipboard), function keys.
bool ParseKeyCombo(std::string_view combo, KeySpec* out, std::string* error);

}  // namespace veyra::agent
