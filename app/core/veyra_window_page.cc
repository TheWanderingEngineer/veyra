// Page basics of a VeyraWindow (kept out of veyra_window.cc): context menus
// in web pages, links opened in a special way, drops onto the sidebar,
// JavaScript dialogs and (tests only) file dialogs.
//
// What Chromium already does in Veyra's setup (Chrome-style tabs as native
// child windows, CEF 158; checked by --veyra-basics-test,
// app/core/basics_selftest.cc):
//  - its native context menu (keyboard navigable, CTX-004), with working
//    copy/cut/paste/select all, save link / image / page as, copy image /
//    image address / link address, print, inspect (DevTools window),
//    back/forward/reload, QR code, emoji, writing direction and the OS spell
//    checker's suggestions (Windows Spell Checking API, CTX-002);
//  - tab-modal JavaScript dialogs drawn inside the tab, titled with the
//    origin ("<origin> says"), the sidebar and other tabs stay usable;
//    beforeunload dialogs; file choosers;
//  - files dropped onto a page: uploads into drop zones (DND-002), else the
//    file opens; links and images drag out of pages.
// What Veyra adds here: page_basics::AdjustContextMenu (app/core/
// page_basics.h) and the routing below, so every "open link in ..." lands
// in a Veyra window of the right kind, never in a Chrome window, plus the
// "Block dialogs from this page" switch (UI-032) and sidebar drops.
//
// Covers: CTX-001, CTX-002, CTX-004, PRF-005, INC-001, DND-001, DND-002,
// UI-032

#include <chrono>
#include <functional>
#include <string>
#include <vector>

#include "app/core/alloy_menu.h"
#include "app/core/internal_pages.h"
#include "app/core/media_commands.h"
#include "app/core/page_basics.h"
#include "app/core/profile_hub.h"
#include "app/core/url_input.h"
#include "app/core/veyra_window.h"
#include "app/features/privacy/core/privacy_policy.h"
#include "app/features/vault/clipboard.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_ids.h"
#include "include/cef_request_context.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include "veyra_build_config.h"
#if VEYRA_TEST_HOOKS
#include "app/core/basics_selftest.h"
#endif

namespace veyra {

#if VEYRA_TEST_HOOKS
BasicsTestHooks& BasicsTest() {
  static BasicsTestHooks hooks;
  return hooks;
}
#endif

namespace {

using page_basics::MenuModel;

// page_basics::MenuModel over a CefMenuModel.
class CefMenu : public MenuModel {
 public:
  explicit CefMenu(CefRefPtr<CefMenuModel> model) : model_(model) {}
  size_t Count() const override { return model_->GetCount(); }
  int IdAt(size_t i) const override { return model_->GetCommandIdAt(i); }
  Kind KindAt(size_t i) const override {
    switch (model_->GetTypeAt(i)) {
      case MENUITEMTYPE_SEPARATOR: return Kind::kSeparator;
      case MENUITEMTYPE_SUBMENU: return Kind::kSubMenu;
      case MENUITEMTYPE_CHECK: return Kind::kCheck;
      case MENUITEMTYPE_RADIO: return Kind::kRadio;
      default: return Kind::kCommand;
    }
  }
  std::unique_ptr<MenuModel> SubMenuAt(size_t i) override {
    CefRefPtr<CefMenuModel> sub = model_->GetSubMenuAt(i);
    return sub ? std::make_unique<CefMenu>(sub) : nullptr;
  }
  void RemoveAt(size_t i) override { model_->RemoveAt(i); }
  // CEF's Insert*At refuse index == count: append there.
  void InsertItemAt(size_t i, int id, const std::string& label) override {
    if (i >= Count()) {
      model_->AddItem(id, label);
    } else {
      model_->InsertItemAt(i, id, label);
    }
  }
  void InsertSeparatorAt(size_t i) override {
    if (i >= Count()) {
      model_->AddSeparator();
    } else {
      model_->InsertSeparatorAt(i);
    }
  }
  std::unique_ptr<MenuModel> InsertSubMenuAt(size_t i, int id, const std::string& label) override {
    CefRefPtr<CefMenuModel> sub =
        i >= Count() ? model_->AddSubMenu(id, label) : model_->InsertSubMenuAt(i, id, label);
    return sub ? std::make_unique<CefMenu>(sub) : nullptr;
  }
  std::string LabelAt(size_t i) const override { return model_->GetLabelAt(i).ToString(); }
  void SetLabelAt(size_t i, const std::string& label) override { model_->SetLabelAt(i, label); }

