// Shields pieces that run in renderer processes, called from VeyraApp
// (app/core/veyra_app.cc), and the data the browser sends them.
//
// GPC (PRIV-013): navigator.globalPrivacyControl is defined at document start
// (OnContextCreated, before any page script) in the page's main world for
// http(s) frames. Renderer processes read the setting once, at launch
// (--veyra-gpc). The Sec-GPC header is exact per profile (request handler).
//
// Scriptlets (SHLD-006): every tab carries in its CEF extra_info
//   shields.policy   dictionary (RendererPolicy below: level, allowlist, site
//                    levels, private, the profile's own +js rules)
//   shields.payload  binary: the filter lists' scriptlet rules
//                    (app/services/shields/scriptlet_payload.h)
//   shields.payloadGen  its generation
// which CEF delivers to every renderer process of the tab before its first
// document. The renderer compiles the rules into small adblock engines (once
// per process and generation) and, in OnContextCreated of every http(s)
// frame whose top-level site has Shields on, runs the matching scriptlets in
// the page's main world before any page script. The top-level site of a
// subframe comes from location.ancestorOrigins (read before the frame's own
// scripts run). Later changes arrive as process messages
// (kPolicyMessage / kPayloadMessage).
//
// Content agent (SHLD-001/006/007): the same OnContextCreated installs
// app/services/shields/rust/js/agent.js (cosmetic + procedural + generic
// class/id filtering) with a native send() function; its messages go to the
// browser as kAgentMessage and the browser's replies come back the same
// way. kPickerMessage starts the element picker in that frame.
//
// Fingerprint protection (PRIV-018, fingerprint_renderer.h) travels with the
// policy: "fp" (the setting), "fpKey" (the profile's session key for this
// kind of window, 64 hex chars) and "fpAllow" (sites excepted). The agent's
// messages carry, as [4], whether the frame runs with the protection, so the
// browser can correct a frame that decided with stale settings.

#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include "include/cef_browser.h"
#include "include/cef_command_line.h"
#include "include/cef_frame.h"
#include "include/cef_process_message.h"
#include "include/cef_v8.h"
#include "include/cef_values.h"

namespace veyra {

inline constexpr char kShieldsPolicyKey[] = "shields.policy";
inline constexpr char kShieldsPayloadKey[] = "shields.payload";
inline constexpr char kShieldsPayloadGenKey[] = "shields.payloadGen";

// renderer <-> browser: [0] JSON string; renderer -> browser also [1] the
// renderer's payload generation and [2] its policy generation (doubles),
// [3] ShieldsTextHash of the custom scriptlet rules the frame ran with and
// [4] whether fingerprint protection applies in the frame (bool, PRIV-018).
inline constexpr char kShieldsAgentMessage[] = "veyra.shields.agent";

// FNV-1a 64 of |text| as hex (the same in every process and platform).
inline std::string ShieldsTextHash(std::string_view text) {
  uint64_t h = 1469598103934665603ull;
  for (unsigned char c : text) {
    h ^= c;
    h *= 1099511628211ull;
  }
  static constexpr char kHex[] = "0123456789abcdef";
  std::string out(16, '0');
  for (int i = 15; i >= 0; --i, h >>= 4) out[static_cast<size_t>(i)] = kHex[h & 15];
  return out;
}
// browser -> renderer: [0] policy dictionary (same as kShieldsPolicyKey).
inline constexpr char kShieldsPolicyMessage[] = "veyra.shields.policy";
// browser -> renderer: [0] generation (double), [1] payload (binary).
inline constexpr char kShieldsPayloadMessage[] = "veyra.shields.payload";
// browser -> renderer: start the element picker in this frame.
inline constexpr char kShieldsPickerMessage[] = "veyra.shields.picker";

// Browser process, before a child process launches.
void AppendShieldsChildSwitches(CefRefPtr<CefCommandLine> command_line);

// ---- renderer process (VeyraApp) ----
void ShieldsBrowserCreated(CefRefPtr<CefBrowser> browser,
                           CefRefPtr<CefDictionaryValue> extra_info);
void ShieldsBrowserDestroyed(CefRefPtr<CefBrowser> browser);
// From OnContextCreated: GPC, scriptlets, content agent.
void InstallShieldsRendererHooks(CefRefPtr<CefBrowser> browser,
                                 CefRefPtr<CefFrame> frame,
                                 CefRefPtr<CefV8Context> context);
void ReleaseShieldsRendererHooks(CefRefPtr<CefFrame> frame,
                                 CefRefPtr<CefV8Context> context);
// True if |message| was a Shields message (handled).
bool HandleShieldsRendererMessage(CefRefPtr<CefBrowser> browser,
                                  CefRefPtr<CefFrame> frame,
                                  CefRefPtr<CefProcessMessage> message);

// The top-level page URL of |frame|: its own URL for the main frame, else
// the last of location.ancestorOrigins + "/" (read before the frame's own
// scripts run; |context| is the frame's main world). "" if unknown.
std::string ShieldsTopUrl(CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context);
// PRIV-018: true (and the session key, 64 hex chars) if fingerprint
// protection applies to a frame of |browser_id| whose top-level page is
// |top_url|; false where it is off (the setting, a site exception, Shields
// off for the site) or the process has no Shields data.
bool ShieldsFingerprintKey(int browser_id, const std::string& top_url, std::string* key_hex);

}  // namespace veyra
