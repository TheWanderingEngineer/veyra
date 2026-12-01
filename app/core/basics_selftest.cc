// --veyra-basics-test=<fixture base URL>: end-to-end check of the page basics
// (a VeyraWindow member, kept out of veyra_window.cc). With
// --veyra-basics-demo=<menu-link|menu-image|menu-thumb|menu-video|
// menu-selection|menu-editable|menu-page|dialog>[,dark|light] it only shows
// that menu (natively) or
// dialog and holds it for screenshots.
//
// Covers: CTX-001, CTX-002, CTX-004 (native menu), PRF-005, INC-001,
// DND-001, DND-002, UI-032, UI-030 (permission path only), TAB-007,
// DL-002 (save link / image / video as asks where to save)
//
// The fixture (tests/basics/basics_server.js, started by
// tests/basics/basics_e2e.ps1) serves the pages on 127.0.0.1; the profile's
// search engine points at it, so nothing leaves the machine. Nothing here
// sends OS input: right-clicks are DevTools Input.dispatchMouseEvent calls
// on the tab's own renderer (they reach Chromium's real context-menu code
// and CefContextMenuHandler), menus are not shown but their item is picked
// through the CEF callback, drops call the OLE drop target Chromium
// registered for its own window (app/platform/page_test.h), and file /
// permission dialogs are answered by the handlers (basics_selftest.h).
//
// Steps:
//   1. Context menus for a link, an image, a selection, a misspelled word in
//      a text field and the page: Chromium's items Veyra keeps, the ones it
//      removes, Veyra's own (profile submenu, engine search, view source)
//      and the OS spell checker's suggestions. 1b: a thumbnail (a link
//      around an image), a <video controls> (a short WebM the fixture page
//      records first) and a link around a video: every link / image / video
//      item there and enabled; "Copy link / video address" put the address
//      on the clipboard (the user's text is put back), "Open link / video in
//      new tab" open background tabs of this window, loop, controls and
//      picture in picture switch, "Save video as" asks where (the dialog is
//      answered by the test) and saves it there.
//      1c. DL-002: "Save link as" asks (the test's answer is saved and
//      listed), the next one proposes the folder chosen before and, when
//      cancelled, leaves no download behind (list, memory); "Save image as"
//      asks; an ordinary attachment download with downloads.askWhere off
//      saves without a dialog.
//   2. Every "open ..." item: a background tab of this window, a new normal
//      window, a private window, a window of the other profile, the image,
//      a search with the profile's engine, view-source:, and no stray
//      Chromium window on the way; "Save as" asks for a file; Inspect opens
//      DevTools.
//   3. Spell check settings: OS checker on, Google's service off.
//   4. JavaScript dialogs: Chromium's dialog is tab-modal (no new top-level
//      window; a new tab, tab switching and the sidebar keep working while
//      it is open), "Block dialogs from this page" suppresses alert() and
//      confirm(), another site lifts the block; beforeunload reaches
//      Chromium's dialog path.
//   5. Notifications: the API exists and the permission request reaches
//      Chromium's prompt path (answered "deny": nothing is ever shown).
//   6. Drops: a file onto a page opens it in a tab, a file onto a drop zone
//      is uploaded into the page (DND-002), a link, plain text and a file
//      dropped onto the sidebar open tabs (text searches).
//   7. Tab overflow: 100 tabs, the list scrolls, the active tab is scrolled
//      into view on activation and on Ctrl+Tab; scroll frame times logged.
// "BASICSTEST RESULT PASS|FAIL" in the debug log; exit code 0 only on pass.

#include <algorithm>
#include <filesystem>
#include <functional>
#include <set>
#include <string>
#include <vector>

#include "app/core/basics_selftest.h"
#include "app/core/page_basics.h"
#include "app/core/profile_hub.h"
#include "app/core/veyra_app.h"
#include "app/core/veyra_window.h"
#include "app/features/downloads/downloads_feature.h"
#include "app/features/vault/clipboard.h"
#include "app/platform/page_test.h"
#include "app/services/prefs/prefs.h"
#include "app/services/util/utf8_path.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_ids.h"
#include "include/cef_command_line.h"
#include "include/cef_devtools_message_observer.h"
#include "include/cef_parser.h"
#include "include/cef_request_context.h"
#include "include/wrapper/cef_closure_task.h"

namespace veyra {
namespace {

constexpr char kTestSwitch[] = "veyra-basics-test";
constexpr char kDemoSwitch[] = "veyra-basics-demo";
constexpr char kFileSwitch[] = "veyra-basics-file";  // A .html file to drop.

// Positions on the fixture's menu page (CSS px, tests/basics/basics_server.js).
constexpr int kLinkX = 60, kLinkY = 30;
constexpr int kImageX = 50, kImageY = 110;
constexpr int kTextX = 60, kTextY = 185;
constexpr int kWordX = 45, kWordY = 245;  // First word of the text field.
constexpr int kFieldEmptyX = 380, kFieldEmptyY = 280;  // Its empty part.
constexpr int kPageX = 700, kPageY = 500;
// A link around an image (a video thumbnail), a <video controls>, a link
// around a <video>.
constexpr int kThumbX = 50, kThumbY = 350;
constexpr int kVideoX = 100, kVideoY = 440;
constexpr int kVideoLinkX = 300, kVideoLinkY = 440;
constexpr char kVideoStateJs[] =
    "(()=>{const v=document.getElementById('video');return 'loop='+v.loop+' controls='+v.controls+"
    "' pip='+(document.pictureInPictureElement===v)+' ready='+v.readyState+' video='+v.videoWidth;})()";

constexpr char kSelectTextJs[] =
    "(()=>{const r=document.createRange();r.selectNodeContents(document.getElementById('text'));"
    "const s=getSelection();s.removeAllRanges();s.addRange(r);return s.toString();})()";

struct BasicsState {
  bool ok = true;
  std::string base;
  int polls = 0;
  int first_tab = 0;
  size_t windows_before = 0;
  size_t tabs_before = 0;
  size_t routed_before = 0;
  size_t top_level_before = 0;
  int count_before = 0;
  std::string eval_result;
  bool eval_done = false;
  std::unique_ptr<platform::SimulatedDrag> drag;
  std::vector<int> overflow_ids;
  bool video_menu_ok = false;     // The video menu had every item, enabled.
  std::string clipboard_before;   // Restored after the copy checks.
  // Save as (DL-002).
  size_t dialogs_before = 0;
  size_t entries_before = 0;
  std::string reply;              // Last bridge reply (downloads.list).
};

BasicsState& State() {
  static BasicsState state;
  return state;
}

// Keeps a bridge reply for the next step.
class ReplyCatcher : public CefMessageRouterBrowserSide::Callback {
 public:
  void Success(const CefString& response) override { State().reply = response.ToString(); }
  void Success(const void*, size_t) override {}
  void Failure(int error_code, const CefString&) override {
    State().reply = "error " + std::to_string(error_code);
  }

