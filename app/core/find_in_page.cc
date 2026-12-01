#include "app/core/find_in_page.h"

#include <algorithm>
#include <cmath>

namespace veyra::find_in_page {
namespace {

int Px(int dip, float scale) { return static_cast<int>(std::lround(dip * scale)); }

bool IsSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }

}  // namespace

TabFind* Session::Get(int tab_id) {
  auto it = tabs_.find(tab_id);
  return it == tabs_.end() ? nullptr : &it->second;
}

const TabFind* Session::Get(int tab_id) const {
  auto it = tabs_.find(tab_id);
  return it == tabs_.end() ? nullptr : &it->second;
}

TabFind& Session::Ensure(int tab_id) { return tabs_[tab_id]; }

void Session::Erase(int tab_id) { tabs_.erase(tab_id); }

std::string CleanText(std::string_view text) {
  std::string out(text.substr(0, std::min(text.size(), kMaxTextBytes)));
  if (text.size() > kMaxTextBytes) {
    // Never end inside a UTF-8 sequence: drop continuation bytes and the
    // lead byte of a sequence that was cut.
    size_t end = out.size();
    size_t lead = end;
    while (lead > 0 && (static_cast<unsigned char>(out[lead - 1]) & 0xC0) == 0x80) --lead;
    if (lead > 0) {
      const unsigned char c = static_cast<unsigned char>(out[lead - 1]);
      const size_t need = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
      if (need > 1 && end - (lead - 1) < need) end = lead - 1;
    }
    out.resize(end);
  }
  for (char& c : out) {
    if (static_cast<unsigned char>(c) < 0x20 || c == 0x7F) c = ' ';
  }
  return out;
}

std::string PrefillFromSelection(std::string_view selection) {
  size_t begin = 0;
  while (begin < selection.size() && IsSpace(selection[begin])) ++begin;
  selection.remove_prefix(begin);
  const size_t line_end = selection.find_first_of("\r\n");
  if (line_end != std::string_view::npos) selection = selection.substr(0, line_end);
  size_t end = selection.size();
  while (end > 0 && IsSpace(selection[end - 1])) --end;
  return CleanText(selection.substr(0, end));
}

bool SetText(TabFind& f, std::string_view text) {
  f.text = CleanText(text);
  ResetResults(f);
  return !f.text.empty();
}

std::optional<Request> StepRequest(const TabFind& f, bool forward) {
  if (f.text.empty()) return std::nullopt;
  Request r;
  r.text = f.text;
  r.forward = forward;
  // Chrome steps only within a search that is still running for this text;
  // anything else starts over (and lands on the first match).
  r.find_next = f.searched == f.text;
  return r;
}

void NoteSearch(TabFind& f, std::string_view text) {
  if (f.searched != text) {
    f.count = -1;
    f.ordinal = 0;
    f.match = {};
  }
  f.searched = std::string(text);
}

bool ApplyResult(TabFind& f, int identifier, int count, int ordinal, const window::Rect& match) {
  if (f.searched.empty() || identifier < f.last_id) return false;
  f.last_id = identifier;
  // Chromium reports -1 for "unchanged" in intermediate updates.
  if (count >= 0) f.count = count;
  if (ordinal >= 0) f.ordinal = ordinal;
  if (f.count >= 0) f.ordinal = std::clamp(f.ordinal, 0, f.count);
  if (!match.empty()) f.match = match;
  if (f.count == 0) f.match = {};
  return true;
}

void ResetResults(TabFind& f) {
  f.searched.clear();
  f.count = -1;
  f.ordinal = 0;
  f.match = {};
}

std::string CounterText(const TabFind& f) {
  if (f.text.empty() || f.searched.empty() || f.count < 0) return {};
  return std::to_string(f.count == 0 ? 0 : f.ordinal) + "/" + std::to_string(f.count);
}

bool CounterWarns(const TabFind& f) { return !f.text.empty() && !f.searched.empty() && f.count == 0; }

window::Rect BarBounds(const window::Rect& area_px, float scale, const window::Rect& match_px) {
  if (scale <= 0) scale = 1;
  const int top = Px(kBarTopDip, scale);
  const int right = Px(kBarRightDip, scale);
  const int left = Px(kBarLeftDip, scale);
  const int height = Px(kBarHeightDip, scale);
  const int width = std::min(Px(kBarWidthDip, scale), area_px.width - left - right);
  if (width < Px(kBarMinWidthDip, scale) || area_px.height < top + height) return {};
  window::Rect bar{area_px.right() - right - width, area_px.y + top, width, height};
  if (!match_px.empty() && !window::Intersect(bar, match_px).empty()) {
    const window::Rect other{area_px.x + left, bar.y, width, height};
    if (window::Intersect(other, match_px).empty()) bar = other;
  }
  return bar;
}

}  // namespace veyra::find_in_page
