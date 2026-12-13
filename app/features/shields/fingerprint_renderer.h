// Fingerprint protection, renderer side (PRIV-018; Brave-style "standard"
// farbling). Noise and values: core/fingerprint.h; where it applies and the
// session key: the Shields policy (shields_renderer.h).
//
// Installed at the renderer's OnLoadStart (a document committed, none of its
// scripts has run; the media-devices guard of PRIV-023 uses the same point,
// app/core/media_devices_renderer.h): in the page's main world of every web
// frame (http(s), about:blank, about:srcdoc, data:, blob:, file:), so a fresh
// iframe's contentWindow, a srcdoc or data: frame get the same protection. A
// frame's seed is made from its top-level page's site (cross-site iframes use
// the top site) and the profile's session key.
//
// What a page reads differently (only when it reads; drawing is untouched):
//   - HTMLCanvasElement toDataURL / toBlob, OffscreenCanvas convertToBlob:
//     encoded from a noised copy (the canvas itself is not changed);
//     CanvasRenderingContext2D / OffscreenCanvasRenderingContext2D
//     getImageData: noise in the returned pixels;
//   - WebGL / WebGL2 readPixels (RGBA, UNSIGNED_BYTE): noise in the pixels;
//     getParameter(UNMASKED_VENDOR_WEBGL / UNMASKED_RENDERER_WEBGL): the GPU
//     family without the model;
//   - AudioBuffer getChannelData / copyFromChannel: inaudible noise, applied
//     once per channel (re-reads give the same values);
//     AnalyserNode get{Float,Byte}{Frequency,TimeDomain}Data: tiny noise;
//   - navigator.hardwareConcurrency / deviceMemory: a lower plausible value;
//   - BatteryManager: always a desktop on mains (charging, level 1).
// Each replaced function is a native CEF function with the original's name
// and length (toString() reads "[native code]"); unlike Blink's it has a
// `prototype` property and can be called with `new` (KNOWN_GAPS). It calls the
// original with built-ins captured before page scripts run, so a page that
// replaces them later cannot see or steer what it does. A function whose
// install fails keeps the original (never a broken page).
//
// Not reached (no CEF hook): Web Workers, Service Workers and worklets
// (OffscreenCanvas in a worker, AudioWorklet), and VideoFrame.copyTo of a
// canvas frame. Fonts are not restricted (docs/KNOWN_GAPS.md).

#pragma once

#include "include/cef_browser.h"
#include "include/cef_frame.h"
#include "include/cef_v8.h"

namespace veyra {

// The renderer-side CefLoadHandler::OnLoadStart.
void FingerprintOnLoadStart(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame);
// CefRenderProcessHandler::OnContextReleased.
void ReleaseFingerprintGuard(CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context);

}  // namespace veyra