 private:
  CefRefPtr<CefMenuModel> model_;
};

#if VEYRA_TEST_HOOKS
// "id|label|flags" lines of |model| (submenus indented), for the test. Flags:
// "disabled" and/or " checked" (a ticked check item: Loop, Show controls).
void DescribeMenu(CefRefPtr<CefMenuModel> model, int depth, std::string* out) {
  for (size_t i = 0; i < model->GetCount(); ++i) {
    out->append(std::string(depth * 2, ' '));
    if (model->GetTypeAt(i) == MENUITEMTYPE_SEPARATOR) {
      out->append("-\n");
      continue;
    }
    out->append(std::to_string(model->GetCommandIdAt(i)) + "|" +
                model->GetLabelAt(i).ToString() + "|" +
                (model->IsEnabledAt(i) ? "" : "disabled") +
                (model->GetTypeAt(i) == MENUITEMTYPE_CHECK && model->IsCheckedAt(i) ? " checked" : "") + "\n");
    if (model->GetTypeAt(i) == MENUITEMTYPE_SUBMENU) {
      if (CefRefPtr<CefMenuModel> sub = model->GetSubMenuAt(i)) DescribeMenu(sub, depth + 1, out);
    }
  }
}

const char* TargetName(page_basics::LinkTarget target) {
  using page_basics::LinkTarget;
  switch (target) {
    case LinkTarget::kForegroundTab: return "foreground-tab";
    case LinkTarget::kBackgroundTab: return "background-tab";
    case LinkTarget::kNewWindow: return "new-window";
    case LinkTarget::kPrivateWindow: return "private-window";
    default: return "default";
  }
}
#endif  // VEYRA_TEST_HOOKS

// How long after a drag entered the sidebar a navigation of the sidebar
// counts as that drop (Chromium navigates on drop; the drag itself can
// take a while).
constexpr int64_t kSidebarDropWindowMs = 120 * 1000;

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

// Alloy-style browsers (every tab on macOS) get CEF's small default menu,
// not Chromium's (alloy_menu.h).
bool IsAlloyStyle(CefRefPtr<CefBrowser> browser) {
  return browser && browser->GetHost()->GetRuntimeStyle() == CEF_RUNTIME_STYLE_ALLOY;
}

// Replaces |model|'s items with |items|.
void FillMenu(CefRefPtr<CefMenuModel> model, const std::vector<alloy_menu::Item>& items) {
  using Kind = alloy_menu::Item::Kind;
  for (const alloy_menu::Item& item : items) {
    switch (item.kind) {
      case Kind::kSeparator:
        model->AddSeparator();
        break;
      case Kind::kSubMenu:
        if (CefRefPtr<CefMenuModel> sub = model->AddSubMenu(item.id, item.label)) FillMenu(sub, item.items);
        break;
      case Kind::kCheck:
        model->AddCheckItem(item.id, item.label);
        model->SetCheckedAt(model->GetCount() - 1, item.checked);
        if (!item.enabled) model->SetEnabledAt(model->GetCount() - 1, false);
        break;
      default:
        model->AddItem(item.id, item.label);
        if (!item.enabled) model->SetEnabledAt(model->GetCount() - 1, false);
        break;
    }
  }
}

alloy_menu::Media MediaOf(CefRefPtr<CefContextMenuParams> params) {
  if (!(params->GetTypeFlags() & CM_TYPEFLAG_MEDIA)) return alloy_menu::Media::kNone;
  switch (params->GetMediaType()) {
    case CM_MEDIATYPE_IMAGE: return alloy_menu::Media::kImage;
    case CM_MEDIATYPE_VIDEO: return alloy_menu::Media::kVideo;
    case CM_MEDIATYPE_AUDIO: return alloy_menu::Media::kAudio;
    default: return alloy_menu::Media::kNone;
  }
}

}  // namespace

// static
void VeyraWindow::ApplyPageDefaults(CefRefPtr<CefRequestContext> context) {
  if (!context) return;
  // CTX-002: spelling is checked by the OS (Windows Spell Checking API,
  // Chromium's default on Windows; Hunspell elsewhere), never by Google's
  // "enhanced spell check", which sends typed text to Google. The menu item
  // that turns it on is removed (page_basics::IsRemovedChromeCommand); this
  // also switches it off in a profile where it was on.
  CefRefPtr<CefValue> no = CefValue::Create();
  no->SetBool(false);
  CefString error;
  if (!context->CanSetPreference("spellcheck.use_spelling_service") ||
      !context->SetPreference("spellcheck.use_spelling_service", no, error)) {
    LOG(ERROR) << "Cannot set spellcheck.use_spelling_service: " << error.ToString();
  }
  // PRIV-021: no hyperlink-auditing pings. Chromium (like Chrome) honors
  // <a ping="...">: a click on such a link also POSTs to every listed address,
  // usually a click tracker on another site. Firefox and Brave send none; the
  // link itself works the same. Checked by tests/privacy/fingerprint_e2e.ps1.
  if (!context->CanSetPreference(privacy::kHyperlinkAuditingPref) ||
      !context->SetPreference(privacy::kHyperlinkAuditingPref, no, error)) {
    LOG(ERROR) << "Cannot set " << privacy::kHyperlinkAuditingPref << ": " << error.ToString();
  }
#if defined(OS_MAC)
  // REL-012: the FedCM API (navigator.credentials.get({identity}), e.g.
  // Google's one-tap "Sign in with Google" on reddit.com) is blocked for
  // Alloy-style tabs (the macOS default; Chrome-style ones with --veyra-chrome-tabs),
  // which have no FedCM account chooser: once the identity provider answered
  // with accounts, Chromium dereferenced the missing chooser and the browser
  // process crashed (0.3.1, EXC_BAD_ACCESS at 0x8 in a posted task). Blocked,
  // the page gets a refusal before anything is fetched, and sites fall back to
  // their normal sign-in page or popup. Chrome-style tabs (ADR-0002 "macOS")
  // have Chromium's chooser, as on Windows: the block stored in the profile
  // by an Alloy-style run is lifted again.
  // Checked by tests/stability/fedcm_cdp.mjs (fedcm_e2e_mac.sh, both styles).
  const bool alloy_tabs = !platform::TabsAreOwnWindows();  // The same for every window (a switch).
  const cef_content_setting_values_t fedcm = context->GetContentSetting(
      "", "", CEF_CONTENT_SETTING_TYPE_FEDERATED_IDENTITY_API);
  if (alloy_tabs && fedcm != CEF_CONTENT_SETTING_VALUE_BLOCK) {
    context->SetContentSetting("", "", CEF_CONTENT_SETTING_TYPE_FEDERATED_IDENTITY_API,
                               CEF_CONTENT_SETTING_VALUE_BLOCK);
  } else if (!alloy_tabs && fedcm == CEF_CONTENT_SETTING_VALUE_BLOCK) {
    context->SetContentSetting("", "", CEF_CONTENT_SETTING_TYPE_FEDERATED_IDENTITY_API,
                               CEF_CONTENT_SETTING_VALUE_DEFAULT);
  }
#endif
}

// ---------------------------------------------------------------------------
// Context menus

void VeyraWindow::OnBeforeContextMenu(CefRefPtr<CefBrowser> browser,
                                      CefRefPtr<CefFrame> frame,
                                      CefRefPtr<CefContextMenuParams> params,
                                      CefRefPtr<CefMenuModel> model) {
  CEF_REQUIRE_UI_THREAD();
  if (VeyraWindow* owner = MovedTabOwner(browser)) {
    return owner->OnBeforeContextMenu(browser, frame, params, model);
  }
  // The sidebar keeps CEF's menu for its text fields (App.svelte suppresses
  // it elsewhere).
  if (IsUiBrowser(browser)) return;
  Tab* tab = FindTabByBrowser(browser);

  page_basics::ContextMenuInput input;
  const int flags = params->GetTypeFlags();
  const std::string link = params->GetLinkUrl().ToString();
  input.has_link = (flags & CM_TYPEFLAG_LINK) && !link.empty();
  input.link_openable = page_basics::IsOpenableLinkUrl(link);
  input.selection = params->GetSelectionText().ToString();
  input.engine_name = page_basics::EngineNameFromTemplate(
      profile_->search_template().empty() ? std::string(kDefaultSearchTemplate)
                                          : profile_->search_template());
  input.in_frame = (flags & CM_TYPEFLAG_FRAME) != 0;
  input.is_private = is_private_;
  // WS-001: "Open link in split view" (a tab that can be split: not pinned).
  input.link_split = tab && !tab->pinned && !tab->closing;
  // PRF-005: the other profiles (every profile from a private window: its
  // links open in a normal window of that profile).
  menu_profiles_.clear();
  for (const profiles::Profile& p : ProfileHub::Get().store().profiles()) {
    if (!is_private_ && p.id == profile_->id()) continue;
    menu_profiles_.push_back({p.id, p.name});
  }
  input.profiles = menu_profiles_;
  // A feature's submenu (SYNC-012 "Send page to device"); never for private
  // windows.
  menu_feature_run_ = nullptr;
  if (tab && !is_private_) {
    const TabInfo info = MakeTabInfo(*tab);
    bool taken = false;
    Features().ForEach([&](Feature& f) {
      PageMenu pm;
      if (taken || !f.PageContextMenu(info, input.has_link && input.link_openable ? link : std::string(), &pm) ||
          pm.label.empty() || pm.items.empty()) {
        return;
      }
      taken = true;
      input.feature_menu_label = pm.label;
      input.feature_menu_items = pm.items;
      menu_feature_run_ = pm.run;
    });
  }
  // Features' selection and page items (TRN-004/006 translation), private
  // windows too: selection items first, then page items
  // (page_basics::FeatureExtraIndex).
  menu_feature_extras_.clear();
  if (tab) {
    const TabInfo info = MakeTabInfo(*tab);
    std::vector<PageMenuItem> items;
    Features().ForEach([&](Feature& f) { f.PageMenuItems(info, input.selection, &items); });
    std::vector<std::function<void()>> page_runs;
    for (PageMenuItem& item : items) {
      if (item.label.empty() || !item.run) continue;
      if (item.for_selection) {
        if (input.selection.empty()) continue;
        input.selection_items.push_back(item.label);
        menu_feature_extras_.push_back(item.run);
      } else {
        input.page_items.push_back(item.label);
        page_runs.push_back(item.run);
      }
    }
    menu_feature_extras_.insert(menu_feature_extras_.end(), page_runs.begin(), page_runs.end());
  }
  // Plain feature items (RL-001 "Add page to reading list"); never for private windows.
  menu_feature_items_.clear();
  if (tab && !is_private_) {
    const TabInfo info = MakeTabInfo(*tab);
    std::vector<PageMenuItem> items;
    Features().ForEach([&](Feature& f) {
      f.PageContextItems(info, input.has_link && input.link_openable ? link : std::string(), &items);
    });
    for (PageMenuItem& item : items) {
      if (item.label.empty() || !item.run) continue;
      if (menu_feature_items_.size() > static_cast<size_t>(page_basics::kCmdFeatureItemLast - page_basics::kCmdFeatureItemFirst)) break;
      input.feature_items.push_back(item.label);
      menu_feature_items_.push_back(std::move(item.run));
    }
  }
  if (tab) {
    auto it = dialog_guards_.find(tab->id);
    if (it != dialog_guards_.end()) {
      input.page_had_dialog = it->second.page_had_dialog();
      input.dialogs_blocked = it->second.blocked();
    }
  }
#if VEYRA_TEST_HOOKS
  BasicsTestHooks& test = BasicsTest();
  if (test.active) {
    test.raw_menu.clear();
    DescribeMenu(model, 0, &test.raw_menu);
  }
#endif
  if (IsAlloyStyle(browser)) {
    // CEF's default menu of Alloy-style tabs has none of Chromium's items
    // that AdjustContextMenu edits: Veyra builds the menu (alloy_menu.h).
    alloy_menu::Input alloy;
    alloy.editable = (flags & CM_TYPEFLAG_EDITABLE) != 0;
    alloy.selection = input.selection;
    alloy.engine_name = input.engine_name;
    alloy.link_url = input.has_link ? link : std::string();
    alloy.media = MediaOf(params);
    alloy.media_url = params->GetSourceUrl().ToString();
    alloy.media_state = media_commands::StateOf(params->GetMediaStateFlags());
    alloy.image_copyable = alloy.media == alloy_menu::Media::kImage && params->HasImageContents() &&
                           alloy_menu::IsCopyableImageUrl(alloy.media_url);
    alloy.can_go_back = browser->CanGoBack();
    alloy.can_go_forward = browser->CanGoForward();
    // CEF sets the frame flag for the main frame too in Alloy-style tabs.
    alloy.in_frame = frame && !frame->IsMain();
    alloy.is_private = input.is_private;
    alloy.profiles = input.profiles;
    alloy.page_had_dialog = input.page_had_dialog;
    alloy.dialogs_blocked = input.dialogs_blocked;
    alloy.feature_menu_label = input.feature_menu_label;
    alloy.feature_menu_items = input.feature_menu_items;
    alloy.feature_items = input.feature_items;
    alloy.selection_items = input.selection_items;
    alloy.page_items = input.page_items;
    alloy.link_split = input.link_split;  // WS-001.
    std::vector<alloy_menu::Item> items;
    if (alloy_menu::Build(alloy, &items)) {
      model->Clear();
      FillMenu(model, items);
    }
  } else {
    CefMenu menu(model);
    page_basics::AdjustContextMenu(menu, input);
  }

#if VEYRA_TEST_HOOKS
  if (test.active) {
    ++test.menus_seen;
    test.last_menu.clear();
    DescribeMenu(model, 0, &test.last_menu);
    test.last_menu_flags = flags;
    test.last_misspelled = params->GetMisspelledWord().ToString();
    std::vector<CefString> suggestions;
    params->GetDictionarySuggestions(suggestions);
    test.last_suggestions.clear();
    for (const CefString& s : suggestions) test.last_suggestions.push_back(s.ToString());
    test.last_spellcheck_enabled = params->IsSpellCheckEnabled();
  }
#endif
}

bool VeyraWindow::RunContextMenu(CefRefPtr<CefBrowser> browser,
                                 CefRefPtr<CefFrame> frame,
                                 CefRefPtr<CefContextMenuParams> params,
                                 CefRefPtr<CefMenuModel> model,
                                 CefRefPtr<CefRunContextMenuCallback> callback) {
  if (VeyraWindow* owner = MovedTabOwner(browser)) {
    return owner->RunContextMenu(browser, frame, params, model, callback);
  }
  // UI-060: a held right button opens the Quick Wheel instead.
  if (MaybeOpenWheel(browser, frame, params)) {
    callback->Cancel();
    return true;
  }
  // Chromium shows its native menu (themed by the OS, keyboard navigable:
  // CTX-004). Only the test picks an item programmatically instead.
#if VEYRA_TEST_HOOKS
  if (!IsUiBrowser(browser) && WheelTestRecordsMenus()) {
    callback->Cancel();
    return true;
  }
  BasicsTestHooks& test = BasicsTest();
  if (!test.active || test.menu_command == 0 || IsUiBrowser(browser)) return false;
  if (test.menu_command > 0 && test.menu_delay_ms > 0) {
    // Items Chromium fills in later (the OS spell checker's suggestions
    // arrive asynchronously).
    CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<CefRunContextMenuCallback> cb, int id) {
                         cb->Continue(id, EVENTFLAG_NONE);
                       }, callback, test.menu_command),
                       test.menu_delay_ms);
  } else if (test.menu_command > 0) {
    callback->Continue(test.menu_command, EVENTFLAG_NONE);
  } else {
    callback->Cancel();
  }
  return true;
