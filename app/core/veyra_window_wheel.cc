// Quick Wheel (UI-060): the window side. A hold of the right button on a page opens the wheel instead of the
// context menu (RunContextMenu), with the actions of what was under the pointer; this file decides the context,
// leaves out what cannot run there, builds the ring (app/features/wheel/wheel_overlay.h) and runs the chosen action.
//
// When the wheel never opens (the safe rule): a text field (its edit menu stays), a press with another button
// held (text selection, drags, a video's own controls), a pointer that moved more than a few pixels before the
// hold time (a page's right drag), a page that cancels the context menu (it gets every event as without Veyra;
// Windows: it sees the right release at the hold time), the wheel switched off, or fewer than 2 actions able to run.
// Each of these shows (or not) the normal menu exactly as before.

#include <chrono>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include "app/core/alloy_menu.h"
#include "app/core/devtools_call.h"
#include "app/core/internal_pages.h"
#include "app/core/media_commands.h"
#include "app/core/page_basics.h"
#include "app/core/profile_hub.h"
#include "app/core/ui_scheme.h"
#include "app/core/veyra_window.h"
#include "app/features/vault/clipboard.h"
#include "app/features/vault/vault_service.h"
#include "app/features/workspace/core/pomodoro_remote.h"
#include "app/features/wheel/core/wheel_hit_test.h"
#include "app/features/wheel/core/wheel_model.h"
#include "app/features/wheel/wheel_overlay.h"
#include "app/features/wheel/wheel_platform.h"
#include "app/services/prefs/prefs.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_parser.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include "veyra_build_config.h"

#if VEYRA_TEST_HOOKS
#include "include/cef_command_line.h"
#endif

namespace veyra {

// What the wheel acts on: read from the context menu's parameters while they are valid.
struct WheelTarget {
  wheel::Context context = wheel::Context::kPage;
  int tab_id = 0;
  int browser_id = 0;
  std::string page_url;
  std::string page_title;
  std::string link_url;
  std::string link_text;
  std::string media_url;
  std::string selection;
  double css_x = 0, css_y = 0;  // The press in the top document's CSS pixels.
  bool image_copyable = false;
  alloy_menu::MediaState media;
  // Send to device (SYNC-012), the page's and the link's: the devices and what sends to one.
  std::vector<std::string> send_page_devices, send_link_devices;
  // The Pomodoro the Focus / Skip slots act on (workspace feature, core/pomodoro_remote.h): its run state and
  // phase; pomodoro_state "" when there is no Pomodoro (or a private window).
  std::string pomodoro_state, pomodoro_phase;
  std::function<void(size_t)> send_page, send_link;
  std::function<void()> reading_list_link;
};

namespace {

bool IsWebUrl(const std::string& url) { return url.rfind("http://", 0) == 0 || url.rfind("https://", 0) == 0; }

// The ring for what was under the pointer, first match wins. A link wins over selected text: macOS selects the link
// under a right press (as its normal menu does), and CEF gives no link text to tell that apart from a selection the
// user made around the link.
void PickContext(WheelTarget* t, bool image, bool video) {
  if (!t->link_url.empty()) {
    t->context = wheel::Context::kLink;
  } else if (t->selection.find_first_not_of(" \t\r\n") != std::string::npos) {
    t->context = wheel::Context::kSelection;
  } else if (image && !t->media_url.empty()) {
    t->context = wheel::Context::kImage;
  } else if (video) {
    t->context = wheel::Context::kVideo;
  } else if (IsVeyraUrl(t->page_url)) {
    t->context = wheel::Context::kVeyra;
  } else {
    t->context = wheel::Context::kPage;
  }
}

vault::VaultEngine* UsableVault() {
  vault::VaultEngine* engine = vault::VaultService::Get().engine();
  if (!engine) return nullptr;
  const std::string state = engine->Status().state;
  if (state == "signed_out" || state == "unavailable") return nullptr;
  return engine;
}

void LogFailure(const char* what, const vault::Failure* f) {
  if (f) LOG(WARNING) << "Quick Wheel: " << what << " failed";
}

// The PNG of an image the page shows (from the cache when there).
class ImageBytesCallback : public CefDownloadImageCallback {
 public:
  explicit ImageBytesCallback(std::function<void(std::vector<uint8_t>)> done) : done_(std::move(done)) {}
  void OnDownloadImageFinished(const CefString&, int, CefRefPtr<CefImage> image) override {
    std::vector<uint8_t> bytes;
    if (image && !image->IsEmpty()) {
      int w = 0, h = 0;
      CefRefPtr<CefBinaryValue> png = image->GetAsPNG(1.0f, true, w, h);
      if (png && png->GetSize()) {
        bytes.resize(png->GetSize());
        png->GetData(bytes.data(), bytes.size(), 0);
      }
    }
    if (done_) done_(std::move(bytes));
  }

