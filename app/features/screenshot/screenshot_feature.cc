// "screenshot" feature (PG-007): the screenshot tool. Opened by the command "Take screenshot" (palette, shortcut
// Ctrl+Shift+X / ⇧⌘X: Ctrl/Cmd+Shift+S is the Stash's), the Quick Wheel's Screenshot item and the page's context
// menu. It freezes the visible page (one DevTools capture of the tab), then shows the overlay over the page area
// (screenshot_overlay.h) where the user picks what to keep and edits it. The result goes to the clipboard (PNG),
// to the downloads folder (PNG or JPEG, listed in Veyra's downloads; DownloadsFeature::SaveGeneratedFile) or to the
// Vault (signed in, not in private windows). Everything stays on the computer unless the user saves to the Vault.
//
// Test builds, --veyra-screenshot-test: copies are recorded instead of touching the desktop's clipboard, the overlay
// stays open when it loses activation (tests run in the background), and the sidebar may call
//   screenshot.testState {} -> {open, ready, opened, closed, live, browsersCreated, browsersClosed, refitted, clipboard: {bytes,
//                               width, height}, copies, vaulted}
//   screenshot.testClose {}
// (tests/screenshot).

#include <cmath>
#include <memory>

#include "app/core/ui_scheme.h"
#include "app/core/veyra_window.h"
#include "app/core/devtools_call.h"
#include "app/features/downloads/downloads_feature.h"
#include "app/features/feature.h"
#include "app/features/screenshot/core/screenshot_core.h"
#include "app/features/screenshot/screenshot_overlay.h"
#include "app/features/vault/clipboard.h"
#include "app/features/vault/vault_service.h"
#include "app/services/prefs/prefs.h"
#include "include/base/cef_logging.h"
#include "include/cef_parser.h"
#include "include/wrapper/cef_helpers.h"
#include "veyra_build_config.h"

#if VEYRA_TEST_HOOKS
#include "include/cef_command_line.h"
#endif

namespace veyra {
namespace {

constexpr char kOpenCommand[] = "screenshot.open";

bool TestMode() {
#if VEYRA_TEST_HOOKS
  static const bool on = CefCommandLine::GetGlobalCommandLine()->HasSwitch("veyra-screenshot-test");
  return on;
#else
  return false;
#endif
}

#if VEYRA_TEST_HOOKS
struct TestRecord {
  int copies = 0;
  int vaulted = 0;
  size_t clipboard_bytes = 0;
  int clipboard_width = 0, clipboard_height = 0;
};
TestRecord& Recorded() {
  static TestRecord r;
  return r;
}
#endif

vault::VaultEngine* UsableVault() {
  vault::VaultEngine* engine = vault::VaultService::Get().engine();
  if (!engine) return nullptr;
  const std::string state = engine->Status().state;
  if (state == "signed_out" || state == "unavailable") return nullptr;
  return engine;
}

class ScreenshotFeature : public Feature {
 public:
  std::string_view name() const override { return "screenshot"; }

  void Start(FeatureHost& host) override {
    host_ = &host;
    alive_ = std::make_shared<bool>(true);
    if (TestMode()) screenshot::Overlay::SetKeepOpenOnBlurForTests(true);
  }
  void Shutdown() override {
    if (alive_) *alive_ = false;
    host_ = nullptr;
  }

  std::vector<commands::CommandSpec> Commands() const override {
    return {{.id = kOpenCommand,
             .title = "Take screenshot",
             .category = "Page",
             .keywords = "screenshot capture snip region area full page element picture image copy save",
             .keys = {"Mod+Shift+X"}}};
  }

  bool RunCommand(std::string_view id, const TabInfo& active) override {
    if (id != kOpenCommand) return false;
    return Open(active.window_id, active.tab_id);
  }

  void PageContextItems(const TabInfo& tab, const std::string& link_url, std::vector<PageMenuItem>* items) override {
    if (!link_url.empty()) return;
    const int window_id = tab.window_id, tab_id = tab.tab_id;
    std::weak_ptr<bool> alive = alive_;
    items->push_back({"Take screenshot", [this, alive, window_id, tab_id] {
                        if (auto a = alive.lock(); a && *a) Open(window_id, tab_id);
                      }});
  }

  bool AllowCommandFromPage(std::string_view, std::string_view) const override { return false; }

  void HandleCommand(const BridgeRequest& request, BridgeCallback callback) override {
#if VEYRA_TEST_HOOKS
    if (TestMode() && request.page_host == "ui") {
      if (request.cmd == "screenshot.testState") {
        const screenshot::Overlay::Counts c = screenshot::Overlay::GetCounts();
        CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
        d->SetBool("open", screenshot::Overlay::IsOpen());
        d->SetBool("ready", screenshot::Overlay::PageReady());
        d->SetInt("opened", c.opened);
        d->SetInt("closed", c.closed);
        d->SetInt("live", c.live);
        d->SetInt("browsersCreated", c.browsers_created);
        d->SetInt("browsersClosed", c.browsers_closed);
        d->SetInt("refitted", c.refitted);
        CefRefPtr<CefDictionaryValue> clip = CefDictionaryValue::Create();
        clip->SetInt("bytes", static_cast<int>(Recorded().clipboard_bytes));
        clip->SetInt("width", Recorded().clipboard_width);
        clip->SetInt("height", Recorded().clipboard_height);
        d->SetDictionary("clipboard", clip);
        d->SetInt("copies", Recorded().copies);
        d->SetInt("vaulted", Recorded().vaulted);
        return ReplyDictionary(callback, d);
      }
      if (request.cmd == "screenshot.testClose") {
        screenshot::Overlay::CloseCurrent();
        return ReplyOk(callback);
      }
    }
#endif
    (void)request;
    ReplyError(callback, 404, "unknown command");
  }