#else
  return false;
#endif
}

bool VeyraWindow::OnContextMenuCommand(CefRefPtr<CefBrowser> browser,
                                       CefRefPtr<CefFrame> frame,
                                       CefRefPtr<CefContextMenuParams> params,
                                       int command_id,
                                       EventFlags event_flags) {
  CEF_REQUIRE_UI_THREAD();
  if (VeyraWindow* owner = MovedTabOwner(browser)) {
    return owner->OnContextMenuCommand(browser, frame, params, command_id, event_flags);
  }
  if (IsUiBrowser(browser)) return false;
  Tab* tab = FindTabByBrowser(browser);
  bool handled = true;
  link_preview_menu_ms_ = NowMs();  // WS-001: a menu's "new window" is no Shift+click.
  const std::string link_url = params->GetLinkUrl().ToString();
  const std::string media_url = params->GetSourceUrl().ToString();
  auto note_save_as = [this, &browser](const std::string& url) {
    const int browser_id = browser->GetIdentifier();
    Features().ForEach([browser_id, &url](Feature& f) { f.OnSaveAsCommand(browser_id, url); });
  };
  switch (command_id) {
    // The Alloy-style menu (alloy_menu.h); the same targets as Chromium's
    // own items take in OnOpenURLFromTab.
    case alloy_menu::kOpenLinkInNewTab:
    case alloy_menu::kOpenMediaInNewTab: {
      const std::string& url = command_id == alloy_menu::kOpenLinkInNewTab ? link_url : media_url;
      if (page_basics::IsOpenableLinkUrl(url)) {
#if VEYRA_TEST_HOOKS
        BasicsTest().routed.push_back("background-tab|" + url);
#endif
        // Like Chrome: a background tab, below this one (TAB-010).
        OpenChildTab(tab ? tab->id : 0, url, /*activate=*/false);
      }
      break;
    }
    case page_basics::kCmdOpenLinkInSplit:  // WS-001: the link next to this page.
      if (tab && page_basics::IsOpenableLinkUrl(link_url)) {
#if VEYRA_TEST_HOOKS
        BasicsTest().routed.push_back("split-view|" + link_url);
#endif
        OpenLinkInSplit(tab->id, link_url);
      }
      break;
    case alloy_menu::kOpenLinkInNewWindow:
      if (page_basics::IsOpenableLinkUrl(link_url)) {
#if VEYRA_TEST_HOOKS
        BasicsTest().routed.push_back("new-window|" + link_url);
#endif
        CefPostTask(TID_UI, base::BindOnce([](std::string u, bool priv, int64_t id) { Create({u}, 0, priv, id); },
                                           link_url, is_private_, profile_->id()));
      }
      break;
    case alloy_menu::kOpenLinkInPrivateWindow:
      if (page_basics::IsOpenableLinkUrl(link_url)) {
#if VEYRA_TEST_HOOKS
        BasicsTest().routed.push_back("private-window|" + link_url);
#endif
        OpenUrlInPrivateWindow(link_url);
      }
      break;
    case alloy_menu::kSaveLinkAs:
    case alloy_menu::kSaveMediaAs: {
      const std::string& url = command_id == alloy_menu::kSaveLinkAs ? link_url : media_url;
      if (page_basics::IsOpenableLinkUrl(url)) {
        note_save_as(url);  // DL-002: the download asks where to save.
        browser->GetHost()->StartDownload(url);
      }
      break;
    }
    // DL-002: Chromium's own "Save link / image / video as" (Chrome-style
    // tabs). CEF calls this just before Chromium runs the item, which
    // downloads the link or the media's source next (an image or canvas
    // without an address: its pixels). Veyra's download handler decides the
    // target, so Chromium's own "ask" never happens: the request is
    // remembered and the downloads feature shows the save dialog
    // (app/features/downloads/core/save_as.h).
    case IDC_CONTENT_CONTEXT_SAVELINKAS:
    case IDC_CONTENT_CONTEXT_SAVEIMAGEAS:
    case IDC_CONTENT_CONTEXT_SAVEAVAS:
      note_save_as(command_id == IDC_CONTENT_CONTEXT_SAVELINKAS ? link_url : media_url);
      handled = false;  // Chromium runs the item.
      break;
    case alloy_menu::kCopyLinkAddress:
    case alloy_menu::kCopyMediaAddress: {
      const std::string& url = command_id == alloy_menu::kCopyLinkAddress ? link_url : media_url;
      if (!url.empty()) vault::clipboard::WriteText(url);
      break;
    }
    // Chrome's media player items and Copy Image (media_commands.h).
    case alloy_menu::kMediaLoop:
    case alloy_menu::kMediaShowControls:
    case alloy_menu::kMediaPictureInPicture: {
      std::function<void(const std::string&)> done;
#if VEYRA_TEST_HOOKS
      done = [](const std::string& report) {
        if (BasicsTest().active) BasicsTest().media_reports.push_back(report);
      };
#endif
      media_commands::Run(browser, frame, params, command_id, done);
      break;
    }
    case alloy_menu::kCopyImage: {
      std::function<void(bool)> done;
#if VEYRA_TEST_HOOKS
      done = [](bool ok) {
        if (BasicsTest().active) BasicsTest().media_reports.push_back(ok ? "copy-image=ok" : "copy-image=failed");
      };
#endif
      media_commands::CopyImage(browser, media_url, done);
      break;
    }
    case alloy_menu::kInspect:
      browser->GetHost()->ShowDevTools(CefWindowInfo(), nullptr, CefBrowserSettings(),
                                       CefPoint(params->GetXCoord(), params->GetYCoord()));
      break;
    case page_basics::kCmdSearchSelection: {
      // The profile's default engine (OMN-005), like a search typed into
      // the address field.
      const std::string url = Resolve(params->GetSelectionText().ToString(), /*force_search=*/true);
      if (!url.empty()) NewTab(url, /*activate=*/true);
      break;
    }
    case page_basics::kCmdViewSource:
    case page_basics::kCmdViewFrameSource: {
      const std::string url = (command_id == page_basics::kCmdViewSource ? params->GetPageUrl()
                                                                         : params->GetFrameUrl())
                                  .ToString();
      // Never for internal pages (their source is Veyra's, and tabs may not
      // load veyra:// from web content anyway).
      if (!url.empty() && !IsVeyraUrl(url)) NewTab("view-source:" + url, /*activate=*/true);
      break;
    }
    case page_basics::kCmdBlockDialogs:
    case page_basics::kCmdAllowDialogs:
      if (tab) {
        page_basics::DialogGuard& guard = dialog_guards_[tab->id];
        if (command_id == page_basics::kCmdBlockDialogs) {
          guard.Block();
        } else {
          guard.Allow();
        }
      }
      break;
    default:
      if (const int64_t profile_id =
              page_basics::ProfileForCommand(command_id, menu_profiles_)) {
        OpenUrlInProfile(params->GetLinkUrl().ToString(), profile_id);
      } else if (const int i = page_basics::FeatureItemIndex(command_id);
                 i >= 0 && static_cast<size_t>(i) < menu_feature_items_.size()) {
        // After the menu closed.
        CefPostTask(TID_UI, base::BindOnce([](std::function<void()> run) { run(); },
                                           menu_feature_items_[static_cast<size_t>(i)]));
      } else if (const int k = page_basics::FeatureMenuIndex(command_id);
                 k >= 0 && menu_feature_run_) {
        // After the menu closed.
        CefPostTask(TID_UI, base::BindOnce([](std::function<void(size_t)> run,
                                              size_t index) { run(index); },
                                           menu_feature_run_, static_cast<size_t>(k)));
      } else if (const int extra = page_basics::FeatureExtraIndex(command_id);
                 extra >= 0 && static_cast<size_t>(extra) < menu_feature_extras_.size()) {
        // A feature's selection or page item (TRN-004/006), after the menu closed.
        CefPostTask(TID_UI, base::BindOnce([](std::function<void()> run) { run(); },
                                           menu_feature_extras_[static_cast<size_t>(extra)]));
      } else {
        handled = false;  // Chromium's own item.
      }
      break;
  }
#if VEYRA_TEST_HOOKS
  if (handled) ++BasicsTest().veyra_commands_run;
#endif
  return handled;
}

