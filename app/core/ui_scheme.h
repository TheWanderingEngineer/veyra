// veyra://ui/ — the internal browser UI, served from bundled files only.
// Covers: ARC-004, ARC-005, SEC-007

#pragma once

#include <string>

#include "include/cef_scheme.h"
#include "include/wrapper/cef_message_router.h"

namespace veyra {

inline constexpr char kUiScheme[] = "veyra";
inline constexpr char kUiHost[] = "ui";
inline constexpr char kUiStartUrl[] = "veyra://ui/index.html";

// Folder with bundled app resources (ui/, icons/). Browser process only.
std::string AppResourceDir();

// Registers the scheme as standard + secure. Must run in every process.
void RegisterUiScheme(CefRawPtr<CefSchemeRegistrar> registrar);

// Installs the resource handlers for veyra://ui/ and the internal tab pages
// (browser process, UI thread).
void RegisterUiSchemeHandler();

// True if |url| belongs to the internal UI origin (the sidebar).
bool IsUiUrl(const std::string& url);

// True if a frame at |url| gets the bridge (window.cefQuery): the sidebar or
// an internal tab page (see internal_pages.h). The browser side still checks
// which commands each page may use.
bool IsBridgeUrl(const std::string& url);

// Shared bridge configuration (renderer and browser side must match).
CefMessageRouterConfig UiBridgeConfig();

}  // namespace veyra
