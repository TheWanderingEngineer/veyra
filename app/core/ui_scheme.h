// veyra://ui/ — the internal browser UI, served from bundled files only.
// Covers: ARC-004, ARC-005, SEC-007

#pragma once

#include <string>

#include "app/core/internal_pages.h"
#include "include/cef_request_context.h"
#include "include/cef_resource_request_handler.h"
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
// (browser process, UI thread). Without |context|: on the global request
// context (the Default profile). Every other profile's context needs its own
// registration (PRF-001). With |mark_private| (the private windows'
// in-memory context, INC-001) the HTML of every page it serves is marked
// private (a `data-private` attribute on <html>, see MarkHtmlPrivate) so
// internal pages in private windows are tinted from the first paint
// (INC-003, THM-010).
void RegisterUiSchemeHandler(CefRefPtr<CefRequestContext> context = nullptr,
                             bool mark_private = false);

// THM-013: every page of |context| (nullptr: the global context) is served
// with |finish| already applied: data-finish and its data-fx-* parameters on
// <html> and the finish stylesheet linked (MarkHtmlFinish), so it paints in
// its finish from the first frame; pages switch live on their own
// (ui/src/lib/theme.ts). Matte with its defaults until set. UI thread.
void SetUiFinish(CefRefPtr<CefRequestContext> context, FinishMarkup finish);
FinishMarkup GetUiFinish(CefRefPtr<CefRequestContext> context);

// IO thread, from GetResourceRequestHandler: a handler that cancels the
// request if it is a veyra:// subresource asked for by a document outside
// veyra:// (IsForeignInternalSubresource), else nullptr.
CefRefPtr<CefResourceRequestHandler> BlockForeignInternalLoad(CefRefPtr<CefRequest> request,
                                                              bool is_navigation,
                                                              const CefString& request_initiator);

// True if |url| belongs to the internal UI origin (the sidebar).
bool IsUiUrl(const std::string& url);

// True if a frame at |url| gets the bridge (window.cefQuery): the sidebar or
// an internal tab page (see internal_pages.h). The browser side still checks
// which commands each page may use.
bool IsBridgeUrl(const std::string& url);

// Shared bridge configuration (renderer and browser side must match).
CefMessageRouterConfig UiBridgeConfig();

}  // namespace veyra