void VeyraWindow::OpenUrlInProfile(const std::string& url, int64_t profile_id) {
  if (!page_basics::IsOpenableLinkUrl(url)) return;
  // A new tab in the profile's most recent normal window, else a new window
  // of that profile (PRF-002, PRF-005). Posted: the menu is still closing.
  CefPostTask(TID_UI, base::BindOnce(
                          [](std::string target, int64_t id) {
                            BrowserProfile* profile = ProfileHub::Get().Find(id);
                            if (!profile) return;
                            if (VeyraWindow* w = NormalWindowOf(profile)) {
                              w->NewTab(target, /*activate=*/true);
                              if (w->window_) w->window_->Activate();
                            } else {
                              Create({target}, 0, /*is_private=*/false, id);
                            }
                          },
                          url, profile_id));
#if VEYRA_TEST_HOOKS
  BasicsTest().routed.push_back("profile:" + std::to_string(profile_id) + "|" + url);
#endif
}

void VeyraWindow::OpenUrlInPrivateWindow(const std::string& url) {
  // The most recently active private window of this profile, else a new one
  // (INC-001: the page never touches a normal window).
  CefPostTask(TID_UI, base::BindOnce(
                          [](std::string target, int64_t profile_id) {
                            VeyraWindow* best = nullptr;
                            for (VeyraWindow* w : LiveWindows()) {
                              if (!w->is_private_ || !w->window_ || w->closing_ ||
                                  w->profile_->id() != profile_id) {
                                continue;
                              }
                              if (!best || w->last_active_seq_ > best->last_active_seq_) best = w;
                            }
                            if (best) {
                              best->NewTab(target, /*activate=*/true);
                              best->window_->Activate();
                            } else {
                              Create({target}, 0, /*is_private=*/true, profile_id);
                            }
                          },
                          url, profile_->id()));
}

