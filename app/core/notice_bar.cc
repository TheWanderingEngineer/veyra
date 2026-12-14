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

// SAFE-004 styles: fixed colors that read the same in light and dark themes
// (amber with dark text; red with white text).
constexpr uint32_t kWarningBar = 0xFFFBE3A1;
constexpr uint32_t kWarningText = 0xFF3A2A00;
constexpr uint32_t kWarningButton = 0xFFF2CD62;
constexpr uint32_t kDangerBar = 0xFFC62828;
constexpr uint32_t kDangerText = 0xFFFFFFFF;
constexpr uint32_t kDangerButton = 0xFF9E1B1B;

CefRefPtr<CefLabelButton> MakeTextLabel(CefRefPtr<CefButtonDelegate> delegate) {
  CefRefPtr<CefLabelButton> l = CefLabelButton::CreateLabelButton(delegate, CefString());
  l->SetFontList(kFont);
  l->SetHorizontalAlignment(CEF_HORIZONTAL_ALIGNMENT_LEFT);
  l->SetEnabled(false);  // Text only.
  l->SetFocusable(false);
  l->SetInkDropEnabled(false);
  return l;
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

  // The text: a column of one or two lines (SAFE-004 notices say what
  // happened, then what to do).
  lines_ = CefPanel::CreatePanel(nullptr);
  CefBoxLayoutSettings column;
  column.horizontal = false;
  column.cross_axis_alignment = CEF_AXIS_ALIGNMENT_STRETCH;
  lines_->SetToBoxLayout(column);
  label_ = MakeTextLabel(this);
  label2_ = MakeTextLabel(this);
  label2_->SetVisible(false);
  lines_->AddChildView(label_);
  lines_->AddChildView(label2_);
  panel_->AddChildView(lines_);
  layout->SetFlexForView(lines_, 1);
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
                     const std::vector<std::string>& actions, NoticeStyle style) {
  id_ = id;
  text_ = text;
  style_ = style;
  actions_.assign(actions.begin(), actions.begin() + std::min<size_t>(actions.size(), 2));
  const size_t nl = text.find('\n');
  const std::string first = text.substr(0, nl);
  const std::string second = nl == std::string::npos ? std::string() : text.substr(nl + 1);
  label_->SetText(first);
  label_->SetAccessibleName(text);  // Screen readers get both lines at once.
  label2_->SetText(second);
  label2_->SetVisible(!second.empty());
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
  style_ = NoticeStyle::kCalm;
  panel_->SetVisible(false);
}

void NoticeBar::SetColors(uint32_t background, uint32_t text) {
  background_ = background;
  text_color_ = text;
  ApplyColors();
}

void NoticeBar::ApplyColors() {
  uint32_t bar = Mix(background_, text_color_, 0x14);
  uint32_t text = text_color_;
  uint32_t button = Mix(background_, text_color_, 0x24);
  if (style_ == NoticeStyle::kWarning) {
    bar = kWarningBar;
    text = kWarningText;
    button = kWarningButton;
  } else if (style_ == NoticeStyle::kDanger) {
    bar = kDangerBar;
    text = kDangerText;
    button = kDangerButton;
  }
  panel_->SetBackgroundColor(bar);
  lines_->SetBackgroundColor(bar);
  for (CefRefPtr<CefLabelButton> l : {label_, label2_}) {
    l->SetBackgroundColor(bar);
    l->SetTextColor(CEF_BUTTON_STATE_DISABLED, text);
  }
  for (CefRefPtr<CefLabelButton> b : {buttons_[0], buttons_[1], close_}) {
    b->SetBackgroundColor(b == close_ ? bar : button);
    b->SetEnabledTextColors(text);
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