 private:
  IMPLEMENT_REFCOUNTING(ReplyCatcher);
};

// One downloads.list row: "<state>|<path>|<url>".
std::vector<std::string> ListedDownloads(const std::string& reply) {
  std::vector<std::string> out;
  CefRefPtr<CefValue> v = CefParseJSON(reply, JSON_PARSER_RFC);
  if (!v || v->GetType() != VTYPE_DICTIONARY) return out;
  CefRefPtr<CefListValue> items = v->GetDictionary()->GetList("items");
  for (size_t i = 0; items && i < items->GetSize(); ++i) {
    CefRefPtr<CefDictionaryValue> e = items->GetDictionary(i);
    if (!e) continue;
    out.push_back(e->GetString("state").ToString() + "|" + e->GetString("path").ToString() + "|" +
                  e->GetString("url").ToString());
  }
  return out;
}

// Case and separators folded, for comparing paths.
std::string FoldPath(std::string s) {
  for (char& c : s) {
    if (c == '\\') c = '/';
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return s;
}

// |dir|/|name| with the platform's separator.
std::string JoinPath(const std::string& dir, const std::string& name) {
  return PathToUtf8(PathFromUtf8(dir) / PathFromUtf8(name));
}

bool FileExists(const std::string& path) {
  std::error_code ec;
  return std::filesystem::exists(PathFromUtf8(path), ec);
}

void Check(const char* what, bool ok, const std::string& detail = {}) {
  LOG(WARNING) << "BASICSTEST " << what << (ok ? " PASS" : " FAIL")
               << (detail.empty() ? "" : " ") << detail;
  if (!ok) State().ok = false;
}

// One DevTools protocol call on |browser|; |done| gets the result (or null).
class DevToolsCall : public CefDevToolsMessageObserver {
 public:
  using Done = std::function<void(CefRefPtr<CefDictionaryValue> result)>;
  static void Run(CefRefPtr<CefBrowser> browser, const std::string& method,
                  CefRefPtr<CefDictionaryValue> params, Done done) {
    if (!browser) {
      if (done) done(nullptr);
      return;
    }
    CefRefPtr<DevToolsCall> call = new DevToolsCall(std::move(done));
    call->registration_ = browser->GetHost()->AddDevToolsMessageObserver(call);
    call->id_ = browser->GetHost()->ExecuteDevToolsMethod(0, method, params);
    if (call->id_ == 0) call->Finish(nullptr);
  }
  void OnDevToolsMethodResult(CefRefPtr<CefBrowser> browser, int message_id, bool success,
                              const void* result, size_t result_size) override {
    if (message_id != id_) return;
    CefRefPtr<CefDictionaryValue> dict;
    if (success && result && result_size > 0) {
      CefRefPtr<CefValue> v = CefParseJSON(result, result_size, JSON_PARSER_RFC);
      if (v && v->GetType() == VTYPE_DICTIONARY) dict = v->GetDictionary();
    }
    // Not from inside the observer call (the registration goes away).
    CefPostTask(TID_UI, base::BindOnce(
                            [](CefRefPtr<DevToolsCall> self, CefRefPtr<CefDictionaryValue> d) {
                              self->Finish(d);
                            },
                            CefRefPtr<DevToolsCall>(this), dict));
  }

 private:
  explicit DevToolsCall(Done done) : done_(std::move(done)) {}
  void Finish(CefRefPtr<CefDictionaryValue> result) {
    registration_ = nullptr;
    if (!done_) return;
    Done done = std::move(done_);
    done_ = nullptr;
    done(result);
  }
  Done done_;
  int id_ = 0;
  CefRefPtr<CefRegistration> registration_;
  IMPLEMENT_REFCOUNTING(DevToolsCall);
};

// A right click at CSS px (x, y) of the page, through the renderer's own
// input path (Chromium then asks CefContextMenuHandler).
void RightClick(CefRefPtr<CefBrowser> browser, int x, int y) {
  for (const char* type : {"mouseMoved", "mousePressed", "mouseReleased"}) {
    CefRefPtr<CefDictionaryValue> p = CefDictionaryValue::Create();
    p->SetString("type", type);
    p->SetDouble("x", x);
    p->SetDouble("y", y);
    if (std::string(type) != "mouseMoved") {
      p->SetString("button", "right");
      p->SetInt("buttons", 2);
      p->SetInt("clickCount", 1);
    }
    DevToolsCall::Run(browser, "Input.dispatchMouseEvent", p, nullptr);
  }
}

// Evaluates |js| (awaiting promises, as a user gesture) and stores the
// JSON of its value in State().eval_result.
void Eval(CefRefPtr<CefBrowser> browser, const std::string& js) {
  State().eval_done = false;
  State().eval_result.clear();
  CefRefPtr<CefDictionaryValue> p = CefDictionaryValue::Create();
  p->SetString("expression", js);
  p->SetBool("returnByValue", true);
  p->SetBool("awaitPromise", true);
  p->SetBool("userGesture", true);
  DevToolsCall::Run(browser, "Runtime.evaluate", p, [](CefRefPtr<CefDictionaryValue> r) {
    std::string out;
    if (r && r->GetType("result") == VTYPE_DICTIONARY) {
      CefRefPtr<CefDictionaryValue> res = r->GetDictionary("result");
      if (res->HasKey("value")) {
        out = CefWriteJSON(res->GetValue("value"), JSON_WRITER_DEFAULT).ToString();
      } else {
        out = "undefined";
      }
    }
    State().eval_result = out;
    State().eval_done = true;
  });
}

void InsertText(CefRefPtr<CefBrowser> browser, const std::string& text) {
  CefRefPtr<CefDictionaryValue> p = CefDictionaryValue::Create();
  p->SetString("text", text);
  DevToolsCall::Run(browser, "Input.insertText", p, nullptr);
}

bool MenuHas(int id) {
  const std::string& menu = BasicsTest().last_menu;
  const std::string needle = std::to_string(id) + "|";
  size_t pos = 0;
  while ((pos = menu.find(needle, pos)) != std::string::npos) {
    if (pos == 0 || menu[pos - 1] == '\n' || menu[pos - 1] == ' ') return true;
    pos += needle.size();
  }
  return false;
}

// The flags field of the item's line ("disabled", " checked"), or
// "missing".
std::string MenuFlags(int id) {
  const std::string& menu = BasicsTest().last_menu;
  const std::string needle = std::to_string(id) + "|";
  size_t pos = 0;
  while ((pos = menu.find(needle, pos)) != std::string::npos) {
    if (pos == 0 || menu[pos - 1] == '\n' || menu[pos - 1] == ' ') {
      const size_t end = menu.find('\n', pos);
      const std::string line = menu.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
      return line.substr(line.rfind('|') + 1);
    }
    pos += needle.size();
  }
  return "missing";
}

// The item is in the menu and not greyed out.
bool MenuEnabled(int id) {
  const std::string flags = MenuFlags(id);
  return flags != "missing" && flags.find("disabled") == std::string::npos;
}

bool MenuChecked(int id) { return MenuFlags(id).find("checked") != std::string::npos; }

std::string MenuLabel(int id) {
  const std::string& menu = BasicsTest().last_menu;
  const std::string needle = std::to_string(id) + "|";
  size_t pos = menu.find(needle);
  if (pos == std::string::npos) return {};
  pos += needle.size();
  return menu.substr(pos, menu.find('|', pos) - pos);
}

std::string OneLine(std::string s) {
  std::replace(s.begin(), s.end(), '\n', ';');
  return s;
}

size_t VisibleTopLevelWindows() {
  size_t n = 0;
  for (const auto& w : platform::ListOwnTopLevelWindows()) n += w.visible ? 1 : 0;
  return n;
}

bool Contains(const std::string& s, const std::string& part) {
  return s.find(part) != std::string::npos;
}

}  // namespace

void VeyraWindow::RunBasicsTestStep(int step) {
  if (!window_ || closing_) return;
  BasicsState& t = State();
  BasicsTestHooks& hooks = BasicsTest();
  CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
  auto next = [this](int s, int delay_ms) {
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::RunBasicsTestStep,
                                      CefRefPtr<VeyraWindow>(this), s),
                       delay_ms);
  };
  auto total_tabs = []() {
    size_t n = 0;
    for (VeyraWindow* w : LiveWindows()) n += w->tabs_.size();
    return n;
  };
  auto window_with = [](const std::string& url) -> VeyraWindow* {
    for (VeyraWindow* w : LiveWindows()) {
      for (const auto& tab : w->tabs_) {
        if (tab->url == url || tab->created_url == url) return w;
      }
    }
    return nullptr;
  };
  Tab* first = FindTabById(t.first_tab);
  CefRefPtr<CefBrowser> page = first ? first->browser : nullptr;
  // Opens a context menu at (x, y) of the menu page; the next step sees it.
  auto menu = [&](int x, int y, int command) {
    hooks.last_menu.clear();
    hooks.menu_command = command;
    t.windows_before = LiveWindows().size();
    t.tabs_before = total_tabs();
    t.routed_before = hooks.routed.size();
    if (first && first->id != active_tab_id_) ActivateTab(first->id);
    RightClick(page, x, y);
  };
  // Save as (DL-002): the run's download folder, the file dialogs requested
  // since |dialogs_before|, the downloads feature's entries and list.
  const std::string dl_dir = cl->GetSwitchValue("veyra-download-dir").ToString();
  auto dialog_requested = [&]() { return hooks.file_dialogs.size() == t.dialogs_before + 1; };
  auto last_dialog = [&]() { return hooks.file_dialogs.empty() ? std::string() : hooks.file_dialogs.back(); };
  auto download_entries = [this]() -> size_t {
    Feature* f = Features().FindForCommand("downloads.list");
    return f && f->name() == "downloads" ? static_cast<DownloadsFeature*>(f)->EntryCountForTest() : 0;
  };
  auto list_downloads = [this, &t]() {
    t.reply.clear();
    Feature* f = Features().FindForCommand("downloads.list");
    if (!f) return;
    BridgeRequest req;
    req.cmd = "downloads.list";
    req.args = CefDictionaryValue::Create();
    req.page_host = "downloads";
    f->HandleCommand(req, new ReplyCatcher());
  };
  auto routed_since = [&](const std::string& prefix) {
    for (size_t i = t.routed_before; i < hooks.routed.size(); ++i) {
      if (hooks.routed[i].rfind(prefix, 0) == 0) return hooks.routed[i];
    }
    return std::string();
  };
  auto back_to_menu_page = [&]() {
    if (first && first->id != active_tab_id_) ActivateTab(first->id);
    if (page && !Contains(first->url, "/menu")) page->GetMainFrame()->LoadURL(t.base + "menu");
  };
  // A drop onto |root| at its client point |client_px|; |done_step| runs
  // after it.
  auto begin_drop = [&](CefWindowHandle root, const platform::DropPayload& payload,
                        const CefPoint& client_px) {
    t.tabs_before = tabs_.size();
    t.routed_before = hooks.routed.size();
    t.drag = platform::SimulatedDrag::Begin(root, payload,
                                            platform::ClientToScreenPx(root, client_px));
    t.polls = 0;
  };
  auto sidebar_point = [this]() {
    const float scale = DeviceScale();
    return CefPoint(static_cast<int>(120 * scale), static_cast<int>(420 * scale));
  };