bool VeyraWindow::OnOpenURLFromTab(CefRefPtr<CefBrowser> browser,
                                   CefRefPtr<CefFrame> frame,
                                   const CefString& target_url,
                                   CefRequestHandler::WindowOpenDisposition target_disposition,
                                   bool user_gesture) {
  CEF_REQUIRE_UI_THREAD();
  if (VeyraWindow* owner = MovedTabOwner(browser)) {
    return owner->OnOpenURLFromTab(browser, frame, target_url, target_disposition, user_gesture);
  }
  const std::string url = target_url.ToString();
  if (IsUiBrowser(browser)) {
    // DND-001: a link or file dropped onto the sidebar (Chromium navigates
    // the drop target to it). The sidebar never navigates to web pages on
    // its own, so only right after a drag entered it.
    const bool dropped = sidebar_drag_entered_ms_ != 0 &&
                         NowMs() - sidebar_drag_entered_ms_ < kSidebarDropWindowMs;
    if (dropped && page_basics::IsOpenableLinkUrl(url)) {
      sidebar_drag_entered_ms_ = 0;
      NewTab(url, /*activate=*/true);
#if VEYRA_TEST_HOOKS
      BasicsTest().routed.push_back("sidebar-drop|" + url);
#endif
    }
    return true;  // The sidebar itself only ever shows veyra://ui.
  }
  const page_basics::LinkTarget target = page_basics::RouteDisposition(
      static_cast<page_basics::Disposition>(target_disposition));
  if (target == page_basics::LinkTarget::kDefault || url.empty()) return false;
  // Web content never opens internal pages (SEC-006); OnBeforeBrowse would
  // block them in the new tab anyway.
  if (IsVeyraUrl(url)) return true;
#if VEYRA_TEST_HOOKS
  BasicsTest().routed.push_back(std::string(TargetName(target)) + "|" + url);
#endif
  using page_basics::LinkTarget;
  // WS-001: Chromium's own "split view" disposition opens the link next to its page; Shift+click (a new
  // window) opens the link preview while the setting says so (tabs.linkPreview, default "shift").
  if (const Tab* from = FindTabByBrowser(browser); from && user_gesture) {
    if (static_cast<page_basics::Disposition>(target_disposition) == page_basics::Disposition::kNewSplitView &&
        OpenLinkInSplit(from->id, url)) {
      return true;
    }
    if (target == LinkTarget::kNewWindow && LinkPreviewMode() == "shift" &&
        NowMs() - link_preview_menu_ms_ > 1000 && OpenLinkPreview(from->id, url)) {
      return true;
    }
  }
  // SEC-023: the Shields pop-up guard (a page script can ask for a new tab
  // this way too; real middle / modifier clicks on links pass).
  if (const Tab* opener = FindTabByBrowser(browser);
      opener && !opener->closing && target != LinkTarget::kPrivateWindow) {
    const TabInfo info = MakeTabInfo(*opener);
    bool blocked = false;
    std::string instead;
    NotifyFeatures([&](Feature& f) {
      if (!blocked) blocked = f.BlockPopup(info, frame, url, user_gesture, &instead);
    });
    if (blocked) return true;
  }
  switch (target) {
    case LinkTarget::kForegroundTab:
    case LinkTarget::kBackgroundTab:
      // Without this Chromium opens a Chrome window of its own (adopted as
      // a tab afterwards by veyra_app.cc's AdoptingClient, with a flash).
      // Below the page it came from (TAB-010).
      if (const Tab* from = FindTabByBrowser(browser)) {
        OpenChildTab(from->id, url, target == LinkTarget::kForegroundTab);
      } else {
        NewTab(url, target == LinkTarget::kForegroundTab);
      }
      break;
    case LinkTarget::kNewWindow:
      CefPostTask(TID_UI, base::BindOnce(
                              [](std::string u, bool priv, int64_t id) {
                                Create({u}, 0, priv, id);
                              },
                              url, is_private_, profile_->id()));
      break;
    case LinkTarget::kPrivateWindow:
      OpenUrlInPrivateWindow(url);
      break;
    default:
      return false;
  }
  return true;
}

