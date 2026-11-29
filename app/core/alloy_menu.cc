#include "app/core/alloy_menu.h"

#include <algorithm>
#include <utility>

namespace veyra::alloy_menu {
namespace {

using Kind = Item::Kind;

Item Cmd(int id, std::string label, bool enabled = true) {
  Item item;
  item.id = id;
  item.label = std::move(label);
  item.enabled = enabled;
  return item;
}

Item Separator() {
  Item item;
  item.kind = Kind::kSeparator;
  return item;
}

Item SubMenu(int id, std::string label, std::vector<Item> items) {
  Item item;
  item.kind = Kind::kSubMenu;
  item.id = id;
  item.label = std::move(label);
  item.items = std::move(items);
  return item;
}

// Text shown as is ("&" is a mnemonic marker in menu labels).
std::string Escape(const std::string& text) {
  std::string out;
  out.reserve(text.size());
  for (char c : text) {
    if (c == '&') out.push_back('&');
    out.push_back(c);
  }
  return out;
}

// Drops leading, trailing and doubled separators.
void Tidy(std::vector<Item>* items) {
  std::vector<Item> out;
  for (Item& item : *items) {
    if (item.kind == Kind::kSeparator && (out.empty() || out.back().kind == Kind::kSeparator)) continue;
    out.push_back(std::move(item));
  }
  while (!out.empty() && out.back().kind == Kind::kSeparator) out.pop_back();
  *items = std::move(out);
}

std::vector<Item> ProfileItems(const std::vector<page_basics::ProfileChoice>& profiles) {
  std::vector<Item> items;
  const size_t n = std::min<size_t>(
      profiles.size(), page_basics::kCmdOpenLinkInProfileLast - page_basics::kCmdOpenLinkInProfileFirst + 1);
  for (size_t k = 0; k < n; ++k) {
    items.push_back(Cmd(page_basics::kCmdOpenLinkInProfileFirst + static_cast<int>(k), Escape(profiles[k].name)));
  }
  return items;
}

std::vector<Item> FeatureItems(const std::vector<std::string>& labels) {
  std::vector<Item> items;
  const size_t n = std::min<size_t>(labels.size(),
                                    page_basics::kCmdFeatureMenuLast - page_basics::kCmdFeatureMenuFirst + 1);
  for (size_t k = 0; k < n; ++k) {
    items.push_back(Cmd(page_basics::kCmdFeatureMenuFirst + static_cast<int>(k), Escape(labels[k])));
  }
  return items;
}

}  // namespace

bool Build(const Input& in, std::vector<Item>* out) {
  out->clear();
  if (in.editable) return false;
  std::vector<Item>& m = *out;
  const bool has_feature_menu = !in.feature_menu_label.empty() && !in.feature_menu_items.empty();

  // Links.
  const bool link = !in.link_url.empty();
  const bool link_openable = link && page_basics::IsOpenableLinkUrl(in.link_url);
  if (link_openable) {
    m.push_back(Cmd(kOpenLinkInNewTab, "Open Link in New &Tab"));
    m.push_back(Cmd(kOpenLinkInNewWindow, "Open Link in New &Window"));
    // A private window's links stay private anyway (INC-001).
    if (!in.is_private) m.push_back(Cmd(kOpenLinkInPrivateWindow, "Open Link in &Private Window"));
    if (!in.profiles.empty()) {
      m.push_back(SubMenu(page_basics::kCmdOpenLinkInProfile, "Open Link in P&rofile", ProfileItems(in.profiles)));
    }
    if (has_feature_menu) {
      m.push_back(SubMenu(page_basics::kCmdFeatureMenu, Escape(in.feature_menu_label),
                          FeatureItems(in.feature_menu_items)));
    }
    m.push_back(Separator());
    m.push_back(Cmd(kSaveLinkAs, "Save Lin&k As\xE2\x80\xA6"));
  }
  if (link) {
    m.push_back(Cmd(kCopyLinkAddress, "Copy Link A&ddress"));
    m.push_back(Separator());
  }

  // Images, videos and audio with a source that can be opened (http, https,
  // file; streams such as YouTube's blob: sources have none).
  const bool media = in.media != Media::kNone && page_basics::IsOpenableLinkUrl(in.media_url);
  if (media) {
    const char* noun = in.media == Media::kImage ? "Image" : in.media == Media::kVideo ? "Video" : "Audio";
    m.push_back(Cmd(kOpenMediaInNewTab, std::string("Open ") + noun + " in New Tab"));
    m.push_back(Cmd(kSaveMediaAs, std::string("Save ") + noun + " As\xE2\x80\xA6"));
    m.push_back(Cmd(kCopyMediaAddress, std::string("Copy ") + noun + " Address"));
    m.push_back(Separator());
  }

  // Selected text.
  const bool selection = in.selection.find_first_not_of(" \t\r\n\f\v") != std::string::npos;
  if (selection) {
    m.push_back(Cmd(kCefCopy, "&Copy"));
    m.push_back(Cmd(page_basics::kCmdSearchSelection,
                        page_basics::SearchSelectionLabel(in.engine_name, in.selection)));
    m.push_back(Separator());
  }

  // The page itself (nothing more specific under the pointer; a video
  // streamed from a blob: source, like YouTube's, counts as the page).
  if (!link && !media && !selection) {
    m.push_back(Cmd(kCefBack, "&Back", in.can_go_back));
    m.push_back(Cmd(kCefForward, "&Forward", in.can_go_forward));
    m.push_back(Cmd(kCefReload, "&Reload"));
    m.push_back(Separator());
    m.push_back(Cmd(kCefPrint, "&Print\xE2\x80\xA6"));
    m.push_back(Separator());
    m.push_back(Cmd(page_basics::kCmdViewSource, "&View Page Source"));
    if (in.in_frame) m.push_back(Cmd(page_basics::kCmdViewFrameSource, "View &Frame Source"));
    if (in.page_had_dialog || in.dialogs_blocked) {
      m.push_back(Separator());
      m.push_back(in.dialogs_blocked ? Cmd(page_basics::kCmdAllowDialogs, "Allow dialogs from this page")
                                     : Cmd(page_basics::kCmdBlockDialogs, "Block dialogs from this page"));
    }
    if (has_feature_menu) {
      m.push_back(Separator());
      m.push_back(SubMenu(page_basics::kCmdFeatureMenu, Escape(in.feature_menu_label),
                          FeatureItems(in.feature_menu_items)));
    }
  }

  m.push_back(Separator());
  m.push_back(Cmd(kInspect, "I&nspect"));
  Tidy(out);
  return true;
}

}  // namespace veyra::alloy_menu
