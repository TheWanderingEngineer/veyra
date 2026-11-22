#include "app/core/notice_bar.h"

#include <algorithm>

#include "include/views/cef_box_layout.h"

namespace veyra {
namespace {

constexpr char kFont[] = "Segoe UI Variable Text, Segoe UI, system-ui, 13px";
constexpr int kHeight = 36;
constexpr int kCloseId = 100;

// Opaque mix of two ARGB colors: |amount| of |b| over |a| (0..255).
uint32_t Mix(uint32_t a, uint32_t b, uint32_t amount) {
  auto channel = [&](int shift) {
    const uint32_t ca = (a >> shift) & 0xFF;
    const uint32_t cb = (b >> shift) & 0xFF;
    return ((ca * (255 - amount) + cb * amount) / 255) << shift;
  };
  return 0xFF000000u | channel(16) | channel(8) | channel(0);
}

CefRefPtr<CefLabelButton> MakeButton(CefRefPtr<CefButtonDelegate> delegate, int id) {
  CefRefPtr<CefLabelButton> b = CefLabelButton::CreateLabelButton(delegate, CefString());
  b->SetID(id);
  b->SetFontList(kFont);
  b->SetHorizontalAlignment(CEF_HORIZONTAL_ALIGNMENT_CENTER);
  b->SetMinimumSize(CefSize(0, 26));
  b->SetFocusable(true);  // Reachable with the keyboard (UI-030).
  return b;
}

}  // namespace

NoticeBar::NoticeBar(ClickHandler on_click) : on_click_(std::move(on_click)) {
  panel_ = CefPanel::CreatePanel(nullptr);
  CefBoxLayoutSettings row;
  row.horizontal = true;
  row.inside_border_insets = CefInsets(5, 12, 5, 8);
  row.between_child_spacing = 8;
  row.cross_axis_alignment = CEF_AXIS_ALIGNMENT_CENTER;
  row.minimum_cross_axis_size = kHeight;
  CefRefPtr<CefBoxLayout> layout = panel_->SetToBoxLayout(row);

  label_ = CefLabelButton::CreateLabelButton(this, CefString());
  label_->SetFontList(kFont);
  label_->SetHorizontalAlignment(CEF_HORIZONTAL_ALIGNMENT_LEFT);
  label_->SetEnabled(false);  // Text only.
  label_->SetFocusable(false);
  label_->SetInkDropEnabled(false);
  panel_->AddChildView(label_);
  layout->SetFlexForView(label_, 1);
  for (int i = 0; i < 2; ++i) {
    buttons_[i] = MakeButton(this, i + 1);
    buttons_[i]->SetVisible(false);
    panel_->AddChildView(buttons_[i]);
  }
  close_ = MakeButton(this, kCloseId);
  close_->SetText("\xC3\x97");  // U+00D7 multiplication sign as the close glyph.
  close_->SetAccessibleName("Close this message");
  close_->SetTooltipText("Close");
  close_->SetMinimumSize(CefSize(28, 26));
  panel_->AddChildView(close_);
  panel_->SetVisible(false);
  ApplyColors();
}

void NoticeBar::Show(const std::string& id, const std::string& text,
                     const std::vector<std::string>& actions) {
  id_ = id;
  text_ = text;
  actions_.assign(actions.begin(), actions.begin() + std::min<size_t>(actions.size(), 2));
  label_->SetText(text);
  label_->SetAccessibleName(text);
  for (int i = 0; i < 2; ++i) {
    const bool used = i < static_cast<int>(actions_.size());
    buttons_[i]->SetVisible(used);
    if (used) buttons_[i]->SetText(actions_[i]);
  }
  ApplyColors();
  panel_->SetVisible(true);
  panel_->InvalidateLayout();
}

void NoticeBar::Hide() {
  id_.clear();
  text_.clear();
  actions_.clear();
  panel_->SetVisible(false);
}

void NoticeBar::SetColors(uint32_t background, uint32_t text) {
  background_ = background;
  text_color_ = text;
  ApplyColors();
}

void NoticeBar::ApplyColors() {
  const uint32_t bar = Mix(background_, text_color_, 0x14);
  panel_->SetBackgroundColor(bar);
  label_->SetBackgroundColor(bar);
  label_->SetTextColor(CEF_BUTTON_STATE_DISABLED, text_color_);
  const uint32_t button = Mix(background_, text_color_, 0x24);
  for (CefRefPtr<CefLabelButton> b : {buttons_[0], buttons_[1], close_}) {
    b->SetBackgroundColor(b == close_ ? bar : button);
    b->SetEnabledTextColors(text_color_);
  }
}

void NoticeBar::OnButtonPressed(CefRefPtr<CefButton> button) {
  if (id_.empty() || !on_click_) return;
  const int view_id = button->GetID();
  const int action = view_id == kCloseId ? -1 : view_id - 1;
  if (action >= static_cast<int>(actions_.size())) return;
  // Copy: the handler usually hides this notice (clears id_).
  const std::string id = id_;
  on_click_(id, action);
}

}  // namespace veyra