bool VeyraWindow::OnDragEnter(CefRefPtr<CefBrowser> browser,
                              CefRefPtr<CefDragData> drag_data,
                              CefDragHandler::DragOperationsMask mask) {
  const bool sidebar = IsUiBrowser(browser);
  if (sidebar) {
    sidebar_drag_entered_ms_ = NowMs();
#if VEYRA_TEST_HOOKS
    ++BasicsTest().sidebar_drag_enters;
#endif
  }
  // Veyra Vault / Stash drops by path (VAULT_SPEC 11.6): features may keep the drag data.
  if (browser && drag_data) {
    const int browser_id = browser->GetIdentifier();
    NotifyFeatures([&](Feature& f) { f.OnDragEnter(window_id_, browser_id, sidebar, drag_data); });
  }
  return false;  // Chromium's handling (pages get their drop events).
}

// ---------------------------------------------------------------------------
// JavaScript dialogs (UI-032)

bool VeyraWindow::OnJSDialog(CefRefPtr<CefBrowser> browser,
                             const CefString& origin_url,
                             JSDialogType dialog_type,
                             const CefString& message_text,
                             const CefString& default_prompt_text,
                             CefRefPtr<CefJSDialogCallback> callback,
                             bool& suppress_message) {
  if (VeyraWindow* owner = MovedTabOwner(browser)) {
    return owner->OnJSDialog(browser, origin_url, dialog_type, message_text,
                             default_prompt_text, callback, suppress_message);
  }
#if VEYRA_TEST_HOOKS
  BasicsTestHooks& test = BasicsTest();
  ++test.js_dialogs;
  test.last_dialog_origin = origin_url.ToString();
#endif
  if (Tab* tab = FindTabByBrowser(browser)) {
    if (dialog_guards_[tab->id].ShouldSuppress()) {
      // CEF's way to drop it: the page sees alert() return at once,
      // confirm() false, prompt() null (and Chromium's abuse heuristics see
      // a suppressed dialog).
      suppress_message = true;
#if VEYRA_TEST_HOOKS
      ++test.js_dialogs_suppressed;
#endif
      return false;
    }
  }
#if VEYRA_TEST_HOOKS
  if (test.active && test.auto_answer_dialogs) {
    callback->Continue(true, CefString());  // The test's "OK".
    return true;
  }
#endif
  // Chromium's tab-modal dialog: drawn inside the tab (never over the
  // sidebar or the title strip, so it cannot pass for browser UI), titled
  // "<origin> says"; other tabs and the sidebar stay usable.
  return false;
}