 private:
  std::function<void(std::vector<uint8_t>)> done_;
  IMPLEMENT_REFCOUNTING(ImageBytesCallback);
};

std::string FileNameOf(const std::string& url) {
  std::string path = url.substr(0, url.find_first_of("?#"));
  const size_t slash = path.rfind('/');
  std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
  if (name.empty() || name.size() > 80 || name.find('.') == std::string::npos) name = "image";
  const size_t dot = name.rfind('.');
  return name.substr(0, dot) + ".png";
}

#if VEYRA_TEST_HOOKS
struct WheelTestState {
  bool active = false;
  int menus = 0;              // Normal menus (cancelled in test mode instead of shown).
  std::string last_context;   // Context of the last opening.
  std::vector<std::string> ran;
  std::vector<std::string> reports;
  std::vector<std::string> trace;  // Hold decisions, newest last (at most 40).
  int requests = 0;                // Context menu requests of tab pages seen.
};
WheelTestState& WheelTest() {
  static WheelTestState s;
  return s;
}
#endif
void Trace(const std::string& what) {
#if VEYRA_TEST_HOOKS
  if (!WheelTest().active) return;
  std::vector<std::string>& t = WheelTest().trace;
  t.push_back(what);
  if (t.size() > 40) t.erase(t.begin());
#else
  (void)what;
#endif
}

int64_t NowMsForWheel() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

#if defined(__APPLE__)
// The window and tab the current trackpad contact armed over (FingerHooks::arm), for FingerHooks::open.
int g_finger_window_id = 0;
int g_finger_tab_id = 0;
#endif

// The clipboard (test runs record instead of touching the desktop's clipboard).
bool ClipText(const std::string& text) {
#if VEYRA_TEST_HOOKS
  if (WheelTest().active) {
    WheelTest().reports.push_back("clipboard-text=" + text.substr(0, 300));
    return true;
  }
#endif
  return vault::clipboard::WriteText(text);
}
bool ClipImage(const std::vector<uint8_t>& png) {
#if VEYRA_TEST_HOOKS
  if (WheelTest().active) {
    WheelTest().reports.push_back("clipboard-image=" + std::to_string(png.size()));
    return !png.empty();
  }
#endif
  return vault::clipboard::WriteImage(png);
}

}  // namespace

// static
void VeyraWindow::EnsureWheelInput() {
#if defined(_WIN32)
  static bool installed = false;
  if (installed) return;
  installed = true;
  wheel::input::Install([](CefWindowHandle hwnd, int* browser_id, int* hold_ms) {
    for (VeyraWindow* w : LiveWindows()) {
      if (!w->window_ || w->closing_) continue;
      for (const auto& tab : w->tabs_) {
        if (!tab->browser) continue;
        CefWindowHandle h = tab->browser->GetHost()->GetWindowHandle();
        if (!h || !wheel::platform::WindowContains(h, hwnd)) continue;
        prefs::Prefs& prefs = w->profile_->prefs();
        if (!prefs.GetBool(wheel::kPrefEnabled)) return false;
        *browser_id = tab->browser->GetIdentifier();
        *hold_ms = wheel::NormalizeHoldMs(prefs.GetInt(wheel::kPrefHoldMs));
        wheel::Overlay::Get().Wake();
        return true;
      }
    }
    return false;
  });
#else
  wheel::input::Install(nullptr);  // macOS: remembers the last right press (TrackHold).
  // macOS trackpad: two fingers resting for the hold time (wheel_platform.h FingerHooks).
  static bool fingers_installed = false;
  if (fingers_installed) return;
  fingers_installed = true;
  wheel::input::FingerHooks hooks;
  hooks.arm = [](CefWindowHandle view, double x, double y) -> int {
    if (wheel::Overlay::Get().IsOpen()) return 0;
    for (VeyraWindow* w : LiveWindows()) {
      if (!w->window_ || w->closing_ || !w->tab_area_) continue;
      for (const auto& tab : w->tabs_) {
        if (!tab->browser) continue;
        CefWindowHandle h = tab->browser->GetHost()->GetWindowHandle();
        if (!h || !wheel::platform::WindowContains(h, view)) continue;
        // A tab's page (never the sidebar or other Veyra UI), not in page full screen (a video), the switches on.
        prefs::Prefs& prefs = w->profile_->prefs();
        if (!prefs.GetBool(wheel::kPrefEnabled) || !prefs.GetBool(wheel::kPrefFingers)) return 0;
        if (w->page_fullscreen_tab_ != 0) return 0;
        const CefRect area = w->tab_area_->GetBoundsInScreen();
        if (!area.Contains(static_cast<int>(x), static_cast<int>(y))) return 0;
        g_finger_window_id = w->window_id_;
        g_finger_tab_id = tab->id;
        Trace("fingers-armed");
        return wheel::NormalizeHoldMs(prefs.GetInt(wheel::kPrefHoldMs));
      }
    }
    return 0;
  };
  hooks.warm = [] { wheel::Overlay::Get().Wake(); };
  hooks.open = [](int gesture, double x, double y) {
    VeyraWindow* w = FromId(g_finger_window_id);
    if (!w) return wheel::input::FingersOpened(gesture, false);
    w->OpenWheelByFingers(gesture, g_finger_tab_id, x, y);
  };
  hooks.moved = [](double dx, double dy) { wheel::Overlay::Get().FingersMoved(dx, dy); };
  hooks.lifted = [] { wheel::Overlay::Get().FingersLifted(); };
  hooks.dismissed = [] {
    Trace("fingers-dismissed");
    wheel::Overlay::Get().Dismissed();
  };
  wheel::input::InstallFingers(std::move(hooks));
#endif
}

void VeyraWindow::OpenWheelByFingers(int gesture, int tab_id, double x, double y) {
  CEF_REQUIRE_UI_THREAD();
  Tab* tab = FindTabById(tab_id);
  CefRefPtr<CefBrowser> browser = tab ? tab->browser : nullptr;
  if (!browser || !window_ || closing_ || !tab_area_) {
    wheel::input::FingersOpened(gesture, false);
    return;
  }
  wheel::Overlay::Get().Wake();
  // What is under the pointer, asked of the page (no context menu comes with fingers): one DevTools evaluation in
  // the page's main frame, about a frame's time. No event reaches the page.
  const CefRect area = tab_area_->GetBoundsInScreen();
  double zoom = std::pow(1.2, browser->GetHost()->GetZoomLevel());
  if (!(zoom > 0)) zoom = 1;
  const double css_x = (x - area.x) / zoom;
  const double css_y = (y - area.y) / zoom;
  const int window_id = window_id_;
  const int64_t asked = NowMsForWheel();
  devtools::Evaluate(
      browser, wheel::HitTestScript(css_x, css_y), /*user_gesture=*/false,
      [window_id, tab_id, gesture, x, y, css_x, css_y, asked](CefRefPtr<CefValue> value, const std::string&) {
        VeyraWindow* w = FromId(window_id);
        Tab* t = w ? w->FindTabById(tab_id) : nullptr;
        if (!t || !t->browser || !wheel::input::FingersPending(gesture)) {
          Trace(t ? "fingers-moved-first" : "fingers-no-tab");
          wheel::input::FingersOpened(gesture, false);
          return;
        }
        wheel::HitTest hit;
        if (!value || value->GetType() != VTYPE_STRING || !wheel::ParseHitTest(value->GetString().ToString(), &hit)) {
          hit = wheel::HitTest();  // The page could not be asked (still loading, a PDF...): its page ring.
        }
        if (hit.editable) {  // A text field: not a place for the ring.
          Trace("fingers-editable");
          wheel::input::FingersOpened(gesture, false);
          return;
        }
        auto target = std::make_shared<WheelTarget>();
        target->tab_id = t->id;
        target->browser_id = t->browser->GetIdentifier();
        target->page_url = t->url;
        target->page_title = t->title;
        target->css_x = css_x;
        target->css_y = css_y;
        target->selection = hit.selection;
        if (page_basics::IsOpenableLinkUrl(hit.link)) {
          target->link_url = hit.link;
          target->link_text = hit.link_text;
        }
        target->media_url = hit.src;
        target->media.in_error = hit.media_error;
        target->image_copyable = hit.image && hit.image_pixels && alloy_menu::IsCopyableImageUrl(hit.src);
        PickContext(target.get(), hit.image, hit.video);
        const bool opened = w->OpenWheelFor(target, t->browser, x, y, /*fingers=*/true);
        Trace(std::string("fingers-lookup-ms=") + std::to_string(NowMsForWheel() - asked));
        wheel::input::FingersOpened(gesture, opened);
      });
}

bool VeyraWindow::MaybeOpenWheel(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                                 CefRefPtr<CefContextMenuParams> params) {
  CEF_REQUIRE_UI_THREAD();
  if (!browser || IsUiBrowser(browser) || !window_ || closing_) return false;
  Tab* tab = FindTabByBrowser(browser);
  Trace(tab ? "menu-request" : "menu-request-no-tab");
#if VEYRA_TEST_HOOKS
  ++WheelTest().requests;
#endif
  if (!tab) return false;
  prefs::Prefs& prefs = profile_->prefs();
  if (!prefs.GetBool(wheel::kPrefEnabled)) {
    Trace("off");
    return false;
  }

  // Was it a hold?
  double press_x = 0, press_y = 0;
#if defined(_WIN32)
  if (!wheel::input::TakeHold(browser->GetIdentifier(), &press_x, &press_y)) {
    Trace("no-hold");
    return false;
  }
#else
  const int hold_ms = wheel::NormalizeHoldMs(prefs.GetInt(wheel::kPrefHoldMs));
  wheel::Overlay::Get().Wake();
  const wheel::input::HoldResult held = wheel::input::TrackHold(hold_ms, 6, &press_x, &press_y);
  Trace(held == wheel::input::HoldResult::kHeld ? "held" : held == wheel::input::HoldResult::kMoved ? "moved" : "released");
  if (held != wheel::input::HoldResult::kHeld) return false;
#endif
  auto give_up = [] {
    wheel::input::HoldHandled(false);
    return false;
  };

  // What was under the pointer.
  auto target = std::make_shared<WheelTarget>();
  const int flags = params->GetTypeFlags();
  if (flags & CM_TYPEFLAG_EDITABLE) {  // A text field keeps its edit menu.
    Trace("editable");
    return give_up();
  }
  target->tab_id = tab->id;
  target->browser_id = browser->GetIdentifier();
  target->page_url = tab->url;
  target->page_title = tab->title;
  target->selection = params->GetSelectionText().ToString();
  const std::string link = params->GetLinkUrl().ToString();
  if ((flags & CM_TYPEFLAG_LINK) && page_basics::IsOpenableLinkUrl(link)) {
    target->link_url = link;
    target->link_text = params->GetTitleText().ToString();
  }
  target->media_url = params->GetSourceUrl().ToString();
  target->media = media_commands::StateOf(params->GetMediaStateFlags());
  const double zoom = std::pow(1.2, browser->GetHost()->GetZoomLevel());
  target->css_x = params->GetXCoord() / (zoom > 0 ? zoom : 1);
  target->css_y = params->GetYCoord() / (zoom > 0 ? zoom : 1);
  const auto media_type = params->GetMediaType();
  target->image_copyable = media_type == CM_MEDIATYPE_IMAGE && params->HasImageContents() &&
                           alloy_menu::IsCopyableImageUrl(target->media_url);
  PickContext(target.get(), media_type == CM_MEDIATYPE_IMAGE, media_type == CM_MEDIATYPE_VIDEO);
  if (!OpenWheelFor(target, browser, press_x, press_y, /*fingers=*/false)) return give_up();
  wheel::input::HoldHandled(true);
  return true;
}

bool VeyraWindow::OpenWheelFor(const std::shared_ptr<WheelTarget>& target, CefRefPtr<CefBrowser> browser, double x,
                               double y, bool fingers) {
  CEF_REQUIRE_UI_THREAD();
  Tab* tab = FindTabById(target->tab_id);
  if (!tab || !browser || !window_ || closing_) return false;
  prefs::Prefs& prefs = profile_->prefs();
  // Send to device and reading list items of the features (never in private windows).
  if (!is_private_) {
    const TabInfo info = MakeTabInfo(*tab);
    Features().ForEach([&](Feature& f) {
      if (f.name() == "synctabs") {
        PageMenu pm;
        if (f.PageContextMenu(info, std::string(), &pm) && !pm.items.empty() && pm.run) {
          target->send_page_devices = pm.items;
          target->send_page = pm.run;
        }
        PageMenu lm;
        if (!target->link_url.empty() && f.PageContextMenu(info, target->link_url, &lm) && !lm.items.empty() &&
            lm.run) {
          target->send_link_devices = lm.items;
          target->send_link = lm.run;
        }
      } else if (f.name() == "workspace") {
        workspace::ParsePomodoroStateText(f.BrowserUiState("pomodoro"), &target->pomodoro_state,
                                          &target->pomodoro_phase);
      } else if (f.name() == "readinglist" && !target->link_url.empty()) {
        std::vector<PageMenuItem> items;
        f.PageContextItems(info, target->link_url, &items);
        if (!items.empty() && items.front().run) target->reading_list_link = items.front().run;
      }
    });
  }

  // The ring: the context's enabled actions that can run now.
  // Every configured slot stays in its direction; the ones that cannot run now are dimmed (wheel::RingSlots).
  const std::vector<wheel::Slot> slots =
      wheel::RingSlots(prefs.GetString(wheel::ActionsPrefKey(target->context)), target->context,
                       [&](const std::string& id) { return WheelActionAvailable(id, *target, browser); });
  std::vector<wheel::WedgeView> wedges;
  for (const wheel::Slot& slot : slots) {
    const wheel::ActionInfo* info = wheel::FindAction(slot.id);
    if (!info) continue;
    std::string label(info->label);
    // Focus says what it will do: Start focus / Start break / Pause / Resume.
    if (slot.id == "pomodoroToggle" && slot.available) {
      label = workspace::PomodoroToggleLabel(target->pomodoro_state, target->pomodoro_phase);
    }
    wedges.push_back({slot.id, std::move(label), std::string(info->icon), slot.available});
  }
#if VEYRA_TEST_HOOKS
  WheelTest().last_context = std::string(wheel::ContextName(target->context));
#endif
  if (!wheel::RingCanOpen(slots)) {
    Trace("too-few");
    return false;
  }

  wheel::OpenRequest request;
  request.window_id = window_id_;
  request.owner = window_->GetWindowHandle();
  request.x = x;
  request.y = y;
  request.fingers = fingers;
  if (tab_area_) request.area = tab_area_->GetBoundsInScreen();
  request.wedges = std::move(wedges);
  request.look.theme = prefs.GetString("appearance.theme");
  request.look.finish = GetUiFinish(profile_->context());
  request.look.is_private = is_private_;
  request.look.labels = prefs.GetBool(wheel::kPrefLabels);
  request.look.compact = prefs.GetString(wheel::kPrefSize) == "compact";
  request.click_mode = prefs.GetString(wheel::kPrefActivation) == "click";
  const int window_id = window_id_;
  request.run = [window_id, target](const std::string& id) {
    if (VeyraWindow* w = FromId(window_id)) w->RunWheelAction(id, *target);
  };
  request.submenu = [target](const std::string& id, std::function<void(const std::string&)>* sub_run) {
    std::vector<wheel::WedgeView> out;
    const bool page = id == "sendPage";
    if (!page && id != "sendLink") return out;
    const std::vector<std::string>& devices = page ? target->send_page_devices : target->send_link_devices;
    if (devices.size() < 2) return out;
    for (size_t i = 0; i < devices.size() && i < static_cast<size_t>(wheel::kMaxWedges); ++i) {
      out.push_back({"device:" + std::to_string(i), devices[i], "send"});
    }
    std::function<void(size_t)> send = page ? target->send_page : target->send_link;
    *sub_run = [send](const std::string& wedge) {
      if (send && wedge.rfind("device:", 0) == 0) send(static_cast<size_t>(std::atoi(wedge.c_str() + 7)));
    };
    return out;
  };
  if (!wheel::Overlay::Get().Open(std::move(request))) {
    Trace("open-failed");
    return false;
  }
  Trace(std::string(fingers ? "open-fingers-" : "open-") + std::string(wheel::ContextName(target->context)));
  return true;
}

bool VeyraWindow::WheelActionAvailable(const std::string& id, const WheelTarget& t,
                                       CefRefPtr<CefBrowser> browser) {
  const bool web_page = IsWebUrl(t.page_url);
  if (id == "back") return browser->CanGoBack();
  if (id == "forward") return browser->CanGoForward();
  // Vault / Stash: also while not signed in to Veyra Sync (the Vault lives in the account); running one then opens
  // the Vault or Stash, which offers the sign-in (RunWheelAction). Never in private windows.
  if (id == "vaultPage" || id == "stashPage") return web_page && !is_private_;
  if (id == "vaultLink" || id == "stashLink") return !is_private_ && IsWebUrl(t.link_url);
  if (id == "vaultImage" || id == "stashImage") return !is_private_ && t.image_copyable;
  if (id == "vaultQuote" || id == "stashText") return !is_private_;
  if (id == "openVault" || id == "openStash") return true;
  if (id == "sendPage") return web_page && !t.send_page_devices.empty();
  if (id == "sendLink") return !t.send_link_devices.empty();
  if (id == "readingListLink") return static_cast<bool>(t.reading_list_link);
  if (id == "readingList" || id == "bookmark") return web_page && !is_private_;
  if (id == "translatePage") return web_page;
  if (id == "copyPageLink" || id == "screenshot") return !t.page_url.empty();
  if (id == "copyLinkAtTime") return wheel::SupportsLinkAtTime(t.page_url);
  if (id == "copyImage") return t.image_copyable;
  if (id == "openImage" || id == "copyImageAddress") {
    return page_basics::IsOpenableLinkUrl(t.media_url) || t.media_url.rfind("data:image/", 0) == 0;
  }
  if (id == "saveImage") return page_basics::IsOpenableLinkUrl(t.media_url);
  if (id == "pip") return !t.media.in_error;
  // Focus / Skip: a Pomodoro exists (the most recently used one, its open tab first); Skip while one runs or is
  // paused (an idle timer has nothing to skip).
  if (id == "pomodoroToggle") return !t.pomodoro_state.empty();
  if (id == "pomodoroSkip") return !t.pomodoro_state.empty() && t.pomodoro_state != "idle";
  if (id == "openLinkPrivate") return !t.link_url.empty();
  return true;
}

void VeyraWindow::RunWheelAction(const std::string& id, const WheelTarget& t) {
  CEF_REQUIRE_UI_THREAD();
#if VEYRA_TEST_HOOKS
  if (WheelTest().active) WheelTest().ran.push_back(id);
#endif
  Tab* tab = FindTabById(t.tab_id);
  CefRefPtr<CefBrowser> browser = tab ? tab->browser : nullptr;
  auto report = [](const std::string& what) {
    LOG(INFO) << "Quick Wheel: " << what;
#if VEYRA_TEST_HOOKS
    if (WheelTest().active) WheelTest().reports.push_back(what);
#else
    (void)what;
#endif
  };
  // Window commands (the same as their shortcuts and the command palette).
  static const std::pair<const char*, const char*> kCommands[] = {
      {"newTab", "tab.new"},           {"reopenClosed", "session.reopenClosed"},
      {"commandCenter", "palette.open"}, {"history", "history.open"},
      {"downloads", "downloads.open"}, {"openVault", "vault.open"},
      {"openStash", "stash.open"},     {"pinTab", "tab.togglePin"},
      {"muteTab", "tab.toggleMute"},   {"duplicateTab", "tab.duplicate"},
      {"closeTab", "tab.close"},       {"ghostTab", "tab.newGhost"},
      {"privateWindow", "window.newPrivate"}, {"settings", "settings.open"},
      {"bookmark", "bookmarks.add"},   {"readingList", "readinglist.add"},
      {"translatePage", "translate.page"}, {"find", "page.find"},
      {"translateText", "translate.selection"},
  };
  for (const auto& [action, command] : kCommands) {
    if (id == action) {
      if (tab && active_tab_id_ != tab->id) ActivateTab(tab->id);
      report(std::string(id) + (RunCommand(command) ? "" : " (did nothing)"));
      return;
    }
  }
  // Vault / Stash without a usable Vault (not signed in to Veyra Sync yet): open it, it explains and offers the
  // sign-in, instead of the action silently doing nothing.
  const bool to_vault = id == "vaultPage" || id == "vaultLink" || id == "vaultQuote" || id == "vaultImage";
  const bool to_stash = id == "stashPage" || id == "stashLink" || id == "stashText" || id == "stashImage";
  if ((to_vault || to_stash) && !UsableVault()) {
    if (tab && active_tab_id_ != tab->id) ActivateTab(tab->id);
    report(std::string(to_stash ? "stash" : "vault") + "=sign-in" + (RunCommand(to_stash ? "stash.open" : "vault.open") ? "" : " (did nothing)"));
    return;
  }
  if (!browser) return;
  if (id == "back") {
    browser->GoBack();
  } else if (id == "forward") {
    browser->GoForward();
  } else if (id == "reload") {
    browser->Reload();
  } else if (id == "copyPageLink") {
    ClipText(t.page_url);
  } else if (id == "copyLink") {
    ClipText(t.link_url);
  } else if (id == "copyText") {
    ClipText(t.selection);
  } else if (id == "copyImageAddress") {
    ClipText(t.media_url);
  } else if (id == "openLinkTab" || id == "openLinkBackground") {
    OpenChildTab(t.tab_id, t.link_url, /*activate=*/id == "openLinkTab");
  } else if (id == "openLinkWindow") {
    Create({t.link_url}, 0, is_private_, profile_->id());
  } else if (id == "openLinkPrivate") {
    OpenUrlInPrivateWindow(t.link_url);
  } else if (id == "openImage") {
    OpenChildTab(t.tab_id, t.media_url, /*activate=*/true);
  } else if (id == "copyImage") {
    browser->GetHost()->DownloadImage(t.media_url, false, 0, false,
                                      new ImageBytesCallback([report](std::vector<uint8_t> png) {
                                        report(!png.empty() && ClipImage(png) ? "copyImage=ok" : "copyImage=failed");
                                      }));
  } else if (id == "saveImage") {
    browser->GetHost()->StartDownload(t.media_url);
  } else if (id == "searchText") {
    const std::string url = Resolve(t.selection, /*force_search=*/true);
    if (!url.empty()) NewTab(url, /*activate=*/true);
  } else if (id == "screenshot") {
    // The visible page as PNG on the clipboard.
    CefRefPtr<CefDictionaryValue> p = CefDictionaryValue::Create();
    p->SetString("format", "png");
    devtools::Call(browser, "Page.captureScreenshot", p, [report](CefRefPtr<CefDictionaryValue> result) {
      bool ok = false;
      if (result && result->GetType("data") == VTYPE_STRING) {
        CefRefPtr<CefBinaryValue> bin = CefBase64Decode(result->GetString("data"));
        if (bin && bin->GetSize()) {
          std::vector<uint8_t> png(bin->GetSize());
          bin->GetData(png.data(), png.size(), 0);
          ok = ClipImage(png);
        }
      }
      report(ok ? "screenshot=ok" : "screenshot=failed");
    });
  } else if (id == "vaultPage" || id == "vaultLink") {
    if (vault::VaultEngine* e = UsableVault()) {
      const bool page = id == "vaultPage";
      e->CreateLink("", page ? t.page_url : t.link_url, page ? t.page_title : t.link_text,
                    [report](const vault::Failure* f, vault::ItemView) {
                      LogFailure("save to Vault", f);
                      report(f ? "vault=failed" : "vault=ok");
                    });
    }
  } else if (id == "stashPage" || id == "stashLink" || id == "stashText") {
    if (vault::VaultEngine* e = UsableVault()) {
      const std::string text = id == "stashPage" ? t.page_url : id == "stashLink" ? t.link_url : t.selection;
      e->StashAddText(text, [report](const vault::Failure* f, vault::StashView) {
        LogFailure("move to Stash", f);
        report(f ? "stash=failed" : "stash=ok");
      });
    }
  } else if (id == "vaultQuote") {
    if (vault::VaultEngine* e = UsableVault()) {
      e->CreateNote("", wheel::QuoteTitle(t.selection), wheel::QuoteNote(t.selection, t.page_title, t.page_url),
                    [report](const vault::Failure* f, vault::ItemView) {
                      LogFailure("save quote", f);
                      report(f ? "quote=failed" : "quote=ok");
                    });
    }
  } else if (id == "vaultImage" || id == "stashImage") {
    const bool stash = id == "stashImage";
    const std::string name = FileNameOf(t.media_url);
    const std::string origin = t.page_url;
    browser->GetHost()->DownloadImage(
        t.media_url, false, 0, false,
        new ImageBytesCallback([stash, name, origin, report](std::vector<uint8_t> png) {
          vault::VaultEngine* e = UsableVault();
          if (png.empty() || !e) return report("image=failed");
          vault::VaultEngine::NativeInput in;
          in.blobs.push_back({name, "image/png", std::move(png)});
          in.origin_url = origin;
          vault::VaultEngine::Target target;
          target.stash = stash;
          report(e->AddNative(in, target, "wheel") > 0 ? "image=queued" : "image=failed");
        }));
  } else if (id == "sendPage" || id == "sendLink") {
    // One device (several: the second ring chose already, wheel_overlay.h submenu).
    const auto& run = id == "sendPage" ? t.send_page : t.send_link;
    if (run) run(0);
  } else if (id == "readingListLink") {
    if (t.reading_list_link) t.reading_list_link();
  } else if (id == "pip" || id == "speed" || id == "copyLinkAtTime") {
    const char* act = id == "pip" ? "pip" : id == "speed" ? "speed" : "time";
    const std::string page_url = t.page_url;
    devtools::Evaluate(browser, alloy_menu::MediaScriptFor(act, /*on=*/true, t.css_x, t.css_y, t.media_url),
                       /*user_gesture=*/true,
                       [act, page_url, report](CefRefPtr<CefValue> value, const std::string& error) {
                         std::string r = value && value->GetType() == VTYPE_STRING ? value->GetString().ToString()
                                                                                    : "error";
                         if (std::string(act) == "time" && r.rfind("time=", 0) == 0) {
                           const std::string link = wheel::LinkAtTime(page_url, std::atof(r.c_str() + 5));
                           if (!link.empty()) ClipText(link);
                         }
                         report(r);
                       });
  } else if (id == "pomodoroToggle" || id == "pomodoroSkip") {
    // The workspace feature picks the timer and hands the action to its page, which applies and saves it; the tab
    // stays where it is (in the background too). core/pomodoro_remote.h.
    const char* command = id == "pomodoroToggle" ? "workspace.pomodoroToggle" : "workspace.pomodoroSkip";
    TabInfo info;
    info.window_id = window_id_;
    info.is_private = is_private_;
    if (const Tab* active = ActiveTab()) info = MakeTabInfo(*active);
    bool done = false;
    Features().ForEach([&](Feature& f) {
      if (!done && f.name() == "workspace") done = f.RunCommand(command, info);
    });
    report(std::string("pomodoro=") + (id == "pomodoroToggle" ? "toggle" : "skip") + (done ? "" : " (no timer)"));
    return;
  } else {
    LOG(WARNING) << "Quick Wheel: no action " << id.substr(0, 40);
    return;
  }
  report(id);
}

#if VEYRA_TEST_HOOKS
// Bridge commands of --veyra-wheel-test (tests/wheel): from the sidebar only.
//   wheel.testSetup {}                 test mode on: posted input only, normal menus recorded and cancelled
//   wheel.testState {}                 the overlay's state, the menus seen, the actions run and their reports
//   wheel.testTabPoint {x, y}          screen DIPs of the active tab's CSS point (x, y)
//   wheel.testMouse {type, x, y}       posts down | move | up | ldown | lup at screen DIPs (Veyra's own window)
//   wheel.testFingers {type, x, y, dx?, dy?}  macOS: a trackpad scroll event (down | move | up | flick | flickEnd |
//                                      wheel) posted to Veyra's own queue at screen DIPs (wheel_platform.h)
//   wheel.testCancel {}                closes the wheel
//   wheel.testPerf {on}                frame timing reports
bool VeyraWindow::HandleWheelTestCommand(const std::string& cmd, CefRefPtr<CefDictionaryValue> args,
                                         CefRefPtr<Callback> callback) {
  CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
  if (!cl->HasSwitch("veyra-wheel-test")) return false;
  auto number = [&](const char* key) {
    if (args->GetType(key) == VTYPE_INT) return static_cast<double>(args->GetInt(key));
    if (args->GetType(key) == VTYPE_DOUBLE) return args->GetDouble(key);
    return 0.0;
  };
  auto reply = [&](CefRefPtr<CefDictionaryValue> d) {
    CefRefPtr<CefValue> v = CefValue::Create();
    v->SetDictionary(d);
    callback->Success(CefWriteJSON(v, JSON_WRITER_DEFAULT));
  };
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  if (cmd == "wheel.testSetup") {
    WheelTest() = WheelTestState();
    WheelTest().active = true;
    wheel::input::SetTestMode(true);
    EnsureWheelInput();
    wheel::Overlay::Get().Prewarm();
    d->SetBool("ok", true);
    reply(d);
    return true;
  }
  if (cmd == "wheel.testState") {
    const wheel::Overlay::TestState s = wheel::Overlay::Get().GetTestState();
    d->SetBool("pageReady", s.page_ready);
    d->SetBool("open", s.open);
    d->SetBool("visible", s.surface_visible);
    d->SetBool("clickMode", s.click_mode);
    d->SetInt("selected", s.selected);
    CefRefPtr<CefListValue> wedges = CefListValue::Create();
    for (const std::string& w : s.wedges) wedges->SetString(wedges->GetSize(), w);
    d->SetList("wedges", wedges);
    CefRefPtr<CefListValue> off = CefListValue::Create();
    for (const std::string& w : s.off) off->SetString(off->GetSize(), w);
    d->SetList("off", off);
    CefRefPtr<CefListValue> labels = CefListValue::Create();
    for (const std::string& w : s.labels) labels->SetString(labels->GetSize(), w);
    d->SetList("labels", labels);
    d->SetDouble("cx", s.cx);
    d->SetDouble("cy", s.cy);
    d->SetDouble("radius", s.radius);
    d->SetDouble("scale", s.scale);
    d->SetInt("surface", s.surface);
    d->SetInt("opens", s.opens);
    d->SetInt("openMs", static_cast<int>(s.last_open_ms));
    d->SetInt("shownMs", static_cast<int>(s.last_shown_ms));
    d->SetInt("paints", s.paints);
    d->SetString("frames", s.frames);
    d->SetString("lastRan", s.last_ran);
    d->SetString("closeReason", s.close_reason);
    d->SetInt("menus", WheelTest().menus);
    d->SetInt("requests", WheelTest().requests);
    d->SetString("context", WheelTest().last_context);
    d->SetString("fingers", wheel::input::FingerStateForTests());
    int finger_events = 0, finger_max_us = 0;
    wheel::input::FingerStatsForTests(&finger_events, &finger_max_us);
    d->SetInt("fingersEvents", finger_events);
    d->SetInt("fingersMaxUs", finger_max_us);
    CefRefPtr<CefListValue> ran = CefListValue::Create();
    for (const std::string& r : WheelTest().ran) ran->SetString(ran->GetSize(), r);
    d->SetList("ran", ran);
    CefRefPtr<CefListValue> reports = CefListValue::Create();
    for (const std::string& r : WheelTest().reports) reports->SetString(reports->GetSize(), r);
    d->SetList("reports", reports);
    CefRefPtr<CefListValue> trace = CefListValue::Create();
    for (const std::string& r : WheelTest().trace) trace->SetString(trace->GetSize(), r);
    d->SetList("trace", trace);
    d->SetInt("windowId", window_id_);
    CefRefPtr<CefListValue> tabs = CefListValue::Create();
    for (const auto& tab : tabs_) {
      CefRefPtr<CefDictionaryValue> t = CefDictionaryValue::Create();
      t->SetInt("id", tab->id);
      t->SetString("url", tab->url);
      t->SetBool("active", tab->id == active_tab_id_);
      t->SetBool("pinned", tab->pinned);
      t->SetBool("muted", tab->muted);
      tabs->SetDictionary(tabs->GetSize(), t);
    }
    d->SetList("tabs", tabs);
    d->SetInt("windows", static_cast<int>(LiveWindows().size()));
    reply(d);
    return true;
  }
  if (cmd == "wheel.testTabPoint") {
    Tab* tab = ActiveTab();
    if (!tab || !tab_area_) {
      callback->Failure(409, "no tab");
      return true;
    }
    const CefRect area = tab_area_->GetBoundsInScreen();
    const double zoom = tab->browser ? std::pow(1.2, tab->browser->GetHost()->GetZoomLevel()) : 1;
    d->SetDouble("x", area.x + number("x") * zoom);
    d->SetDouble("y", area.y + number("y") * zoom);
    d->SetInt("left", area.x);
    d->SetInt("top", area.y);
    d->SetInt("width", area.width);
    d->SetInt("height", area.height);
    reply(d);
    return true;
  }
  if (cmd == "wheel.testMouse") {
    const std::string type = args->GetType("type") == VTYPE_STRING ? args->GetString("type").ToString() : "";
    Tab* tab = ActiveTab();
    CefWindowHandle target = tab && tab->browser ? tab->browser->GetHost()->GetWindowHandle() : kNullWindowHandle;
    if (type == "click") {  // A quick right click: press and release queued together, as a real click arrives.
      wheel::input::PostTestMouse(target, "down", number("x"), number("y"));
      wheel::input::PostTestMouse(target, "up", number("x"), number("y"));
    } else if (type == "drag") {  // A right press and a move to (toX, toY) queued together (a page's right drag).
      wheel::input::PostTestMouse(target, "down", number("x"), number("y"));
      wheel::input::PostTestMouse(target, "move", number("toX"), number("toY"));
    } else {
      wheel::input::PostTestMouse(target, type.c_str(), number("x"), number("y"));
    }
    d->SetBool("ok", true);
    reply(d);
    return true;
  }
  if (cmd == "wheel.testFingers") {
    const std::string type = args->GetType("type") == VTYPE_STRING ? args->GetString("type").ToString() : "";
    Tab* tab = ActiveTab();
    CefWindowHandle target = tab && tab->browser ? tab->browser->GetHost()->GetWindowHandle() : kNullWindowHandle;
    d->SetBool("ok", wheel::input::PostTestFingers(target, type.c_str(), number("x"), number("y"), number("dx"),
                                                    number("dy")));
    reply(d);
    return true;
  }
  if (cmd == "wheel.testCancel") {
    wheel::Overlay::Get().Cancel();
    d->SetBool("ok", true);
    reply(d);
    return true;
  }
  if (cmd == "wheel.testPerf") {
    wheel::Overlay::Get().SetPerfForTests(args->GetType("on") == VTYPE_BOOL && args->GetBool("on"));
    d->SetBool("ok", true);
    reply(d);
    return true;
  }
  if (cmd == "wheel.testFrame") {  // The overlay's last frame (PNG, base64): screenshots without screen capture.
    d->SetString("png", wheel::Overlay::Get().LastFramePngForTests());
    reply(d);
    return true;
  }
  return false;
}

// static
bool VeyraWindow::WheelTestRecordsMenus() {
  if (!WheelTest().active) return false;
  ++WheelTest().menus;
  Trace("menu");
  return true;
}
#endif

}  // namespace veyra
