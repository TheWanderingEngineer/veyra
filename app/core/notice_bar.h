// The notice bar of a browser window: one calm line above the page with up
// to two action buttons and a close button, built from native CEF Views
// controls (no web page, no renderer, nothing added to the sidebar bundle).
// Used for messages that must not block browsing (REL-004, REL-005, REL-009:
// "a database could not be opened", "the disk is full") and for a page that
// stopped responding (SES-006: Wait / Close page, scoped to its tab), and for
// the offer to turn hardware acceleration off after repeated GPU process
// crashes (SES-005), and for a page that put a command on the clipboard
// (SAFE-004, app/features/clipguard: amber for a command, red for a hidden
// one; the text may take two lines).
//
// The bar sits between the title strip and the tab area of the window's
// content panel and is hidden when empty; while shown the tab area (and the
// page) is that much shorter instead of being covered.
//
// UI thread only. The window decides which notice is shown (newest that
// applies to the active tab); this class only renders one and reports
// clicks.
// Covers: SES-005, SES-006, REL-004, REL-005, REL-009, SAFE-004

#pragma once

#include <functional>
#include <string>
#include <vector>

#include "app/features/feature.h"  // NoticeStyle
#include "include/views/cef_label_button.h"
#include "include/views/cef_panel.h"

namespace veyra {

class NoticeBar : public CefButtonDelegate {
 public:
  // |on_click| receives the shown notice's id and the action index, or -1
  // for the close button.
  using ClickHandler = std::function<void(const std::string& id, int action)>;

  explicit NoticeBar(ClickHandler on_click);

  CefRefPtr<CefPanel> panel() const { return panel_; }

  // Shows |text| (one line, or two separated by '\n') with buttons
  // |actions| (at most 2 are used) for notice |id|, in |style|.
  void Show(const std::string& id, const std::string& text,
            const std::vector<std::string>& actions,
            NoticeStyle style = NoticeStyle::kCalm);
  void Hide();
  bool visible() const { return !id_.empty(); }
  const std::string& id() const { return id_; }
  const std::string& text() const { return text_; }
  const std::vector<std::string>& actions() const { return actions_; }
  NoticeStyle style() const { return style_; }

  // Theme colors of the window chrome (ARGB).
  void SetColors(uint32_t background, uint32_t text);

  // CefButtonDelegate
  void OnButtonPressed(CefRefPtr<CefButton> button) override;

 private:
  void ApplyColors();

  ClickHandler on_click_;
  CefRefPtr<CefPanel> panel_;
  CefRefPtr<CefPanel> lines_;  // The text: one or two labels, stacked.
  CefRefPtr<CefLabelButton> label_;
  CefRefPtr<CefLabelButton> label2_;
  CefRefPtr<CefLabelButton> buttons_[2];
  CefRefPtr<CefLabelButton> close_;
  std::string id_;
  std::string text_;
  std::vector<std::string> actions_;
  NoticeStyle style_ = NoticeStyle::kCalm;
  uint32_t background_ = 0xFFF4F4F8;
  uint32_t text_color_ = 0xFF14131B;

  IMPLEMENT_REFCOUNTING(NoticeBar);
};

}  // namespace veyra