bool VeyraWindow::OnBeforeUnloadDialog(CefRefPtr<CefBrowser> browser,
                                       const CefString& message_text,
                                       bool is_reload,
                                       CefRefPtr<CefJSDialogCallback> callback) {
#if VEYRA_TEST_HOOKS
  ++BasicsTest().before_unload_dialogs;
  if (BasicsTest().active && BasicsTest().auto_leave_unload) {
    callback->Continue(true, CefString());  // The test's "Leave".
    return true;
  }
#endif
  return false;  // Chromium's own "Leave site?" dialog.
}

void VeyraWindow::OnDialogClosed(CefRefPtr<CefBrowser> browser) {
#if VEYRA_TEST_HOOKS
  ++BasicsTest().dialogs_closed;
#endif
}

void VeyraWindow::NotePageOrigin(int tab_id, const std::string& url) {
  // UI-032: a block lasts while the tab stays on the origin.
  auto it = dialog_guards_.find(tab_id);
  const std::string origin = page_basics::OriginOf(url);
  if (it != dialog_guards_.end()) {
    it->second.OnNavigated(origin);
  } else if (!origin.empty()) {
    dialog_guards_[tab_id].OnNavigated(origin);
  }
}

bool VeyraWindow::ToggleDialogBlockForActiveTab() {
  Tab* tab = ActiveTab();
  if (!tab || !tab->browser) return false;
  page_basics::DialogGuard& guard = dialog_guards_[tab->id];
  if (guard.blocked()) {
    guard.Allow();
  } else {
    guard.Block();
  }
  return true;
}

