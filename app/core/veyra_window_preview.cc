// Link preview (WS-001): the window's side of app/core/link_preview.h. A link
// opens in the preview by Shift+click (Chromium's "new window" disposition,
// OnOpenURLFromTab), Alt+click or a long press (the renderer's watch,
// app/core/link_preview_renderer.h), as the setting tabs.linkPreview says.
// One preview per window, over the tab it was opened from; it closes when
// another tab shows, on Esc, a click outside the card, its Close button, or
// when its page goes to a tab ("Open as tab", "Open in split view").
// Bridge: docs/bridge/splitview.md.
//
// Covers: WS-001

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "app/core/internal_pages.h"
#include "app/core/link_preview.h"
#include "app/core/link_preview_renderer.h"
#include "app/core/profile_hub.h"
#include "app/core/ui_scheme.h"
#include "app/core/veyra_window.h"
#include "app/core/window_layout.h"
#include "app/features/settings/core/settings_schema.h"
#include "app/platform/split_host.h"
#include "app/platform/thumbnail.h"
#include "app/services/prefs/prefs.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_parser.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include "veyra_build_config.h"

namespace veyra {
namespace {

// The picture of the page under the card: big enough for a dimmed backdrop.
constexpr int kSnapshotMaxWidth = 1280;
constexpr int kSnapshotMaxHeight = 900;
constexpr int kSnapshotQuality = 70;

bool IsWebLink(const std::string& url) { return url.rfind("https://", 0) == 0 || url.rfind("http://", 0) == 0; }

}  // namespace

std::string VeyraWindow::LinkPreviewMode() const {
  prefs::Prefs& prefs = profile_->prefs();
  if (!prefs.IsRegistered(settings::kLinkPreviewKey)) return settings::kDefaultLinkPreview;
  const std::string mode = prefs.GetString(settings::kLinkPreviewKey);
  for (std::string_view m : settings::kLinkPreviewModes) {
    if (m == mode) return mode;
  }
  return settings::kDefaultLinkPreview;
}

bool VeyraWindow::OpenLinkPreview(int opener_id, const std::string& url) {
  CEF_REQUIRE_UI_THREAD();
  if (closing_ || !window_ || !tab_container_ || page_fullscreen_tab_ || !IsWebLink(url)) return false;
  const Tab* opener = FindTabById(opener_id);
  // From the page on screen only (the active tab or its split partner).
  if (!opener || opener->closing || (opener_id != active_tab_id_ && opener_id != SplitPartnerShown())) return false;
  if (link_preview_) CloseLinkPreview(/*animate=*/false);
  LinkPreview::Look look;
  look.theme = profile_->prefs().GetString("appearance.theme");
  look.finish = GetUiFinish(profile_->context());
  look.is_private = is_private_;
  CefRefPtr<LinkPreview> preview = new LinkPreview(this, opener_id, url, look);
  link_preview_ = preview;
  if (!preview->Start()) {
    if (link_preview_ == preview) link_preview_ = nullptr;
    return false;
  }
  ++link_previews_opened_;
  // The page as it is now, the card's dimmed backdrop (a hidden or minimized
  // window: none, the card shows over the plain background).
  const CefRect area = ClientRectPx(tab_area_);
  platform::CaptureWindowRegionAsync(
      window_->GetWindowHandle(), area, kSnapshotMaxWidth, kSnapshotMaxHeight,
      [preview](std::shared_ptr<platform::CapturedPixels> pixels) {
        if (!pixels) {
          preview->SetSnapshot(std::string());
          return;
        }
        CefPostTask(TID_FILE_USER_VISIBLE,
                    base::BindOnce(
                        [](CefRefPtr<LinkPreview> preview, std::shared_ptr<platform::CapturedPixels> pixels) {
                          const std::string jpeg = platform::EncodeThumbnailJpeg(*pixels, kSnapshotMaxWidth,
                                                                                kSnapshotMaxHeight, kSnapshotQuality);
                          pixels.reset();
                          std::string url;
                          if (!jpeg.empty()) {
                            url = "data:image/jpeg;base64," +
                                  CefBase64Encode(jpeg.data(), jpeg.size()).ToString();
                          }
                          CefPostTask(TID_UI, base::BindOnce(
                                                  [](CefRefPtr<LinkPreview> preview, std::string url) {
                                                    preview->SetSnapshot(std::move(url));
                                                  },
                                                  preview, std::move(url)));
                        },
                        preview, std::move(pixels)));
      });
  return true;
}

void VeyraWindow::CloseLinkPreview(bool animate) {
  if (!link_preview_) return;
  CefRefPtr<LinkPreview> preview = link_preview_;
  preview->Close(animate);
}

void VeyraWindow::OnLinkPreviewFinished(LinkPreview* preview) {
  // Its browsers are closing; the window's own pages show again.
  if (link_preview_.get() == preview) {
    link_previews_closing_.push_back(link_preview_);
    link_preview_ = nullptr;
  }
  if (!closing_) ApplyTabVisibility();
}

void VeyraWindow::OnLinkPreviewGone(LinkPreview* preview) {
  if (link_preview_.get() == preview) link_preview_ = nullptr;
  std::erase_if(link_previews_closing_, [preview](const CefRefPtr<LinkPreview>& p) { return p.get() == preview; });
  if (closing_) RetryWindowClose();
}

bool VeyraWindow::TryCloseLinkPreviews() {
  bool all_closed = true;
  if (link_preview_ && !link_preview_->TryClose()) all_closed = false;
  for (const CefRefPtr<LinkPreview>& p : link_previews_closing_) {
    if (!p->TryClose()) all_closed = false;
  }
  return all_closed;
}

void VeyraWindow::OpenLinkPreviewAsTab(bool split) {
  if (!link_preview_) return;
  CefRefPtr<LinkPreview> preview = link_preview_;
  const std::string url = preview->url();
  const int opener = preview->opener_tab();
  preview->Close(/*animate=*/false);
  if (!IsWebLink(url)) return;
  if (split && FindTabById(opener)) {
    OpenLinkInSplit(opener, url);
    return;
  }
  OpenChildTab(FindTabById(opener) ? opener : 0, url, /*activate=*/true);
}

void VeyraWindow::LayoutLinkPreview() {
  if (!link_preview_) return;
  CefRefPtr<LinkPreview> preview = link_preview_;
  // Another tab on screen, or a page in full screen: the preview goes.
  const int opener = preview->opener_tab();
  if (closing_ || page_fullscreen_tab_ || (opener != active_tab_id_ && opener != SplitPartnerShown()) ||
      !FindTabById(opener)) {
    preview->Close(/*animate=*/false);
    return;
  }
  // macOS Chrome-style tabs are windows above the container: they step
  // aside while the card shows (its picture of the page stands in).
  if (platform::TabsAreOwnWindows() && preview->phase() != LinkPreview::Phase::kClosed && preview->chrome()) {
    for (const auto& tab : tabs_) {
      if (!tab->browser || tab->closing) continue;
      const CefWindowHandle h = tab->browser->GetHost()->GetWindowHandle();
      if (platform::IsTabWindowVisible(h)) platform::SetTabWindowVisible(h, false, CefSize());
    }
  }
  preview->Layout();
}

void VeyraWindow::OnLinkPreviewReport(CefRefPtr<CefBrowser> browser, CefRefPtr<CefProcessMessage> message) {
  // The renderer's watch: an Alt+click or a long press on a link of a tab's page.
  const Tab* tab = FindTabByBrowser(browser);
  CefRefPtr<CefListValue> args = message->GetArgumentList();
  if (!tab || tab->closing || !args || args->GetType(0) != VTYPE_STRING) return;
  const std::string mode = LinkPreviewMode();
  if (mode != "alt" && mode != "longpress") return;
  OpenLinkPreview(tab->id, args->GetString(0).ToString());
}

void VeyraWindow::OnLinkPreviewPrefChanged() {
  const std::string mode = LinkPreviewMode();
  for (const auto& tab : tabs_) {
    if (!tab->browser || tab->closing) continue;
    CefRefPtr<CefFrame> frame = tab->browser->GetMainFrame();
    if (!frame) continue;
    CefRefPtr<CefProcessMessage> message = CefProcessMessage::Create(kLinkPreviewModeMessage);
    message->GetArgumentList()->SetString(0, mode);
    frame->SendProcessMessage(PID_RENDERER, message);
  }
  if (mode == "off") CloseLinkPreview(/*animate=*/false);
}

bool VeyraWindow::HandlePreviewCommand(const std::string& cmd, CefRefPtr<CefDictionaryValue> args,
                                       CefRefPtr<Callback> callback) {
  if (cmd.rfind("linkPreview.", 0) != 0) return false;
  auto ok = [&](bool done) {
    callback->Success(done ? "{\"ok\":true}" : "{\"ok\":false}");
    return true;
  };
  if (cmd == "linkPreview.close") return ok((CloseLinkPreview(/*animate=*/true), true));
#if VEYRA_TEST_HOOKS
  if (cmd == "linkPreview.openTest") {
    // Tests: {url, opener?}: the preview of |url| over the tab on screen, as a Shift+click would open it.
    if (!args || args->GetType("url") != VTYPE_STRING) {
      callback->Failure(400, "url");
      return true;
    }
    const int opener = args->GetType("opener") == VTYPE_INT ? args->GetInt("opener") : active_tab_id_;
    return ok(OpenLinkPreview(opener, args->GetString("url").ToString()));
  }
  if (cmd == "linkPreview.closeTest") {
    // Tests: {animate}: closes as Esc (animate) or another tab showing would.
    const bool animate = args && args->GetType("animate") == VTYPE_BOOL && args->GetBool("animate");
    CloseLinkPreview(animate);
    return ok(true);
  }
  if (cmd == "linkPreview.actionTest") {
    // Tests: {action: "tab" | "split"}: the card's buttons.
    const std::string action =
        args && args->GetType("action") == VTYPE_STRING ? args->GetString("action").ToString() : std::string();
    if (!link_preview_ || (action != "tab" && action != "split")) return ok(false);
    OpenLinkPreviewAsTab(action == "split");
    return ok(true);
  }
  if (cmd == "linkPreview.stateTest") {
    // Tests: the preview's phase, address and windows; live preview browsers of the process.
    CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
    out->SetBool("ok", true);
    out->SetBool("open", link_preview_ != nullptr);
    out->SetString("mode", LinkPreviewMode());
    out->SetInt("opened", link_previews_opened_);
    out->SetInt("closing", static_cast<int>(link_previews_closing_.size()));
    out->SetInt("liveBrowsers", LinkPreview::LiveBrowsers());
    if (link_preview_) {
      const LinkPreview::Phase phase = link_preview_->phase();
      out->SetString("phase", phase == LinkPreview::Phase::kOpening ? "opening"
                              : phase == LinkPreview::Phase::kOpen  ? "open"
                              : phase == LinkPreview::Phase::kClosing ? "closing"
                                                                      : "closed");
      out->SetString("url", link_preview_->url());
      out->SetInt("opener", link_preview_->opener_tab());
      auto rect_of = [](CefRefPtr<CefBrowser> b) {
        CefRefPtr<CefListValue> rect = CefListValue::Create();
        if (!b) return rect;
        const CefWindowHandle h = b->GetHost()->GetWindowHandle();
        const CefRect r = platform::TabWindowRect(h);
        rect->SetInt(0, r.x);
        rect->SetInt(1, r.y);
        rect->SetInt(2, r.width);
        rect->SetInt(3, r.height);
        rect->SetBool(4, platform::IsTabWindowVisible(h));
        return rect;
      };
      out->SetList("page", rect_of(link_preview_->page()));
      out->SetList("card", rect_of(link_preview_->chrome()));
    }
    const CefSize size = tab_container_ ? tab_container_->size() : CefSize();
    out->SetInt("areaWidth", size.width);
    out->SetInt("areaHeight", size.height);
    out->SetDouble("scale", DeviceScale());
    CefRefPtr<CefValue> value = CefValue::Create();
    value->SetDictionary(out);
    callback->Success(CefWriteJSON(value, JSON_WRITER_DEFAULT));
    return true;
  }
#endif
  (void)args;
  return false;
}

}  // namespace veyra
