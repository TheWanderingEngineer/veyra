#include "app/core/window_layout.h"

#include <algorithm>
#include <charconv>
#include <climits>
#include <cmath>

namespace veyra::window {

Rect Intersect(const Rect& a, const Rect& b) {
  const int x = std::max(a.x, b.x);
  const int y = std::max(a.y, b.y);
  const int r = std::min(a.right(), b.right());
  const int btm = std::min(a.bottom(), b.bottom());
  if (r <= x || btm <= y) return Rect{};
  return Rect{x, y, r - x, btm - y};
}

int64_t Area(const Rect& r) {
  return r.empty() ? 0 : static_cast<int64_t>(r.width) * r.height;
}

bool IsCaptionButton(FrameHit hit) {
  return hit == FrameHit::kMinimize || hit == FrameHit::kMaximize ||
         hit == FrameHit::kClose;
}

bool InDragRegions(const std::vector<DragRegion>& regions, int x, int y) {
  bool drag = false;
  for (const DragRegion& r : regions) {
    if (r.bounds.Contains(x, y)) drag = r.draggable;
  }
  return drag;
}

FrameHit HitTestFrame(const FrameGeometry& g, int x, int y) {
  if (!g.client.Contains(x, y)) return FrameHit::kNowhere;
  if (g.close.Contains(x, y)) return FrameHit::kClose;
  if (g.maximize.Contains(x, y)) return FrameHit::kMaximize;
  if (g.minimize.Contains(x, y)) return FrameHit::kMinimize;
  if (g.strip.Contains(x, y)) return FrameHit::kCaption;
  if (g.sidebar.Contains(x, y) &&
      InDragRegions(g.sidebar_regions, x - g.sidebar.x, y - g.sidebar.y)) {
    return FrameHit::kCaption;
  }
  return FrameHit::kClient;
}

FrameHit TopResizeHit(int x, int y, int client_width, int band, int corner,
                      bool maximized_or_fullscreen) {
  if (maximized_or_fullscreen || band <= 0 || y < 0 || y >= band || x < 0 ||
      x >= client_width) {
    return FrameHit::kClient;
  }
  if (x < corner) return FrameHit::kTopLeft;
  if (x >= client_width - corner) return FrameHit::kTopRight;
  return FrameHit::kTop;
}

bool IsValidSidebarWidth(int64_t width) {
  return width >= kSidebarMinWidth && width <= kSidebarMaxWidth;
}

int ClampSidebarWidth(int64_t width) {
  return static_cast<int>(
      std::clamp<int64_t>(width, kSidebarMinWidth, kSidebarMaxWidth));
}

TitleDoubleClick ParseTitleDoubleClick(std::string_view action, bool legacy_minimize) {
  if (action.empty()) return legacy_minimize ? TitleDoubleClick::kMinimize : TitleDoubleClick::kZoom;
  if (action == "Minimize") return TitleDoubleClick::kMinimize;
  if (action == "None") return TitleDoubleClick::kNone;
  return TitleDoubleClick::kZoom;  // "Maximize", "Fill" and anything newer.
}

int SidebarButtonsInset(int buttons_inset, bool fullscreen) {
  return fullscreen ? 0 : std::max(0, buttons_inset);
}

int StripLeadForButtons(int buttons_inset, int sidebar_width, bool fullscreen) {
  return std::max(0, SidebarButtonsInset(buttons_inset, fullscreen) - std::max(0, sidebar_width));
}

bool Placement::valid() const {
  return bounds.width > 0 && bounds.height > 0 &&
         bounds.width <= kMaxWindowExtent && bounds.height <= kMaxWindowExtent &&
         bounds.x > -kMaxWindowExtent && bounds.x < kMaxWindowExtent &&
         bounds.y > -kMaxWindowExtent && bounds.y < kMaxWindowExtent;
}

std::optional<ShowState> ShowStateFromInt(int64_t value) {
  switch (value) {
    case 0:
      return ShowState::kNormal;
    case 1:
      return ShowState::kMaximized;
    case 2:
      return ShowState::kFullscreen;
    default:
      return std::nullopt;
  }
}

std::string SerializePlacement(const Placement& p) {
  return std::to_string(p.bounds.x) + "," + std::to_string(p.bounds.y) + "," +
         std::to_string(p.bounds.width) + "," + std::to_string(p.bounds.height) +
         "," + std::to_string(static_cast<int>(p.state));
}

std::optional<Placement> ParsePlacement(std::string_view text) {
  int64_t values[5] = {};
  size_t count = 0;
  const char* p = text.data();
  const char* end = text.data() + text.size();
  while (count < 5) {
    auto [next, ec] = std::from_chars(p, end, values[count]);
    if (ec != std::errc() || next == p) return std::nullopt;
    ++count;
    p = next;
    if (count < 5) {
      if (p == end || *p != ',') return std::nullopt;
      ++p;
    }
  }
  if (p != end) return std::nullopt;
  for (int i = 0; i < 4; ++i) {
    if (values[i] < INT_MIN || values[i] > INT_MAX) return std::nullopt;
  }
  const std::optional<ShowState> state = ShowStateFromInt(values[4]);
  if (!state) return std::nullopt;
  Placement out;
  out.bounds = Rect{static_cast<int>(values[0]), static_cast<int>(values[1]),
                    static_cast<int>(values[2]), static_cast<int>(values[3])};
  out.state = *state;
  if (!out.valid()) return std::nullopt;
  return out;
}

Rect DefaultBounds(const Rect& wa) {
  const int width = std::max(1, std::min(1320, wa.width - 40));
  const int height = std::max(1, std::min(860, wa.height - 40));
  return Rect{wa.x + (wa.width - width) / 2, wa.y + (wa.height - height) / 2,
              width, height};
}

Rect CascadeBounds(const Rect& anchor, const Rect& wa) {
  Rect out = anchor;
  out.x += kCascadeStep;
  out.y += kCascadeStep;
  if (out.right() > wa.right() || out.bottom() > wa.bottom()) {
    // Like Windows' own cascading: back to the top-left corner.
    out.x = wa.x + kCascadeStep / 2;
    out.y = wa.y + kCascadeStep / 2;
  }
  return out;
}

namespace {

int64_t CenterDistance2(const Rect& a, const Rect& b) {
  const int64_t ax = a.x + a.width / 2, ay = a.y + a.height / 2;
  // Distance from a's center to the nearest point of b.
  const int64_t nx = std::clamp<int64_t>(ax, b.x, b.right());
  const int64_t ny = std::clamp<int64_t>(ay, b.y, b.bottom());
  return (ax - nx) * (ax - nx) + (ay - ny) * (ay - ny);
}

}  // namespace

Rect FitOnScreen(const Rect& bounds, const std::vector<Rect>& work_areas) {
  if (work_areas.empty()) return bounds;
  // The work area the window overlaps most; none: the nearest one.
  const Rect* target = nullptr;
  int64_t best_area = 0;
  for (const Rect& wa : work_areas) {
    const int64_t a = Area(Intersect(bounds, wa));
    if (a > best_area) {
      best_area = a;
      target = &wa;
    }
  }
  if (!target) {
    int64_t best = INT64_MAX;
    for (const Rect& wa : work_areas) {
      const int64_t d = CenterDistance2(bounds, wa);
      if (d < best) {
        best = d;
        target = &wa;
      }
    }
  }
  const Rect& wa = *target;
  Rect out = bounds;
  // Size: at least the minimum, at most the work area.
  out.width = std::clamp(out.width, std::min(kMinWindowWidth, wa.width), wa.width);
  out.height = std::clamp(out.height, std::min(kMinWindowHeight, wa.height), wa.height);
  // The title strip must be reachable: not above the work area, not below
  // its bottom edge.
  out.y = std::clamp(out.y, wa.y, wa.bottom() - kStripHeight);
  // Enough of it visible horizontally to grab it.
  const int min_visible = std::min(kMinVisible, out.width);
  out.x = std::clamp(out.x, wa.x - out.width + min_visible,
                     wa.right() - min_visible);
  // Mostly off this monitor (e.g. the monitor it was on is gone and only
  // a sliver overlaps): move it fully onto it.
  if (Area(Intersect(out, wa)) * 2 < Area(out)) {
    out.x = std::clamp(out.x, wa.x, wa.right() - out.width);
    out.y = std::clamp(out.y, wa.y, wa.bottom() - out.height);
  }
  return out;
}

int CaptionGlyphPixels(float scale) {
  return std::max(1, static_cast<int>(std::lround(kCaptionGlyphDip * scale)));
}

int CaptionGlyphStroke(float scale) {
  return std::max(1, static_cast<int>(std::floor(scale + 0.01f)));
}

std::vector<uint32_t> DrawCaptionGlyph(CaptionGlyph glyph, int size, int stroke,
                                       uint32_t argb) {
  std::vector<uint32_t> out(static_cast<size_t>(size) * size, 0);
  if (size <= 0 || stroke <= 0) return out;
  const double n = size, w = stroke;
  // Square outline [x0, x1) x [y0, y1) with stroke |w|.
  auto outline = [w](double x, double y, double x0, double y0, double x1, double y1) {
    const bool in = x >= x0 && x < x1 && y >= y0 && y < y1;
    const bool inner = x >= x0 + w && x < x1 - w && y >= y0 + w && y < y1 - w;
    return in && !inner;
  };
  // Restore: the front window is offset down-left by about 20 % of the box.
  const double o = std::max(2.0, std::round(n * 0.2));
  auto inside = [&](double x, double y) {
    switch (glyph) {
      case CaptionGlyph::kMinimize: {
        const double top = std::floor(n / 2.0);
        return y >= top && y < top + w;
      }
      case CaptionGlyph::kMaximize:
        return outline(x, y, 0, 0, n, n);
      case CaptionGlyph::kRestore: {
        const bool front = outline(x, y, 0, o, n - o, n);
        const bool front_area = x >= 0 && x < n - o && y >= o && y < n;
        return front || (!front_area && outline(x, y, o, 0, n, n - o));
      }
      case CaptionGlyph::kClose: {
        // Two diagonals through the box, |w| thick.
        const double half = w * 0.55;
        return std::abs(x - y) <= half * 1.4142 || std::abs(x + y - n) <= half * 1.4142;
      }
    }
    return false;
  };
  const uint32_t alpha = argb >> 24;
  const uint32_t red = (argb >> 16) & 0xFF, green = (argb >> 8) & 0xFF, blue = argb & 0xFF;
  constexpr int kSamples = 4;
  for (int py = 0; py < size; ++py) {
    for (int px = 0; px < size; ++px) {
      int hits = 0;
      for (int sy = 0; sy < kSamples; ++sy) {
        for (int sx = 0; sx < kSamples; ++sx) {
          if (inside(px + (sx + 0.5) / kSamples, py + (sy + 0.5) / kSamples)) ++hits;
        }
      }
      if (!hits) continue;
      const uint32_t a = alpha * hits / (kSamples * kSamples);
      out[static_cast<size_t>(py) * size + px] =
          (a << 24) | ((red * a / 255) << 16) | ((green * a / 255) << 8) | (blue * a / 255);
    }
  }
  return out;
}

// ------------------------------------------------------------- split view

namespace {

int DipToPx(int dip, float scale) {
  return std::max(0, static_cast<int>(std::lround(dip * (scale > 0 ? scale : 1.0f))));
}

Rect InsetRect(const Rect& r, int by) {
  return Rect{r.x + by, r.y + by, std::max(0, r.width - 2 * by), std::max(0, r.height - 2 * by)};
}

}  // namespace

int ClampSplitRatio(int ratio, int extent_px, bool vertical, float scale) {
  ratio = std::clamp(ratio, kSplitRatioMin, kSplitRatioMax);
  const int room = extent_px - DipToPx(kSplitGapDip, scale);
  const int min_pane =
      DipToPx((vertical ? kSplitMinPaneHeightDip : kSplitMinPaneDip) + 2 * kSplitRingDip, scale);
  // No room for two minimum panes: halves (each gets what there is).
  if (room <= 0 || room < 2 * min_pane) return kSplitRatioDefault;
  const int lo = static_cast<int>((static_cast<int64_t>(min_pane) * 1000 + room - 1) / room);
  return std::clamp(ratio, std::max(lo, kSplitRatioMin), std::min(1000 - lo, kSplitRatioMax));
}

SplitGeometry LayoutSplit(const Rect& area, int ratio, bool vertical, float scale) {
  SplitGeometry g;
  const int extent = std::max(0, vertical ? area.height : area.width);
  const int gap = std::min(DipToPx(kSplitGapDip, scale), extent);
  const int room = extent - gap;
  const int r = ClampSplitRatio(ratio, extent, vertical, scale);
  const int a = static_cast<int>((static_cast<int64_t>(room) * r + 500) / 1000);
  const int b = room - a;
  if (vertical) {
    g.first_slot = Rect{area.x, area.y, area.width, a};
    g.divider = Rect{area.x, area.y + a, area.width, gap};
    g.second_slot = Rect{area.x, area.y + a + gap, area.width, b};
  } else {
    g.first_slot = Rect{area.x, area.y, a, area.height};
    g.divider = Rect{area.x + a, area.y, gap, area.height};
    g.second_slot = Rect{area.x + a + gap, area.y, b, area.height};
  }
  const int ring = DipToPx(kSplitRingDip, scale);
  g.first = InsetRect(g.first_slot, ring);
  g.second = InsetRect(g.second_slot, ring);
  return g;
}

int SplitRatioAt(int pos_px, const Rect& area, bool vertical, float scale) {
  const int extent = std::max(0, vertical ? area.height : area.width);
  const int gap = std::min(DipToPx(kSplitGapDip, scale), extent);
  const int room = extent - gap;
  if (room <= 0) return kSplitRatioDefault;
  const int64_t first = static_cast<int64_t>(pos_px) - gap / 2;
  const int64_t ratio = (first * 1000 + room / 2) / room;
  return ClampSplitRatio(static_cast<int>(std::clamp<int64_t>(ratio, 0, 1000)), extent, vertical, scale);
}

SplitZone SplitDropZoneAt(int x, int y, const Rect& area) {
  if (area.empty() || !area.Contains(x, y)) return SplitZone::kNone;
  const int edge = static_cast<int>(static_cast<int64_t>(area.width) * kSplitDropEdgePermille / 1000);
  if (x < area.x + edge) return SplitZone::kLeft;
  if (x >= area.right() - edge) return SplitZone::kRight;
  return SplitZone::kNone;
}

PreviewGeometry LayoutPreview(int area_width_dip, int area_height_dip) {
  PreviewGeometry g;
  const int max_w = std::max(0, area_width_dip - 2 * kPreviewMarginDip);
  const int max_h = std::max(0, area_height_dip - 2 * kPreviewMarginDip);
  const int w = std::clamp(static_cast<int>(std::lround(area_width_dip * 0.75)),
                           std::min(kPreviewMinWidthDip, max_w), max_w);
  const int h = std::clamp(static_cast<int>(std::lround(area_height_dip * 0.86)),
                           std::min(kPreviewMinHeightDip, max_h), max_h);
  g.card = Rect{(area_width_dip - w) / 2, (area_height_dip - h) / 2, w, h};
  // The card's 1 DIP border stays visible around the page.
  g.page = Rect{g.card.x + 1, g.card.y + kPreviewHeaderDip, std::max(0, w - 2),
                std::max(0, h - kPreviewHeaderDip - 1)};
  return g;
}

std::optional<uint32_t> ParseHexColor(std::string_view text) {
  if (text.size() != 7 || text[0] != '#') return std::nullopt;
  uint32_t rgb = 0;
  for (size_t i = 1; i < 7; ++i) {
    const char c = text[i];
    int v;
    if (c >= '0' && c <= '9') {
      v = c - '0';
    } else if (c >= 'a' && c <= 'f') {
      v = c - 'a' + 10;
    } else if (c >= 'A' && c <= 'F') {
      v = c - 'A' + 10;
    } else {
      return std::nullopt;
    }
    rgb = (rgb << 4) | static_cast<uint32_t>(v);
  }
  return 0xFF000000u | rgb;
}

uint32_t WithAlpha(uint32_t argb, uint8_t alpha) {
  return (argb & 0x00FFFFFFu) | (static_cast<uint32_t>(alpha) << 24);
}

}  // namespace veyra::window