 private:
  // Freezes the page of |tab_id| in window |window_id| and opens the overlay over it. A second request while the
  // overlay is open closes it (the shortcut toggles).
  bool Open(int window_id, int tab_id) {
    CEF_REQUIRE_UI_THREAD();
    if (screenshot::Overlay::IsOpen()) {
      const bool same = screenshot::Overlay::OpenerWindowId() == window_id;
      screenshot::Overlay::CloseCurrent();
      if (same) return true;
    }
    if (opening_) return true;
    VeyraWindow* window = VeyraWindow::FromId(window_id);
    if (!window || !window->cef_window() || !host_) return false;
    auto session = std::make_unique<screenshot::Session>();
    if (!window->ScreenshotTarget(tab_id, &session->page, &session->area, &session->is_private)) return false;
    session->window_id = window_id;
    session->opener = window->cef_window();
    const double zoom = std::pow(1.2, session->page->GetHost()->GetZoomLevel());
    session->zoom = zoom > 0 ? zoom : 1;
    session->url = session->page->GetMainFrame() ? session->page->GetMainFrame()->GetURL().ToString() : "";
    prefs::Prefs& prefs = host_->Prefs();
    session->theme = prefs.GetString("appearance.theme");
    session->finish = GetUiFinish(host_->RequestContext());
    WireOutputs(session.get());
    // The visible page, frozen: what the overlay shows and what "Visible" and a region keep.
    opening_ = true;
    CefRefPtr<CefDictionaryValue> p = CefDictionaryValue::Create();
    p->SetString("format", "png");
    std::weak_ptr<bool> alive = alive_;
    std::shared_ptr<screenshot::Session> pending(session.release());
    CefRefPtr<CefBrowser> page = pending->page;
    devtools::Call(page, "Page.captureScreenshot", p, [this, alive, pending](CefRefPtr<CefDictionaryValue> result) {
      auto a = alive.lock();
      if (!a || !*a) return;
      opening_ = false;
      if (result && result->GetType("data") == VTYPE_STRING) {
        CefRefPtr<CefBinaryValue> bin = CefBase64Decode(result->GetString("data"));
        if (bin && bin->GetSize()) {
          pending->frozen_png.resize(bin->GetSize());
          bin->GetData(pending->frozen_png.data(), pending->frozen_png.size(), 0);
        }
      }
      if (pending->frozen_png.empty() ||
          !screenshot::PngSize(pending->frozen_png.data(), pending->frozen_png.size(), &pending->frozen_width,
                               &pending->frozen_height)) {
        LOG(WARNING) << "screenshot: the page could not be captured";
        return;
      }
      // The window may have closed or moved on meanwhile.
      VeyraWindow* w = VeyraWindow::FromId(pending->window_id);
      if (!w || !w->cef_window()) return;
      screenshot::Overlay::Open(std::make_unique<screenshot::Session>(std::move(*pending)));
    });
    return true;
  }

  // Where a result may go.
  void WireOutputs(screenshot::Session* s) {
    std::weak_ptr<bool> alive = alive_;
    FeatureHost* host = host_;
    const bool is_private = s->is_private;
    s->copy = [](const std::vector<uint8_t>& png) {
#if VEYRA_TEST_HOOKS
      if (TestMode()) {
        ++Recorded().copies;
        Recorded().clipboard_bytes = png.size();
        screenshot::PngSize(png.data(), png.size(), &Recorded().clipboard_width, &Recorded().clipboard_height);
        return true;
      }
#endif
      return vault::clipboard::WriteImage(png);
    };
    s->save = [alive, host, is_private](const std::string& name, const std::string& mime, std::vector<uint8_t> bytes,
                                        std::function<void(const std::string&)> done) {
      auto a = alive.lock();
      // No RTTI in CEF builds: the feature that owns "downloads.*" is the DownloadsFeature.
      Feature* f = a && *a ? host->FeatureForCommand("downloads.list") : nullptr;
      if (!f || f->name() != "downloads") return done(std::string());
      static_cast<DownloadsFeature*>(f)->SaveGeneratedFile(name, mime, std::move(bytes), is_private, std::move(done));
    };
    // The Vault: signed in to Veyra Sync, never from a private window (as the Quick Wheel's Vault items).
    if (!is_private && UsableVault()) {
      const std::string origin = s->url;
      s->vault = [origin](const std::string& name, const std::string& mime, std::vector<uint8_t> bytes) {
#if VEYRA_TEST_HOOKS
        if (TestMode()) {
          ++Recorded().vaulted;
          return !bytes.empty();
        }
#endif
        vault::VaultEngine* e = UsableVault();
        if (!e || bytes.empty()) return false;
        vault::VaultEngine::NativeInput in;
        in.blobs.push_back({name, mime, std::move(bytes)});
        in.origin_url = origin.rfind("http", 0) == 0 ? origin : std::string();
        return e->AddNative(in, vault::VaultEngine::Target(), "screenshot") > 0;
      };
    }
  }

  FeatureHost* host_ = nullptr;
  std::shared_ptr<bool> alive_;
  bool opening_ = false;
};

}  // namespace

VEYRA_REGISTER_FEATURE(ScreenshotFeature);

}  // namespace veyra