bool VeyraWindow::AreDialogsBlocked(int tab_id) const {
  auto it = dialog_guards_.find(tab_id);
  return it != dialog_guards_.end() && it->second.blocked();
}

// ---------------------------------------------------------------------------
// File dialogs: tests only

CefRefPtr<CefDialogHandler> VeyraWindow::GetDialogHandler() {
  // Chromium's native file dialogs in normal use; the test records and
  // answers them (cancel, or BasicsTestHooks::file_dialog_answer) so no
  // dialog waits for a click.
#if VEYRA_TEST_HOOKS
  return BasicsTest().active ? this : nullptr;
#else
  return nullptr;
#endif
}

bool VeyraWindow::OnFileDialog(CefRefPtr<CefBrowser> browser,
                               FileDialogMode mode,
                               const CefString& title,
                               const CefString& default_file_path,
                               const std::vector<CefString>& accept_filters,
                               const std::vector<CefString>& accept_extensions,
                               const std::vector<CefString>& accept_descriptions,
                               CefRefPtr<CefFileDialogCallback> callback) {
#if VEYRA_TEST_HOOKS
  if (!BasicsTest().active) return false;
  BasicsTest().file_dialogs.push_back(std::to_string(mode) + "|" +
                                      default_file_path.ToString());
  if (!BasicsTest().file_dialog_answer.empty()) {
    callback->Continue({CefString(BasicsTest().file_dialog_answer)});
  } else {
    callback->Cancel();
  }
  return true;
#else
  return false;
#endif
}

}  // namespace veyra
