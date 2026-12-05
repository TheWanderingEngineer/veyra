// veyra://livebg/<file>: the new tab page's live backgrounds (videos and posters) from the local cache
// (live_backgrounds.h). Serves only files the downloader verified against the catalog, with HTTP Range (the media
// player seeks and loops with it), as video/webm or image/webp under "default-src 'none'". Only the new tab page
// may load them (as subresources: media and images, allowed by its CSP in app/core/ui_scheme.cc); documents
// (a typed or linked veyra://livebg/ URL) get 404, and OnBeforeBrowse refuses such navigations anyway. Registered
// on every normal profile's request context, never on the private windows' one (no backgrounds there).
// Covers: NTP-001 (local data only), NTP-003 (live backgrounds)

#pragma once

#include "include/cef_request_context.h"

namespace veyra {

inline constexpr char kLiveBackgroundHost[] = "livebg";

// UI thread. Idempotent per context.
void RegisterLiveBackgroundScheme(CefRefPtr<CefRequestContext> context);

}  // namespace veyra
