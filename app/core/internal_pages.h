// Internal pages that open in normal tabs: veyra://newtab/, veyra://history/,
// veyra://bookmarks/, veyra://settings/, veyra://downloads/. Each is one page of the ui/ bundle
// (ui/<host>.html) served from bundled files only, with the same strict CSP
// as the sidebar (veyra://ui/).
//
// Trust model (ARC-005, SEC-006):
//  - Web content can never navigate to a veyra:// URL (link clicks, form
//    posts, script redirects, popups and subframes are blocked). Only Veyra
//    itself (address bar, new tab, restore) and back/forward/reload reach
//    them, see IsTrustedInternalNavigation().
//  - A page may only use the bridge commands allowed for its host (see
//    Feature::AllowCommandFromPage); the sidebar (veyra://ui/) has full access.
//
// Pure string helpers (no CEF): unit tested in tests/unit/internal_pages_test.cc.

#pragma once

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace veyra {

inline constexpr char kNewTabPageUrl[] = "veyra://newtab/";

// Hosts of the internal tab pages. Adding one: add ui/<host>.html too.
// "error" is the themed network error / crashed tab page (UI-040,
// app/core/error_pages.h): only Veyra itself ever navigates to it.
// "palette" is the command palette (KEY-003): it only ever runs in its own
// overlay window (app/core/palette_window.h), never in a tab (see
// IsOverlayOnlyPage). "sync-internals" is the sync diagnostics page (SYNC-010).
// "findbar" is the find bar of Alloy-style tabs (PG-002, macOS): it only runs
// in its overlay over the page area (app/core/find_bar.h), never in a tab.
// The five workspace tab pages (WRK-001..006, docs/bridge/workspace.md): one
// document each, veyra://<kind>/?id=<doc id>. "wheel" is the Quick Wheel's ring
// (UI-060): only in its off-screen overlay (app/features/wheel/wheel_overlay.h).
// "insecure-site" is the warning page of "Always use secure connections" (SEC-020, app/features/httpsonly):
// only Veyra itself loads it, in place of a plain http:// page whose https:// address did not answer.
// "dangerous" is the dangerous-site warning (SAFE-003, app/features/safebrowsing/): Veyra opens it in place
// of a site on a phishing / malware list. "task-manager" is the task manager (MEM-007, app/features/taskmanager).
inline constexpr std::string_view kInternalPageHosts[] = {
    "newtab", "history", "bookmarks", "settings", "downloads", "error", "profiles",
    "palette", "sync-internals", "vault", "findbar", "reader",
    "kanban", "canvas", "mindmap", "dashboard", "pomodoro", "wheel", "insecure-site", "dangerous",
    "task-manager", "screenshot", "welcome",  // MEM-007; PG-007 (overlay only), ONB-001 (first-run welcome tab).
    "preview"};  // WS-001: the link preview card (app/core/link_preview.h), overlay only.

// Hosts of the workspace tab pages (WRK-001), a subset of kInternalPageHosts.
// Their page may be missing from an older ui bundle: the host then serves the
// themed error page instead (app/core/ui_scheme.cc).
inline constexpr std::string_view kWorkspaceHosts[] = {"kanban", "canvas", "mindmap", "dashboard",
                                                       "pomodoro"};
bool IsWorkspaceHost(std::string_view host);
// True for veyra://<workspace host>/?id=<16 lowercase hex> (nothing else in
// the query, an optional fragment): a workspace document's address. History
// records these (with the document's title); other veyra:// pages it skips.
bool IsWorkspaceDocUrl(std::string_view url);

// Veyra Vault's file viewer origin (VAULT_SPEC 11.5): veyra://vault-file/... serves decrypted files to tabs. It
// is NOT an internal page: no bridge, not in kInternalPageHosts. Only Veyra navigates to it (trusted
// navigations, like the internal pages); as a subresource only veyra://vault, veyra://ui and itself may load it.
inline constexpr char kVaultFileHost[] = "vault-file";
bool IsVaultFileUrl(std::string_view url);

// True for pages that Veyra shows only in their own window, never in a tab:
// tabs refuse to load them and their bridge host is refused from tabs.
bool IsOverlayOnlyPage(std::string_view host);

// "newtab" for "veyra://newtab/" or "veyra://newtab/x?y#z"; "" if |url| is
// not an internal tab page (the sidebar host "ui" is not a tab page).
std::string InternalPageHost(std::string_view url);

// True for any veyra:// URL (sidebar or tab page, known host or not).
bool IsVeyraUrl(std::string_view url);

// True for the new tab page (veyra://newtab/, any path, query or fragment).
// A new tab page opened in the background gets no browser until it is first
// shown (VeyraWindow::InsertNewTab): it is local, so there is nothing to load
// ahead, and a hidden page loads in a renderer that Chromium runs at idle
// priority (+ EcoQoS on Windows), which a busy machine starves: the tab kept
// its loading spinner for as long as the CPU stayed busy (~1 min was seen).
bool IsNewTabPageUrl(std::string_view url);

// SEC-006 / PRIV (2026-11-25 audit, F2): true if a request for |url| is a
// veyra:// subresource (stylesheet, script, image, fetch, ...) that a
// document outside veyra:// asked for, |initiator| being the requesting
// origin as the network stack reports it ("https://example.com", "null" for
// opaque origins, "" if unknown). Such loads are refused: they would let any
// site tell that the visitor uses Veyra, and which build. Navigations are
// decided by OnBeforeBrowse instead (|is_navigation|).
bool IsForeignInternalSubresource(std::string_view url, bool is_navigation,
                                  std::string_view initiator);

// File (relative to the ui bundle) served for |path| on page |host|, or ""
// if it must not be served. Pages get their own <host>.html at "" or
// "<host>.html" plus the shared "assets/..." files, nothing else.
std::string InternalPageFile(std::string_view host, std::string_view path);

// THM-013: the stylesheet of every finish (ui/public/finish.css), served at
// the root of every veyra:// host.
inline constexpr char kFinishStylesheet[] = "finish.css";
// THM-014: the palette's stylesheet (ui/public/palette.css), linked after it.
inline constexpr char kPaletteStylesheet[] = "palette.css";

// The finish a page is served with: its name and its parameters' values
// (app/features/settings/core/settings_schema.h FinishParams).
struct FinishMarkup {
  std::string name = "matte";
  std::vector<std::pair<std::string, int>> params;
  // THM-014: the palette's attributes (settings::PaletteAttributes: "#rrggbb"
  // or a small integer), the same data-fx-<name> attributes; empty for the
  // default palette.
  std::vector<std::pair<std::string, std::string>> palette;
};

// |html| (one page of the ui bundle) with the finish applied:
// data-finish="<name>" and data-fx-<param>="<0..100>" on the first <html>
// tag and the stylesheet linked at the end of <head>, so the page paints in
// its finish from the first frame (ui/src/lib/theme.ts finds both). The
// palette's attributes follow the parameters (values of [#0-9a-z] only, else
// left out) and its stylesheet is linked after the finish's. Names
// must be 1-16 lowercase letters (else the finish is "matte" and the
// parameter is left out); values are clamped to 0..100. Unchanged if it is
// already marked or has no <html> tag.
std::string MarkHtmlFinish(std::string html, const FinishMarkup& finish);

// Chromium transition type bits (cef_transition_type_t values, duplicated
// here so this file stays CEF-free).
inline constexpr unsigned kTransitionSourceMask = 0xFF;
inline constexpr unsigned kTransitionLink = 0;
inline constexpr unsigned kTransitionExplicit = 1;
inline constexpr unsigned kTransitionAutoSubframe = 3;
inline constexpr unsigned kTransitionManualSubframe = 4;
inline constexpr unsigned kTransitionFormSubmit = 7;
inline constexpr unsigned kTransitionReload = 8;
inline constexpr unsigned kTransitionForwardBackFlag = 0x01000000;
inline constexpr unsigned kTransitionClientRedirectFlag = 0x40000000;

// May a main-frame navigation with this transition load an internal page?
// Yes for Veyra-initiated loads (explicit/typed), reloads and back/forward;
// no for link clicks, form posts, script/meta redirects and subframes.
bool IsTrustedInternalNavigation(unsigned transition_type);

// Feature events (FeatureHost::Broadcast) reach the sidebar and every internal
// tab page that subscribed (events.subscribe). A tab page gets only the events
// of the features it shows (2026-12-12 security audit S1: before, every page got
// every event, e.g. the sync status with the recovery key of a running sign-up
// went to the new tab, reader and workspace pages too):
//  - kFull: the event with its data;
//  - kSignal: the event name with empty data (the page only reloads through its
//    own allowed commands, e.g. veyra://sync-internals on sync.changed);
//  - kNone: not sent.
// "settings.changed" (theme and appearance, THM-013) goes to every page.
// veyra://settings is the privileged settings page and gets every event.
// May an internal tab page open |url| (a resolved address) with tabs.new / nav.go? Not DevTools (its front end
// has privileged bindings and would follow a ws= address from the URL), not the Vault file viewer, not the
// sidebar, overlay-only or unknown veyra:// hosts (2026-12-12 security audit S4). Web addresses, file:, chrome:
// and the known internal tab pages stay allowed (history and new tab entries).
bool IsTabPageOpenableUrl(std::string_view url);

enum class PageEventDelivery { kNone, kSignal, kFull };
PageEventDelivery PageEventDeliveryFor(std::string_view page_host, std::string_view event);

}  // namespace veyra