  switch (step) {
    // ---------------------------------------------------------- Setup ---
    case 0: {
      hooks.active = true;
      t.base = cl->GetSwitchValue(kTestSwitch).ToString();
      // The profile's engine is the fixture (nothing reaches a real one).
      profile_->host().SetSearchTemplate(t.base + "search?q={q}");
      Tab* tab = ActiveTab();
      if (!tab || !tab->browser) {
        Check("setup", false, "no tab");
        next(900, 0);
        return;
      }
      t.first_tab = tab->id;
      if (cl->HasSwitch(kDemoSwitch)) {
        const std::string demo = cl->GetSwitchValue(kDemoSwitch).ToString();
        if (Contains(demo, "dark")) profile_->prefs().Set("appearance.theme", std::string("dark"));
        if (Contains(demo, "light")) profile_->prefs().Set("appearance.theme", std::string("light"));
      }
      // First the menu page's video (recorded by the fixture page, about 2 s).
      tab->browser->GetMainFrame()->LoadURL(t.base + "make-video");
      t.polls = 0;
      next(16, 1500);
      return;
    }
    case 16: {
      const std::string title = first ? first->title : std::string();
      if (!Contains(title, "VIDEO ") && ++t.polls < 20) {
        next(16, 500);
        return;
      }
      t.polls = 0;
      Check("video-recorded", Contains(title, "VIDEO READY"), title);
      if (page) page->GetMainFrame()->LoadURL(t.base + "menu");
      next(cl->HasSwitch(kDemoSwitch) ? 200 : 1, 2500);
      return;
    }

    // ------------------------------------------------- 1. Menu contents ---
    case 1:
      menu(kLinkX, kLinkY, -1);
      next(2, 1500);
      return;
    case 2: {
      const bool other_profile = ProfileHub::Get().store().profiles().size() > 1;
      Check("menu-link-chrome-items",
            MenuHas(IDC_CONTENT_CONTEXT_OPENLINKNEWTAB) && MenuHas(IDC_CONTENT_CONTEXT_OPENLINKNEWWINDOW) &&
                MenuHas(IDC_CONTENT_CONTEXT_COPYLINKLOCATION) && MenuHas(IDC_CONTENT_CONTEXT_SAVELINKAS),
            OneLine(hooks.last_menu));
      Check("menu-link-private", Contains(MenuLabel(IDC_CONTENT_CONTEXT_OPENLINKOFFTHERECORD), "private"),
            MenuLabel(IDC_CONTENT_CONTEXT_OPENLINKOFFTHERECORD));
      Check("menu-link-profiles",
            !other_profile || (MenuHas(page_basics::kCmdOpenLinkInProfile) &&
                               MenuHas(page_basics::kCmdOpenLinkInProfileFirst)),
            other_profile ? "submenu expected" : "single profile");
      Check("menu-link-no-chrome-profiles", !MenuHas(IDC_CONTENT_CONTEXT_OPENLINKINPROFILE));
      menu(kImageX, kImageY, -1);
      next(3, 1500);
      return;
    }
    case 3:
      Check("menu-image",
            MenuHas(IDC_CONTENT_CONTEXT_OPENIMAGENEWTAB) && MenuHas(IDC_CONTENT_CONTEXT_SAVEIMAGEAS) &&
                MenuHas(IDC_CONTENT_CONTEXT_COPYIMAGE) && MenuHas(IDC_CONTENT_CONTEXT_COPYIMAGELOCATION) &&
                !MenuHas(IDC_CONTENT_CONTEXT_SEARCHLENSFORIMAGE) &&
                !MenuHas(IDC_CONTENT_CONTEXT_SEARCHWEBFORIMAGE),
            OneLine(hooks.last_menu));
      Eval(page, kSelectTextJs);
      next(4, 600);
      return;
    case 4:
      menu(kTextX, kTextY, -1);
      next(5, 1500);
      return;
    case 5:
      Check("menu-selection",
            MenuHas(IDC_CONTENT_CONTEXT_COPY) && MenuHas(page_basics::kCmdSearchSelection) &&
                !MenuHas(IDC_CONTENT_CONTEXT_SEARCHWEBFOR) &&
                Contains(MenuLabel(page_basics::kCmdSearchSelection), "veyraselection") &&
                Contains(MenuLabel(page_basics::kCmdSearchSelection), "127.0.0.1"),
            MenuLabel(page_basics::kCmdSearchSelection));
      // Misspelled words: typed like a user types (the OS checker marks
      // typed text).
      Eval(page, "(()=>{const t=document.getElementById('area');t.value='';t.focus();return 1;})()");
      next(6, 600);
      return;
    case 6:
      if (page) page->GetHost()->SetFocus(true);  // Typing needs the focused page.
      InsertText(page, "wrongg speling heere ");
      next(7, 3000);
      return;
    case 7:
      // The field's empty part first: Chromium's full editable menu.
      menu(kFieldEmptyX, kFieldEmptyY, -1);
      next(13, 1500);
      return;
    case 15:
      InsertText(page, "agian ");  // At the end (the caret was moved there).
      next(14, 2000);
      return;
    case 14:
      menu(kWordX, kWordY, -1);
      next(8, 1500);
      return;
    case 13:
      Check("menu-editable",
            MenuHas(IDC_CONTENT_CONTEXT_CUT) && MenuHas(IDC_CONTENT_CONTEXT_COPY) &&
                MenuHas(IDC_CONTENT_CONTEXT_PASTE) && MenuHas(IDC_CONTENT_CONTEXT_SELECTALL) &&
                MenuHas(IDC_CONTENT_CONTEXT_UNDO) && MenuHas(IDC_SPELLCHECK_MENU) &&
                !MenuHas(IDC_CONTENT_CONTEXT_SPELLING_TOGGLE) && !MenuHas(IDC_CONTENT_CONTEXT_LANGUAGE_SETTINGS) &&
                MenuHas(IDC_CHECK_SPELLING_WHILE_TYPING),
            OneLine(hooks.last_menu));
      menu(kWordX, kWordY, -1);
      next(8, 1500);
      return;
    case 8: {
      // CTX-002: the word is marked, Chromium's menu has the suggestion
      // slots and "Add to dictionary". On Windows the OS checker's
      // suggestions arrive after the menu is built (the slots are filled
      // while it shows), so they are checked by picking one below.
      const bool spelled = !hooks.last_misspelled.empty() && MenuHas(IDC_SPELLCHECK_SUGGESTION_0) &&
                           MenuHas(IDC_SPELLCHECK_ADD_TO_DICTIONARY);
      if (!spelled && t.polls < 5) {
        // The checker may still be loading, or Blink has not checked the
        // typed words yet: type one more word at the end, then try again.
        ++t.polls;
        LOG(WARNING) << "BASICSTEST spelling not marked yet (try " << t.polls << ")";
        Eval(page, "(()=>{const t=document.getElementById('area');t.focus();"
                   "t.setSelectionRange(t.value.length,t.value.length);return 1;})()");
        next(15, 400);
        return;
      }
      t.polls = 0;
      // Chromium's menu on a misspelled word has no "Select all".
      Check("menu-editable-misspelled",
            MenuHas(IDC_CONTENT_CONTEXT_CUT) && MenuHas(IDC_CONTENT_CONTEXT_COPY) &&
                MenuHas(IDC_CONTENT_CONTEXT_PASTE),
            OneLine(hooks.last_menu));
      Check("menu-spelling", spelled, "misspelled=" + hooks.last_misspelled);
      Check("menu-no-google-spelling", !MenuHas(IDC_CONTENT_CONTEXT_SPELLING_TOGGLE));
      LOG(WARNING) << "BASICSTEST info editable-menu-from-chromium " << OneLine(hooks.raw_menu);
      if (!spelled) {
        // Never pick an item the menu does not have (Chromium CHECKs).
        Eval(page, "document.activeElement.blur(),getSelection().removeAllRanges(),1");
        next(9, 400);
        return;
      }
      // Pick the first suggestion once Chromium has it: the word changes.
      hooks.menu_delay_ms = 1500;
      menu(kWordX, kWordY, IDC_SPELLCHECK_SUGGESTION_0);
      next(11, 2500);
      return;
    }
    case 11:
      hooks.menu_delay_ms = 0;
      Eval(page, "document.getElementById('area').value");
      next(12, 600);
      return;
    case 12:
      Check("spelling-suggestion-applied",
            t.eval_done && !Contains(t.eval_result, "wrongg") && Contains(t.eval_result, "speling"),
            t.eval_result);
      Eval(page, "document.activeElement.blur(),getSelection().removeAllRanges(),1");
      next(9, 400);
      return;
    case 9:
      menu(kPageX, kPageY, -1);
      next(10, 1500);
      return;
    case 10:
      Check("menu-page",
            MenuHas(IDC_BACK) && MenuHas(IDC_FORWARD) && MenuHas(IDC_RELOAD) && MenuHas(IDC_SAVE_PAGE) &&
                MenuHas(IDC_PRINT) && MenuHas(page_basics::kCmdViewSource) && !MenuHas(IDC_VIEW_SOURCE) &&
                MenuHas(IDC_CONTENT_CONTEXT_INSPECTELEMENT),
            OneLine(hooks.last_menu));
      next(300, 100);
      return;

    // ------------------------------- 1b. Thumbnails and videos (CTX-001) ---
    case 300:
      menu(kThumbX, kThumbY, -1);
      next(301, 1500);
      return;
    case 301: {
      const bool other_profile = ProfileHub::Get().store().profiles().size() > 1;
      // A video tile: a link around an image gets both groups.
      Check("menu-thumbnail",
            MenuEnabled(IDC_CONTENT_CONTEXT_OPENLINKNEWTAB) && MenuEnabled(IDC_CONTENT_CONTEXT_OPENLINKNEWWINDOW) &&
                MenuEnabled(IDC_CONTENT_CONTEXT_OPENLINKOFFTHERECORD) &&
                MenuEnabled(IDC_CONTENT_CONTEXT_COPYLINKLOCATION) &&
                (!other_profile || MenuHas(page_basics::kCmdOpenLinkInProfile)) &&
                MenuEnabled(IDC_CONTENT_CONTEXT_OPENIMAGENEWTAB) && MenuEnabled(IDC_CONTENT_CONTEXT_SAVEIMAGEAS) &&
                MenuEnabled(IDC_CONTENT_CONTEXT_COPYIMAGE) && MenuEnabled(IDC_CONTENT_CONTEXT_COPYIMAGELOCATION) &&
                !MenuHas(IDC_CONTENT_CONTEXT_SEARCHLENSFORIMAGE) && !MenuHas(IDC_CONTENT_CONTEXT_SEARCHWEBFORIMAGE),
            OneLine(hooks.last_menu));
      menu(kVideoX, kVideoY, -1);
      next(302, 1500);
      return;
    }
    case 302:
      t.video_menu_ok =
          MenuEnabled(IDC_CONTENT_CONTEXT_OPENAVNEWTAB) && MenuEnabled(IDC_CONTENT_CONTEXT_SAVEAVAS) &&
          MenuEnabled(IDC_CONTENT_CONTEXT_COPYAVLOCATION) && MenuEnabled(IDC_CONTENT_CONTEXT_PICTUREINPICTURE) &&
          MenuEnabled(IDC_CONTENT_CONTEXT_LOOP) && MenuEnabled(IDC_CONTENT_CONTEXT_CONTROLS);
      Check("menu-video",
            t.video_menu_ok && !MenuHas(IDC_CONTENT_CONTEXT_SEARCHLENSFORVIDEOFRAME) &&
                !MenuHas(IDC_CONTENT_CONTEXT_SEARCHWEBFORVIDEOFRAME) && !MenuHas(IDC_ROUTE_MEDIA),
            OneLine(hooks.last_menu));
      LOG(WARNING) << "BASICSTEST info video-menu-from-chromium " << OneLine(hooks.raw_menu);
      menu(kVideoLinkX, kVideoLinkY, -1);
      next(303, 1500);
      return;
    case 303:
      Check("menu-video-link",
            MenuEnabled(IDC_CONTENT_CONTEXT_OPENLINKNEWTAB) && MenuEnabled(IDC_CONTENT_CONTEXT_COPYLINKLOCATION) &&
                MenuEnabled(IDC_CONTENT_CONTEXT_OPENAVNEWTAB) && MenuEnabled(IDC_CONTENT_CONTEXT_COPYAVLOCATION),
            OneLine(hooks.last_menu));
      // Copy items: the clipboard gets the address (the user's text is put
      // back afterwards).
      t.clipboard_before = vault::clipboard::Read().text;
      menu(kLinkX, kLinkY, IDC_CONTENT_CONTEXT_COPYLINKLOCATION);
      next(304, 1500);
      return;
    case 304: {
      const std::string text = vault::clipboard::Read().text;
      Check("copy-link-address", text == t.base + "target/linked", text.substr(0, 200));
      if (!t.video_menu_ok) {
        next(315, 100);  // Never pick an item the menu does not have.
        return;
      }
      menu(kVideoX, kVideoY, IDC_CONTENT_CONTEXT_COPYAVLOCATION);
      next(305, 1500);
      return;
    }
    case 305: {
      const std::string text = vault::clipboard::Read().text;
      Check("copy-video-address", text == t.base + "video.webm", text.substr(0, 200));
      menu(kThumbX, kThumbY, IDC_CONTENT_CONTEXT_OPENLINKNEWTAB);
      next(306, 2000);
      return;
    }
    case 306:
      // Like a middle click: a background tab of this window.
      Check("route-thumbnail-new-tab",
            window_with(t.base + "target/watch") == this && total_tabs() == t.tabs_before + 1 &&
                LiveWindows().size() == t.windows_before && !routed_since("background-tab|").empty() &&
                active_tab_id_ == t.first_tab,
            routed_since(""));
      menu(kVideoX, kVideoY, IDC_CONTENT_CONTEXT_OPENAVNEWTAB);
      next(307, 2000);
      return;
    case 307:
      Check("route-video-new-tab",
            window_with(t.base + "video.webm") == this && total_tabs() == t.tabs_before + 1 &&
                LiveWindows().size() == t.windows_before &&
                routed_since("background-tab|") == "background-tab|" + t.base + "video.webm" &&
                active_tab_id_ == t.first_tab,
            routed_since(""));
      menu(kVideoX, kVideoY, IDC_CONTENT_CONTEXT_LOOP);
      next(308, 1000);
      return;
    case 308:
      Eval(page, kVideoStateJs);
      next(309, 500);
      return;
    case 309:
      Check("video-loop-toggled", Contains(t.eval_result, "loop=false"), t.eval_result);
      // "Show controls" is Chromium's per-video switch (the page's
      // controls attribute stays as it is): a video without the attribute,
      // the item unticked, picked, then ticked.
      Eval(page, "document.getElementById('video').controls=false,1");
      next(317, 500);
      return;
    case 317:
      menu(kVideoX, kVideoY, -1);
      next(318, 1500);
      return;
    case 318:
      t.count_before = MenuChecked(IDC_CONTENT_CONTEXT_CONTROLS) ? 1 : 0;
      menu(kVideoX, kVideoY, IDC_CONTENT_CONTEXT_CONTROLS);
      next(310, 1000);
      return;
    case 310:
      menu(kVideoX, kVideoY, -1);
      next(311, 1500);
      return;
    case 311:
      Check("video-controls-toggled",
            t.count_before == 0 && MenuChecked(IDC_CONTENT_CONTEXT_CONTROLS) &&
                !MenuChecked(IDC_CONTENT_CONTEXT_LOOP),
            "before=" + std::to_string(t.count_before) + " now=" + MenuFlags(IDC_CONTENT_CONTEXT_CONTROLS));
      menu(kVideoX, kVideoY, IDC_CONTENT_CONTEXT_PICTUREINPICTURE);
      next(312, 2000);
      return;
    case 312:
      Eval(page, kVideoStateJs);
      next(313, 500);
      return;
    case 313:
      Check("video-picture-in-picture", Contains(t.eval_result, "pip=true"), t.eval_result);
      Eval(page, "document.pictureInPictureElement?document.exitPictureInPicture().then(()=>1):1");
      next(314, 1000);
      return;
    case 314:
      // DL-002: "Save video as" asks where to save, like Chrome; the test
      // answers the dialog with a file in the run's --veyra-download-dir.
      t.dialogs_before = hooks.file_dialogs.size();
      hooks.file_dialog_answer = dl_dir.empty() ? std::string() : JoinPath(dl_dir, "video.webm");
      menu(kVideoX, kVideoY, IDC_CONTENT_CONTEXT_SAVEAVAS);
      t.polls = 0;
      next(316, 1500);
      return;
    case 316: {
      const bool saved = !dl_dir.empty() && FileExists(JoinPath(dl_dir, "video.webm"));
      if (!saved && !dl_dir.empty() && ++t.polls < 10) {
        next(316, 500);
        return;
      }
      t.polls = 0;
      hooks.file_dialog_answer.clear();
      Check("save-video-asks", dialog_requested() && Contains(last_dialog(), "video.webm"), last_dialog());
      Check("save-video", saved, dl_dir.empty() ? "run with --veyra-download-dir" : "");
      next(315, 100);
      return;
    }
    case 315:
      vault::clipboard::WriteText(t.clipboard_before);
      next(320, 100);
      return;

    // ----------------------------------- 1c. Save ... as asks (DL-002) ---
    case 320: {
      if (dl_dir.empty()) {
        Check("save-as", false, "run with --veyra-download-dir");
        next(20, 100);
        return;
      }
      // "Save link as": the dialog is requested (answered with a file in a
      // folder of the test's choice), the file is saved there and listed.
      std::error_code ec;
      std::filesystem::create_directories(PathFromUtf8(JoinPath(dl_dir, "chosen")), ec);
      t.dialogs_before = hooks.file_dialogs.size();
      hooks.file_dialog_answer = JoinPath(JoinPath(dl_dir, "chosen"), "saved-link.html");
      menu(kLinkX, kLinkY, IDC_CONTENT_CONTEXT_SAVELINKAS);
      t.polls = 0;
      next(321, 1500);
      return;
    }
    case 321: {
      const std::string answer = JoinPath(JoinPath(dl_dir, "chosen"), "saved-link.html");
      const bool saved = FileExists(answer);
      if (!saved && ++t.polls < 10) {
        next(321, 500);
        return;
      }
      t.polls = 0;
      hooks.file_dialog_answer.clear();
      // Proposed: the link's name in the download folder (the folder of the
      // video saved above, or the test's folder).
      Check("save-link-as-asks",
            dialog_requested() && Contains(last_dialog(), "linked") &&
                Contains(FoldPath(last_dialog()), FoldPath(dl_dir)),
            last_dialog());
      Check("save-link-as-saved", saved);
      list_downloads();
      next(322, 800);
      return;
    }
    case 322: {
      const std::string answer = FoldPath(JoinPath(JoinPath(dl_dir, "chosen"), "saved-link.html"));
      std::string rows;
      bool listed = false;
      for (const std::string& row : ListedDownloads(t.reply)) {
        rows += row.substr(0, 300) + ";";
        if (row.rfind("complete|", 0) == 0 && Contains(FoldPath(row), answer)) listed = true;
      }
      Check("save-link-as-listed", listed, rows);
      // Cancelled: no download is left anywhere (list, memory, disk).
      t.dialogs_before = hooks.file_dialogs.size();
      t.entries_before = download_entries();
      hooks.file_dialog_answer.clear();
      menu(kLinkX, kLinkY, IDC_CONTENT_CONTEXT_SAVELINKAS);
      next(323, 3000);
      return;
    }
    case 323:
      // Like Chrome, the dialog proposes the folder last saved to.
      Check("save-as-remembers-folder",
            dialog_requested() && Contains(FoldPath(last_dialog()), FoldPath(JoinPath(dl_dir, "chosen")) + "/"),
            last_dialog());
      Check("save-link-as-cancel-leaves-nothing", download_entries() == t.entries_before,
            std::to_string(t.entries_before) + " -> " + std::to_string(download_entries()));
      list_downloads();
      next(324, 800);
      return;
    case 324: {
      std::string rows;
      bool cancelled_listed = false;
      for (const std::string& row : ListedDownloads(t.reply)) {
        rows += row.substr(0, 300) + ";";
        if (row.rfind("cancelled|", 0) == 0) cancelled_listed = true;
      }
      Check("save-as-cancel-not-listed", !t.reply.empty() && !cancelled_listed, rows);
      // "Save image as" asks too (cancelled).
      t.dialogs_before = hooks.file_dialogs.size();
      t.entries_before = download_entries();
      menu(kImageX, kImageY, IDC_CONTENT_CONTEXT_SAVEIMAGEAS);
      next(325, 3000);
      return;
    }
    case 325:
      Check("save-image-as-asks", dialog_requested() && Contains(last_dialog(), "image"), last_dialog());
      Check("save-image-as-cancel-leaves-nothing", download_entries() == t.entries_before,
            std::to_string(t.entries_before) + " -> " + std::to_string(download_entries()));
      // An ordinary download (a click on a link the server sends as an
      // attachment) with downloads.askWhere off: saved, no dialog.
      t.dialogs_before = hooks.file_dialogs.size();
      t.entries_before = download_entries();
      Eval(page, "document.getElementById('dl').click(),1");
      t.polls = 0;
      next(326, 1500);
      return;
    case 326: {
      const bool saved = FileExists(JoinPath(dl_dir, "report.txt"));
      if (!saved && ++t.polls < 10) {
        next(326, 500);
        return;
      }
      t.polls = 0;
      Check("ordinary-download-no-ask",
            saved && hooks.file_dialogs.size() == t.dialogs_before && download_entries() == t.entries_before + 1,
            std::string(saved ? "saved" : "not saved") + " dialogs=" +
                std::to_string(hooks.file_dialogs.size() - t.dialogs_before) + " entries=" +
                std::to_string(t.entries_before) + "->" + std::to_string(download_entries()));
      next(20, 100);
      return;
    }

    // ---------------------------------------------------- 2. Routing ---
    case 20:
      menu(kLinkX, kLinkY, IDC_CONTENT_CONTEXT_OPENLINKNEWTAB);
      next(21, 2000);
      return;
    case 21:
      Check("route-new-tab",
            window_with(t.base + "target/linked") == this && total_tabs() == t.tabs_before + 1 &&
                LiveWindows().size() == t.windows_before && !routed_since("background-tab|").empty() &&
                active_tab_id_ == t.first_tab,
            routed_since(""));
      menu(kLinkX, kLinkY, IDC_CONTENT_CONTEXT_OPENLINKNEWWINDOW);
      next(22, 3000);
      return;
    case 22: {
      VeyraWindow* newest = LiveWindows().back();
      Check("route-new-window",
            LiveWindows().size() == t.windows_before + 1 && newest != this && !newest->is_private_ &&
                newest->profile_ == profile_ && newest->tabs_.size() == 1 &&
                newest->tabs_.front()->url == t.base + "target/linked",
            routed_since(""));
      if (newest != this && newest->window_) newest->window_->Close();
      next(23, 1500);
      return;
    }
    case 23:
      window_->Activate();
      menu(kLinkX, kLinkY, IDC_CONTENT_CONTEXT_OPENLINKOFFTHERECORD);
      next(24, 3000);
      return;
    case 24: {
      VeyraWindow* newest = LiveWindows().back();
      // INC-001: the link lands in a private window, never a normal one.
      Check("route-private-window",
            LiveWindows().size() == t.windows_before + 1 && newest != this && newest->is_private_ &&
                newest->tabs_.size() == 1 && newest->tabs_.front()->url == t.base + "target/linked",
            routed_since("private-window|").empty() ? "not routed" : "private-window");
      if (newest != this && newest->window_) newest->window_->Close();
      next(25, 1500);
      return;
    }
    case 25:
      window_->Activate();
      if (ProfileHub::Get().store().profiles().size() < 2) {
        Check("route-profile", false, "run with --veyra-create-profile=<name>");
        next(27, 100);
        return;
      }
      menu(kLinkX, kLinkY, page_basics::kCmdOpenLinkInProfileFirst);
      next(26, 5000);
      return;
    case 26: {
      VeyraWindow* newest = LiveWindows().back();
      const int64_t want = menu_profiles_.empty() ? 0 : menu_profiles_.front().id;
      Check("route-profile",
            LiveWindows().size() == t.windows_before + 1 && newest != this && !newest->is_private_ &&
                newest->profile_->id() == want && want != profile_->id() &&
                newest->tabs_.size() == 1 && newest->tabs_.front()->url == t.base + "target/linked",
            routed_since("profile:"));
      if (newest != this && newest->window_) newest->window_->Close();
      next(27, 2000);
      return;
    }
    case 27:
      window_->Activate();
      menu(kImageX, kImageY, IDC_CONTENT_CONTEXT_OPENIMAGENEWTAB);
      next(28, 2000);
      return;
    case 28:
      Check("route-image-tab",
            window_with(t.base + "image.png") == this && total_tabs() == t.tabs_before + 1,
            routed_since(""));
      Eval(page, kSelectTextJs);
      next(29, 500);
      return;
    case 29:
      menu(kTextX, kTextY, page_basics::kCmdSearchSelection);
      next(30, 2000);
      return;
    case 30:
      Check("route-search-selection",
            window_with(t.base + "search?q=veyraselection+words") == this,
            ActiveTab() ? ActiveTab()->url : "");
      back_to_menu_page();
      next(31, 800);
      return;
    case 31:
      menu(kPageX, kPageY, page_basics::kCmdViewSource);
      next(32, 2000);
      return;
    case 32: {
      // A new tab showing the page's source (Chromium reports the inner URL
      // as the address; the source view has its line table).
      Tab* active = ActiveTab();
      const bool opened = active && active->id != t.first_tab &&
                          active->created_url == "view-source:" + t.base + "menu";
      if (opened && active->browser) Eval(active->browser, "document.querySelector('.line-content') !== null");
      Check("route-view-source", opened, active ? active->created_url : "");
      next(35, 800);
      return;
    }
    case 35:
      Check("view-source-shows-source", t.eval_result == "true", t.eval_result);
      back_to_menu_page();
      menu(kPageX, kPageY, IDC_SAVE_PAGE);
      next(33, 2000);
      return;
    case 33:
      Check("save-page-asks",
            !hooks.file_dialogs.empty() && Contains(hooks.file_dialogs.back(), "BasicsMenu"),
            hooks.file_dialogs.empty() ? "" : hooks.file_dialogs.back());
      menu(kPageX, kPageY, IDC_CONTENT_CONTEXT_INSPECTELEMENT);
      next(34, 3000);
      return;
    case 34:
      Check("inspect-devtools", page && page->GetHost()->HasDevTools());
      if (page) page->GetHost()->CloseDevTools();
      next(40, 1000);
      return;

    // ------------------------------------------------- 3. Spell check ---
    case 40: {
      CefRefPtr<CefRequestContext> context =
          request_context_ ? request_context_ : CefRequestContext::GetGlobalContext();
      CefRefPtr<CefValue> enabled = context->GetPreference("browser.enable_spellchecking");
      CefRefPtr<CefValue> service = context->GetPreference("spellcheck.use_spelling_service");
      Check("spellcheck-prefs", enabled && enabled->GetBool() && service && !service->GetBool(),
            std::string("enable=") + (enabled && enabled->GetBool() ? "1" : "0") +
                " google=" + (service && service->GetBool() ? "1" : "0"));
      next(50, 100);
      return;
    }

    // ---------------------------------------------- 4. JavaScript dialogs ---
    case 50:
      back_to_menu_page();
      t.top_level_before = VisibleTopLevelWindows();
      t.count_before = hooks.js_dialogs;
      Eval(page, "setTimeout(()=>alert('Hello from the page'),0),1");
      next(51, 1500);
      return;
    case 51:
      Check("dialog-shown-by-chromium",
            hooks.js_dialogs == t.count_before + 1 && hooks.last_dialog_origin.rfind(t.base, 0) == 0,
            hooks.last_dialog_origin);
      // Tab-modal: no window of its own over the browser.
      Check("dialog-tab-modal", VisibleTopLevelWindows() == t.top_level_before,
            std::to_string(VisibleTopLevelWindows()) + " vs " + std::to_string(t.top_level_before));
      t.tabs_before = tabs_.size();
      NewTab(t.base + "target/while-dialog", /*activate=*/true);
      next(53, 1500);
      return;
    case 53: {
      Tab* active = ActiveTab();
      Check("dialog-other-tab-usable",
            active && active->id != t.first_tab && tabs_.size() == t.tabs_before + 1,
            active ? active->url : "");
      // The sidebar answers while the dialog is open.
      Eval(ui_browser_, "document.querySelectorAll('[role=treeitem][data-key^=t]').length");
      next(54, 800);
      return;
    }
    case 54:
      Check("dialog-sidebar-usable", t.eval_done && !t.eval_result.empty() && t.eval_result != "0",
            "rows=" + t.eval_result);
      ActivateTab(t.first_tab);
      next(55, 800);
      return;
    case 55:
      // Navigating dismisses Chromium's dialog.
      if (page) page->GetMainFrame()->LoadURL(t.base + "menu");
      next(56, 2000);
      return;
    case 56:
      Eval(page, "document.readyState");
      next(57, 600);
      return;
    case 57:
      Check("dialog-dismissed-on-navigation", t.eval_result == "\"complete\"", t.eval_result);
      // UI-032: a dialog (answered by the test, not shown) makes the switch
      // appear in the page menu.
      hooks.auto_answer_dialogs = true;
      Eval(page, "alert('one'),1");
      next(58, 1000);
      return;
    case 58:
      hooks.auto_answer_dialogs = false;
      // A reload keeps the origin.
      if (page) page->GetMainFrame()->LoadURL(t.base + "menu");
      next(59, 2000);
      return;
    case 59:
      menu(kPageX, kPageY, page_basics::kCmdBlockDialogs);
      next(60, 1500);
      return;
    case 60:
      Check("dialog-block-item", MenuHas(page_basics::kCmdBlockDialogs), OneLine(hooks.last_menu));
      Check("dialog-blocked", AreDialogsBlocked(t.first_tab));
      t.count_before = hooks.js_dialogs_suppressed;
      Eval(page, "(()=>{const t0=performance.now();alert('spam');const c=confirm('spam?');"
                 "return String(c)+' '+Math.round(performance.now()-t0);})()");
      next(61, 1500);
      return;
    case 61:
      Check("dialog-suppressed",
            hooks.js_dialogs_suppressed == t.count_before + 2 && t.eval_done &&
                Contains(t.eval_result, "false"),
            "result=" + t.eval_result + " suppressed=" + std::to_string(hooks.js_dialogs_suppressed));
      menu(kPageX, kPageY, -1);
      next(62, 1200);
      return;
    case 62:
      Check("dialog-allow-item", MenuHas(page_basics::kCmdAllowDialogs), OneLine(hooks.last_menu));
      // Reloading does not lift the block; another site does.
      if (page) page->GetMainFrame()->LoadURL(t.base + "menu");
      next(63, 1500);
      return;
    case 63:
      Check("dialog-block-survives-reload", AreDialogsBlocked(t.first_tab));
      if (page) page->GetMainFrame()->LoadURL("about:blank");
      next(64, 1500);
      return;
    case 64:
      Check("dialog-block-ends-on-other-site", !AreDialogsBlocked(t.first_tab));
      // beforeunload: a page with a handler, after typing into it.
      if (page) page->GetMainFrame()->LoadURL(t.base + "unload");
      next(65, 2000);
      return;
    case 65:
      t.count_before = hooks.before_unload_dialogs;
      Eval(page, "document.getElementById('field').focus(),1");
      next(66, 500);
      return;
    case 66:
      InsertText(page, "unsaved");
      next(67, 800);
      return;
    case 67:
      hooks.auto_leave_unload = true;  // Answer "Leave" (no click needed).
      if (page) page->GetMainFrame()->LoadURL(t.base + "menu");
      next(68, 2500);
      return;
    case 68:
      hooks.auto_leave_unload = false;
      Check("beforeunload-dialog",
            hooks.before_unload_dialogs == t.count_before + 1 && first && Contains(first->url, "/menu"),
            std::to_string(hooks.before_unload_dialogs - t.count_before) + " " +
                (first ? first->url : std::string()));
      next(70, 500);
      return;

    // ------------------------------------------------ 5. Notifications ---
    case 70:
      Eval(page, "typeof Notification + ' ' + Notification.permission");
      next(71, 600);
      return;
    case 71:
      Check("notification-api", t.eval_result == "\"function default\"", t.eval_result);
      t.count_before = static_cast<int>(hooks.permission_prompts.size());
      Eval(page, "Notification.requestPermission()");
      next(72, 2000);
      return;
    case 72:
      // The request reached Chromium's permission prompt path (normally its
      // bubble; the test answers "deny", so nothing is shown).
      Check("notification-permission-prompt",
            static_cast<int>(hooks.permission_prompts.size()) == t.count_before + 1 &&
                t.eval_result == "\"denied\"",
            (hooks.permission_prompts.empty() ? std::string() : hooks.permission_prompts.back()) +
                " -> " + t.eval_result);
      LOG(WARNING) << "BASICSTEST info process-aumid=\"" << platform::ProcessAppUserModelId() << "\"";
      next(80, 100);
      return;

    // ------------------------------------------------------- 6. Drops ---
    case 80: {
      if (cl->GetSwitchValue(kFileSwitch).ToString().empty() || !page) {
        Check("drop-file-on-page", false, "no --veyra-basics-file");
        next(84, 100);
        return;
      }
      platform::DropPayload payload;
      payload.files.push_back(cl->GetSwitchValue(kFileSwitch).ToString());
      begin_drop(page->GetHost()->GetWindowHandle(), payload, CefPoint(300, 400));
      Check("drop-target-found", t.drag != nullptr);
      next(81, 300);
      return;
    }
    case 81:
    case 85:
    case 91:
    case 94:
    case 97:
      // Chromium answers DragOver asynchronously: a few rounds, like the OS
      // sends them while the pointer rests, then the drop.
      if (t.drag) {
        const bool accepted = t.drag->Over();
        if (t.polls == 4) LOG(WARNING) << "BASICSTEST info drag-over step " << step << " accepted=" << accepted;
      }
      if (++t.polls < 5) {
        next(step, 200);
        return;
      }
      if (t.drag) LOG(WARNING) << "BASICSTEST info drop step " << step << " performed=" << t.drag->Drop();
      t.drag.reset();
      next(step + 1, 2500);
      return;
    case 82: {
      Tab* active = ActiveTab();
      Check("drop-file-on-page",
            active && active->id != t.first_tab && active->url.rfind("file:///", 0) == 0 &&
                tabs_.size() == t.tabs_before + 1 && !routed_since("foreground-tab|file:").empty(),
            active ? active->url : "");
      // DND-002: an upload drop zone gets the file (name and content).
      if (first && first->id != active_tab_id_) ActivateTab(first->id);
      if (page) page->GetMainFrame()->LoadURL(t.base + "drop");
      next(84, 2000);
      return;
    }
    case 84: {
      platform::DropPayload payload;
      payload.files.push_back(cl->GetSwitchValue(kFileSwitch).ToString());
      if (page) begin_drop(page->GetHost()->GetWindowHandle(), payload, CefPoint(300, 300));
      next(85, 300);
      return;
    }
    case 86:
      Eval(page, "window.__dropped || ''");
      next(87, 600);
      return;
    case 87:
      Check("drop-upload-into-page",
            Contains(t.eval_result, "dropped.html") && Contains(t.eval_result, "DroppedFile") &&
                tabs_.size() == t.tabs_before,
            t.eval_result);
      next(90, 100);
      return;
    case 90: {
      // DND-001: a link dropped onto the sidebar opens a tab.
      platform::DropPayload payload;
      payload.url = t.base + "target/dropped-link";
      begin_drop(window_->GetWindowHandle(), payload, sidebar_point());
      next(91, 300);
      return;
    }
    case 92: {
      Tab* active = ActiveTab();
      Check("drop-link-on-sidebar",
            active && active->url == t.base + "target/dropped-link" && tabs_.size() == t.tabs_before + 1 &&
                !routed_since("sidebar-drop|").empty(),
            active ? active->url : "");
      // Plain text: a search with the profile's engine (lib/sidebarBasics.ts).
      platform::DropPayload payload;
      payload.text = "dropped words";
      begin_drop(window_->GetWindowHandle(), payload, sidebar_point());
      next(94, 300);
      return;
    }
    case 95: {
      Tab* active = ActiveTab();
      Check("drop-text-on-sidebar",
            active && active->url == t.base + "search?q=dropped+words" && tabs_.size() == t.tabs_before + 1,
            active ? active->url : "");
      // A file onto the sidebar opens it in a tab.
      platform::DropPayload payload;
      payload.files.push_back(cl->GetSwitchValue(kFileSwitch).ToString());
      begin_drop(window_->GetWindowHandle(), payload, sidebar_point());
      next(97, 300);
      return;
    }
    case 98: {
      Tab* active = ActiveTab();
      Check("drop-file-on-sidebar",
            active && active->url.rfind("file:///", 0) == 0 && tabs_.size() == t.tabs_before + 1,
            active ? active->url : "");
      // Every "open in a tab" above went through Veyra's routing: Chromium
      // never opened a window of its own to be adopted afterwards.
      Check("no-stray-windows", hooks.stray_adoptions == 0, std::to_string(hooks.stray_adoptions));
      next(100, 100);
      return;
    }

    // ------------------------------------------------ 7. Tab overflow ---
    case 100: {
      // TAB-007: 100 tabs (placeholders: the list is what is tested).
      for (int i = 0; i < 100; ++i) {
        NewTabOptions options;
        options.activate = false;
        options.lazy = true;
        options.batch = true;
        options.title = "Overflow " + std::to_string(i);
        t.overflow_ids.push_back(InsertNewTab(t.base + "target/o" + std::to_string(i), options));
      }
      NotifyStripChanged();
      next(101, 1500);
      return;
    }
    case 101:
      ActivateTab(t.overflow_ids.back());
      next(102, 1200);
      return;
    case 102:
    case 104: {
      // Where the active row is inside the scrolling list (CSS px).
      Eval(ui_browser_,
           "(()=>{const s=document.querySelector('.scroller');const a=document.querySelector("
           "'[data-key=\"t" + std::to_string(active_tab_id_) + "\"]');if(!s||!a)return 'missing';"
           "const r=s.getBoundingClientRect(),q=a.getBoundingClientRect();"
           "return (q.top>=r.top-1&&q.bottom<=r.bottom+1?'visible':'hidden')+' top='+s.scrollTop+' '+"
           "(s.scrollHeight>s.clientHeight?'scrolls':'fits');})()");
      next(step + 1, 600);
      return;
    }
    case 103: {
      Check("overflow-scrolls", Contains(t.eval_result, "scrolls"), t.eval_result);
      Check("overflow-active-in-view-on-activate", Contains(t.eval_result, "visible"), t.eval_result);
      // Ctrl+Tab from the last tab wraps to the first one (the top).
      CefKeyEvent e;
      e.type = KEYEVENT_RAWKEYDOWN;
      e.windows_key_code = 0x09;  // VK_TAB
      e.modifiers = EVENTFLAG_CONTROL_DOWN;
      HandleShortcut(e, /*pre=*/true, nullptr);
      next(104, 1200);
      return;
    }
    case 105:
      Check("overflow-active-in-view-on-ctrl-tab",
            active_tab_id_ == TabIdsInOrder().front() && Contains(t.eval_result, "visible"), t.eval_result);
      // Smoothness: scroll the list top to bottom over 60 animation frames.
      Eval(ui_browser_,
           "new Promise(res=>{setTimeout(()=>res('paused (window occluded: no animation frames)'),2500);"
           "const s=document.querySelector('.scroller');s.scrollTop=0;"
           "const max=s.scrollHeight-s.clientHeight;let i=0,last=0,worst=0,sum=0;"
           "const f=(now)=>{if(i>0){const d=now-last;worst=Math.max(worst,d);sum+=d;}last=now;"
           "s.scrollTop=max*(i/60);if(++i<=60)requestAnimationFrame(f);else res('avg='+(sum/60).toFixed(1)+"
           "'ms worst='+worst.toFixed(1)+'ms rows='+document.querySelectorAll('[role=treeitem][data-key^=t]').length);};"
           "requestAnimationFrame(f);})");
      next(106, 5000);
      return;
    case 106:
      LOG(WARNING) << "BASICSTEST info overflow-scroll-frames " << t.eval_result;
      // Informational only: Chromium stops animation frames while Windows
      // reports the window covered by other windows.
      Check("overflow-scroll-measured", Contains(t.eval_result, "avg=") || Contains(t.eval_result, "paused"),
            t.eval_result);
      CloseTabs(t.overflow_ids);
      next(900, 1500);
      return;

    // ----------------------------------------- Demo (screenshots only) ---
    case 200: {
      const std::string demo = cl->GetSwitchValue(kDemoSwitch).ToString();
      if (Contains(demo, "selection")) Eval(page, kSelectTextJs);
      if (Contains(demo, "editable")) {
        Eval(page, "(()=>{const t=document.getElementById('area');t.value='';t.focus();return 1;})()");
        next(201, 600);
        return;
      }
      next(202, 600);
      return;
    }
    case 201:
      if (page) page->GetHost()->SetFocus(true);  // Typing needs the focused page.
      InsertText(page, "wrongg speling heere ");
      next(202, 3000);
      return;
    case 202: {
      const std::string demo = cl->GetSwitchValue(kDemoSwitch).ToString();
      hooks.menu_command = 0;  // Chromium shows its native menu.
      if (Contains(demo, "dialog")) {
        Eval(page, "setTimeout(()=>alert('Hello from the page'),0),1");
      } else if (Contains(demo, "link")) {
        RightClick(page, kLinkX, kLinkY);
      } else if (Contains(demo, "thumb")) {
        RightClick(page, kThumbX, kThumbY);
      } else if (Contains(demo, "video")) {
        RightClick(page, kVideoX, kVideoY);
      } else if (Contains(demo, "image")) {
        RightClick(page, kImageX, kImageY);
      } else if (Contains(demo, "selection")) {
        RightClick(page, kTextX, kTextY);
      } else if (Contains(demo, "editable")) {
        RightClick(page, kWordX, kWordY);
      } else {
        RightClick(page, kPageX, kPageY);
      }
      next(203, 1200);
      return;
    }
    case 203:
      LOG(WARNING) << "BASICSDEMO ready";
      next(204, 4000);
      return;
    case 204:
      // Close an open menu (Esc to this process's own popup windows) and
      // finish.
      for (const auto& w : platform::ListOwnTopLevelWindows()) {
        if (w.visible && w.owner) platform::PostKeyToOwnWindow(w.handle, 0x1B);
      }
      if (page) page->GetMainFrame()->LoadURL("about:blank");
      next(900, 1000);
      return;

    // ---------------------------------------------------------- Done ---
    case 900:
    default:
      hooks.active = false;
      LOG(WARNING) << "BASICSTEST RESULT " << (t.ok ? "PASS" : "FAIL");
      SetBrowserExitCode(t.ok ? 0 : 1);
      CloseAll();
      return;
  }
}

}  // namespace veyra
