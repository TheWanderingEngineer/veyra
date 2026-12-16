#include "app/core/page_basics.h"

#include <algorithm>
#include <cctype>
#include <utility>

// Chromium's menu command ids: plain #defines, no CEF dependency.
#include "include/cef_command_ids.h"

namespace veyra::page_basics {
namespace {

using Kind = MenuModel::Kind;

std::string Lower(std::string_view s) {
  std::string out(s);
  std::transform(out.begin(), out.end(), out.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return out;
}

bool StartsWithLower(std::string_view s, std::string_view prefix) {
  return s.size() >= prefix.size() && Lower(s.substr(0, prefix.size())) == prefix;
}

// Index of the first item with |id| (top level), or Count().
size_t IndexOf(const MenuModel& model, int id) {
  for (size_t i = 0; i < model.Count(); ++i) {
    if (model.KindAt(i) != Kind::kSeparator && model.IdAt(i) == id) return i;
  }
  return model.Count();
}

// "&" marks a mnemonic in native menu labels: "&&" shows one.
std::string EscapeMnemonics(std::string_view text) {
  std::string out;
  for (char c : text) {
    if (c == '&') out += '&';
    out += c;
  }
  return out;
}

// Puts Veyra's command |id| in place of the item at |index|.
void ReplaceAt(MenuModel& model, size_t index, int id, const std::string& label) {
  model.RemoveAt(index);
  model.InsertItemAt(index, id, label);
}

void RemoveChromeItems(MenuModel& model) {
  for (size_t i = model.Count(); i-- > 0;) {
    if (model.KindAt(i) == Kind::kSeparator) continue;
    if (IsRemovedChromeCommand(model.IdAt(i))) {
      model.RemoveAt(i);
      continue;
    }
    if (model.KindAt(i) == Kind::kSubMenu) {
      if (std::unique_ptr<MenuModel> sub = model.SubMenuAt(i)) {
        RemoveChromeItems(*sub);
        if (sub->Count() == 0) model.RemoveAt(i);
      }
    }
  }
}

void TidySeparators(MenuModel& model) {
  bool previous_was_separator = true;  // Drops leading separators.
  for (size_t i = 0; i < model.Count();) {
    const bool separator = model.KindAt(i) == Kind::kSeparator;
    if (separator && previous_was_separator) {
      model.RemoveAt(i);
      continue;
    }
    if (model.KindAt(i) == Kind::kSubMenu) {
      if (std::unique_ptr<MenuModel> sub = model.SubMenuAt(i)) TidySeparators(*sub);
    }
    previous_was_separator = separator;
    ++i;
  }
  while (model.Count() > 0 && model.KindAt(model.Count() - 1) == Kind::kSeparator) {
    model.RemoveAt(model.Count() - 1);
  }
}

// Number of bytes of the UTF-8 sequence starting with |lead|.
size_t Utf8Length(unsigned char lead) {
  if (lead < 0x80) return 1;
  if ((lead >> 5) == 0x6) return 2;
  if ((lead >> 4) == 0xE) return 3;
  if ((lead >> 3) == 0x1E) return 4;
  return 1;  // Stray continuation byte: one at a time.
}

}  // namespace

bool IsRemovedChromeCommand(int id) {
  switch (id) {
    // Google services: Lens, image search, translate, image descriptions,
    // "enhanced spell check" (sends typed text to Google, CTX-002), Google
    // Password Manager passkeys, Gemini / Glic, AI features.
    case IDC_CONTENT_CONTEXT_SEARCHLENSFORIMAGE:
    case IDC_CONTENT_CONTEXT_SEARCHWEBFORIMAGE:
    case IDC_CONTENT_CONTEXT_SEARCHLENSFORVIDEOFRAME:
    case IDC_CONTENT_CONTEXT_SEARCHWEBFORVIDEOFRAME:
    case IDC_CONTENT_CONTEXT_LENS_REGION_SEARCH:
    case IDC_CONTENT_CONTEXT_WEB_REGION_SEARCH:
    case IDC_CONTENT_CONTEXT_LENS_OVERLAY:
    case IDC_CONTENT_CONTEXT_TRANSLATE:
    case IDC_CONTENT_CONTEXT_PARTIAL_TRANSLATE:
    case IDC_CONTENT_CONTEXT_SPELLING_TOGGLE:
    case IDC_CONTENT_CONTEXT_ACCESSIBILITY_LABELS:
    case IDC_CONTENT_CONTEXT_ACCESSIBILITY_LABELS_TOGGLE:
    case IDC_CONTENT_CONTEXT_ACCESSIBILITY_LABELS_TOGGLE_ONCE:
    case IDC_CONTENT_CONTEXT_USE_PASSKEY_FROM_ANOTHER_DEVICE:
    case IDC_CONTENT_CONTEXT_AUTOFILL_FALLBACK_PASSWORDS_USE_PASSKEY_FROM_ANOTHER_DEVICE:
    case IDC_CONTENT_CONTEXT_AUTOFILL_FEEDBACK:
    case IDC_CONTENT_CONTEXT_GLIC:
    case IDC_CONTENT_CONTEXT_GLICSHAREIMAGE:
    case IDC_CONTENT_CONTEXT_GLIC_SMART_SUGGESTION:
    case IDC_CONTENT_CONTEXT_RELOAD_GLIC:
    case IDC_CONTENT_CONTEXT_ARCHIVE_GLIC:
    case IDC_CONTENT_CONTEXT_ASK_GOOGLE_ABOUT_THIS_PAGE:
    case IDC_CONTENT_CONTEXT_CONTEXTUAL_TASKS_SUBMENU:
    case IDC_CONTENT_CONTEXT_SAVE_TO_MEMORY_BANKS:
    case IDC_CONTENT_CONTEXT_AUTOFILL_FALLBACK_AT_MEMORY:
    case IDC_CONTEXT_COMPOSE:
    case IDC_CONTENT_CONTEXT_INDIGO:
    case IDC_CONTENT_CONTEXT_QUICK_ANSWERS_INLINE_ANSWER:
    case IDC_CONTENT_CONTEXT_QUICK_ANSWERS_INLINE_QUERY:
    // Chrome UI Veyra does not have: reading list, reading mode / read
    // aloud (side panel), split view, send to your devices / share / cast,
    // Chrome's profile list (Veyra adds its own), web apps, Chrome's
    // language settings page.
    case IDC_CONTENT_CONTEXT_ADD_LINK_TO_READING_LIST:
    case IDC_CONTENT_CONTEXT_OPEN_IN_READING_MODE:
    case IDC_CONTENT_CONTEXT_LISTEN_TO_THIS_PAGE:
    case IDC_CONTENT_CONTEXT_OPENLINKSPLITVIEW:
    case IDC_CONTENT_CONTEXT_SHARING_SUBMENU:
    case IDC_CONTENT_CONTEXT_SEND_TAB_TO_SELF_SIGN_IN:
    case IDC_CONTENT_CONTEXT_SEND_TAB_TO_SELF_MANAGE_DEVICES:
    case IDC_CONTENT_CONTEXT_SHARING_CLICK_TO_CALL_MULTIPLE_DEVICES:
    case IDC_SEND_TAB_TO_SELF:
    case IDC_ROUTE_MEDIA:
    case IDC_CONTENT_CONTEXT_OPENLINKINPROFILE:
    case IDC_CONTENT_CONTEXT_OPENLINKBOOKMARKAPP:
    case IDC_CONTENT_CONTEXT_OPENLINKWITH:
    case IDC_CONTENT_CONTEXT_OPENLINK_ISOLATED:
    case IDC_CONTENT_CONTEXT_LANGUAGE_SETTINGS:
    case IDC_CONTENT_CONTEXT_PROTOCOL_HANDLER_SETTINGS:
      return true;
    default:
      break;
  }
  // Ranges: Chrome's profile entries, send-to-device entries, "Open with"
  // web apps.
  if (id >= IDC_OPEN_LINK_IN_PROFILE_FIRST && id < IDC_OPEN_LINK_IN_PROFILE_FIRST + 100) {
    return true;
  }
  if (id >= IDC_CONTENT_CONTEXT_SEND_TAB_TO_SELF_DEVICE1 &&
      id < IDC_CONTENT_CONTEXT_SEND_TAB_TO_SELF_MANAGE_DEVICES) {
    return true;
  }
  if (id >= IDC_CONTENT_CONTEXT_OPEN_WITH1 && id < IDC_CONTENT_CONTEXT_EMOJI) return true;
  return false;
}

void AdjustContextMenu(MenuModel& model, const ContextMenuInput& input) {
  RemoveChromeItems(model);

  // Selection search with the profile's engine, never Chrome's (Google).
  for (int chrome_id : {IDC_CONTENT_CONTEXT_SEARCHWEBFOR, IDC_CONTENT_CONTEXT_SEARCHWEBFORNEWTAB}) {
    const size_t i = IndexOf(model, chrome_id);
    if (i == model.Count()) continue;
    if (input.selection.empty() || IndexOf(model, kCmdSearchSelection) != model.Count()) {
      model.RemoveAt(i);
      continue;
    }
    ReplaceAt(model, i, kCmdSearchSelection, SearchSelectionLabel(input.engine_name, input.selection));
  }
  // Features' selection items (TRN-006 "Translate “…”") after it (or after Copy).
  if (!input.selection.empty() && !input.selection_items.empty()) {
    size_t at = IndexOf(model, kCmdSearchSelection);
    if (at == model.Count()) at = IndexOf(model, IDC_CONTENT_CONTEXT_COPY);
    if (at != model.Count()) {
      const size_t n = std::min<size_t>(input.selection_items.size(), kCmdFeatureExtraLast - kCmdFeatureExtraFirst + 1);
      for (size_t k = 0; k < n; ++k) {
        model.InsertItemAt(at + 1 + k, kCmdFeatureExtraFirst + static_cast<int>(k),
                           EscapeMnemonics(input.selection_items[k]));
      }
    }
  }

  // View source as a Veyra tab (Chromium's opens the page itself).
  if (size_t i = IndexOf(model, IDC_VIEW_SOURCE); i != model.Count()) {
    ReplaceAt(model, i, kCmdViewSource, model.LabelAt(i));
  }
  if (size_t i = IndexOf(model, IDC_CONTENT_CONTEXT_VIEWFRAMESOURCE); i != model.Count()) {
    ReplaceAt(model, i, kCmdViewFrameSource, model.LabelAt(i));
  }

  // WS-001: "Open link in split view" right after "Open link in new tab".
  if (input.link_split && input.has_link && input.link_openable) {
    if (size_t i = IndexOf(model, IDC_CONTENT_CONTEXT_OPENLINKNEWTAB); i != model.Count()) {
      model.InsertItemAt(i + 1, kCmdOpenLinkInSplit, "Open link in &split view");
    }
  }

  // Links: Veyra's words, and the profile submenu.
  constexpr size_t kNone = static_cast<size_t>(-1);
  size_t after_links = kNone;  // Where the profile submenu goes.
  if (size_t i = IndexOf(model, IDC_CONTENT_CONTEXT_OPENLINKOFFTHERECORD); i != model.Count()) {
    if (input.is_private || !input.link_openable) {
      model.RemoveAt(i);
    } else {
      model.SetLabelAt(i, "Open link in &private window");
      after_links = i + 1;
    }
  }
  if (after_links == kNone) {
    for (int id : {IDC_CONTENT_CONTEXT_OPENLINKNEWWINDOW, IDC_CONTENT_CONTEXT_OPENLINKNEWTAB}) {
      if (size_t i = IndexOf(model, id); i != model.Count()) {
        after_links = i + 1;
        break;
      }
    }
  }
  size_t link_extras = after_links;  // After the link items and the profile submenu.
  if (input.has_link && input.link_openable && !input.profiles.empty() &&
      after_links != kNone && after_links <= model.Count()) {
    link_extras = after_links + 1;
    std::unique_ptr<MenuModel> sub =
        model.InsertSubMenuAt(after_links, kCmdOpenLinkInProfile, "Open link in p&rofile");
    if (sub) {
      const size_t n = std::min<size_t>(input.profiles.size(),
                                        kCmdOpenLinkInProfileLast - kCmdOpenLinkInProfileFirst + 1);
      for (size_t k = 0; k < n; ++k) {
        sub->InsertItemAt(k, kCmdOpenLinkInProfileFirst + static_cast<int>(k),
                          EscapeMnemonics(input.profiles[k].name));
      }
    }
  }

  // UI-032: the page menu (no link, no selection, not editable: it has
  // Back) gets the dialog switch once the page showed a dialog.
  if ((input.page_had_dialog || input.dialogs_blocked) && IndexOf(model, IDC_BACK) != model.Count()) {
    const size_t at = model.Count();
    model.InsertSeparatorAt(at);
    if (input.dialogs_blocked) {
      model.InsertItemAt(at + 1, kCmdAllowDialogs, "Allow dialogs from this page");
    } else {
      model.InsertItemAt(at + 1, kCmdBlockDialogs, "Block dialogs from this page");
    }
  }

  // Features' page items (TRN-004 "Translate page") at the end of the page menu.
  const bool page_menu = IndexOf(model, IDC_BACK) != model.Count();
  if (page_menu && !input.page_items.empty()) {
    const size_t first = input.selection.empty() ? 0 : input.selection_items.size();
    const size_t at = model.Count();
    model.InsertSeparatorAt(at);
    for (size_t k = 0; k < input.page_items.size(); ++k) {
      const int id = kCmdFeatureExtraFirst + static_cast<int>(first + k);
      if (id > kCmdFeatureExtraLast) break;
      model.InsertItemAt(at + 1 + k, id, EscapeMnemonics(input.page_items[k]));
    }
  }

  // SYNC-012: "Send page to device" (or another feature's submenu) at the
  // end of the page menu; "Send link to device" after the link items.
  const bool link_menu = input.has_link && input.link_openable && link_extras != kNone && link_extras <= model.Count();
  // RL-001: plain feature items ("Add page to reading list") before the submenu.
  bool items_added = false;
  if (!input.feature_items.empty() && (page_menu || link_menu)) {
    size_t at = link_menu ? link_extras : model.Count();
    if (!link_menu) model.InsertSeparatorAt(at++);
    const size_t n = std::min<size_t>(input.feature_items.size(), kCmdFeatureItemLast - kCmdFeatureItemFirst + 1);
    for (size_t k = 0; k < n; ++k) {
      model.InsertItemAt(at + k, kCmdFeatureItemFirst + static_cast<int>(k), EscapeMnemonics(input.feature_items[k]));
    }
    if (link_menu) link_extras += n;
    items_added = !link_menu;
  }
  if (!input.feature_menu_label.empty() && !input.feature_menu_items.empty() && (page_menu || link_menu)) {
    const size_t at = link_menu ? link_extras : model.Count();
    if (!link_menu && !items_added) model.InsertSeparatorAt(at);
    if (std::unique_ptr<MenuModel> sub = model.InsertSubMenuAt(link_menu || items_added ? at : at + 1, kCmdFeatureMenu, input.feature_menu_label)) {
      const size_t n = std::min<size_t>(input.feature_menu_items.size(), kCmdFeatureMenuLast - kCmdFeatureMenuFirst + 1);
      for (size_t k = 0; k < n; ++k) {
        sub->InsertItemAt(k, kCmdFeatureMenuFirst + static_cast<int>(k), EscapeMnemonics(input.feature_menu_items[k]));
      }
    }
  }

  TidySeparators(model);
}

std::string SearchSelectionLabel(std::string_view engine_name, std::string_view selection) {
  // Collapse whitespace (newlines, tabs) into single spaces and trim.
  std::string text;
  bool space = false;
  for (char c : selection) {
    if (c == ' ' || c == '\n' || c == '\r' || c == '\t' || c == '\f' || c == '\v') {
      space = !text.empty();
      continue;
    }
    if (space) text.push_back(' ');
    space = false;
    text.push_back(c);
  }
  // At most kMaxSelectionLabel characters (code points), never cutting a
  // UTF-8 sequence.
  size_t bytes = 0;
  size_t chars = 0;
  while (bytes < text.size() && chars < kMaxSelectionLabel) {
    bytes += Utf8Length(static_cast<unsigned char>(text[bytes]));
    ++chars;
  }
  const bool cut = bytes < text.size();
  text.resize(std::min(bytes, text.size()));
  if (cut) text += "\xE2\x80\xA6";  // …
  const std::string engine = engine_name.empty() ? std::string("the web") : EscapeMnemonics(engine_name);
  return "&Search " + engine + " for \xE2\x80\x9C" + EscapeMnemonics(text) + "\xE2\x80\x9D";
}

std::string EngineNameFromTemplate(std::string_view search_template) {
  std::string_view t = search_template;
  const size_t scheme = t.find("://");
  if (scheme == std::string_view::npos) return {};
  t.remove_prefix(scheme + 3);
  const size_t end = t.find_first_of("/?#:");
  std::string host = Lower(t.substr(0, end));
  if (host.empty()) return {};
  if (host.rfind("www.", 0) == 0) host.erase(0, 4);
  static const std::pair<const char*, const char*> kKnown[] = {
      {"duckduckgo.com", "DuckDuckGo"},   {"google.com", "Google"},
      {"bing.com", "Bing"},               {"search.brave.com", "Brave Search"},
      {"startpage.com", "Startpage"},     {"ecosia.org", "Ecosia"},
      {"qwant.com", "Qwant"},             {"kagi.com", "Kagi"},
      {"search.yahoo.com", "Yahoo"},      {"wikipedia.org", "Wikipedia"},
      {"en.wikipedia.org", "Wikipedia"},
  };
  for (const auto& [known_host, name] : kKnown) {
    if (host == known_host) return name;
  }
  return host;
}

bool IsOpenableLinkUrl(std::string_view url) {
  for (std::string_view scheme : {"http://", "https://", "ftp://", "file://"}) {
    if (url.size() > scheme.size() && StartsWithLower(url, scheme)) return true;
  }
  return false;
}

int64_t ProfileForCommand(int command_id, const std::vector<ProfileChoice>& profiles) {
  if (command_id < kCmdOpenLinkInProfileFirst || command_id > kCmdOpenLinkInProfileLast) return 0;
  const size_t k = static_cast<size_t>(command_id - kCmdOpenLinkInProfileFirst);
  return k < profiles.size() ? profiles[k].id : 0;
}

int FeatureMenuIndex(int command_id) {
  if (command_id < kCmdFeatureMenuFirst || command_id > kCmdFeatureMenuLast) return -1;
  return command_id - kCmdFeatureMenuFirst;
}

int FeatureItemIndex(int command_id) {
  if (command_id < kCmdFeatureItemFirst || command_id > kCmdFeatureItemLast) return -1;
  return command_id - kCmdFeatureItemFirst;
}

int FeatureExtraIndex(int command_id) {
  if (command_id < kCmdFeatureExtraFirst || command_id > kCmdFeatureExtraLast) return -1;
  return command_id - kCmdFeatureExtraFirst;
}

LinkTarget RouteDisposition(Disposition disposition) {
  switch (disposition) {
    case Disposition::kNewForegroundTab:
    case Disposition::kSingletonTab:
    case Disposition::kSwitchToTab:
    case Disposition::kNewSplitView:
      return LinkTarget::kForegroundTab;
    case Disposition::kNewBackgroundTab:
      return LinkTarget::kBackgroundTab;
    case Disposition::kNewWindow:
      return LinkTarget::kNewWindow;
    case Disposition::kOffTheRecord:
      return LinkTarget::kPrivateWindow;
    default:
      // Current tab, popups (window.open with features: OnBeforePopup),
      // downloads, picture-in-picture: Chromium as usual.
      return LinkTarget::kDefault;
  }
}

void DialogGuard::OnNavigated(const std::string& origin) {
  if (origin == origin_) return;
  origin_ = origin;
  blocked_ = false;
  dialogs_ = 0;
}

bool DialogGuard::ShouldSuppress() {
  if (blocked_) {
    ++suppressed_;
    return true;
  }
  ++dialogs_;
  return false;
}

void DialogGuard::Block() { blocked_ = true; }

void DialogGuard::Allow() { blocked_ = false; }

std::string OriginOf(std::string_view url) {
  if (StartsWithLower(url, "file://")) return "file://";
  for (std::string_view scheme : {"http://", "https://"}) {
    if (!StartsWithLower(url, scheme)) continue;
    std::string_view rest = url.substr(scheme.size());
    const size_t end = rest.find_first_of("/?#");
    std::string_view authority = rest.substr(0, end);
    // Drop userinfo.
    if (const size_t at = authority.rfind('@'); at != std::string_view::npos) {
      authority.remove_prefix(at + 1);
    }
    if (authority.empty()) return {};
    return Lower(scheme) + Lower(authority);
  }
  return {};
}

}  // namespace veyra::page_basics
