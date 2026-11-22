#include "app/core/bookmarks_bar.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>

namespace veyra::bookmarks_bar {
namespace {

char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

bool StartsWithNoCase(std::string_view s, std::string_view prefix) {
  if (s.size() < prefix.size()) return false;
  for (size_t i = 0; i < prefix.size(); ++i) {
    if (Lower(s[i]) != Lower(prefix[i])) return false;
  }
  return true;
}

int Base64Value(char c) {
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  if (c == '+') return 62;
  if (c == '/') return 63;
  return -1;
}

std::optional<std::string> Base64Decode(std::string_view in) {
  std::string out;
  out.reserve(in.size() * 3 / 4);
  uint32_t acc = 0;
  int bits = 0;
  size_t padding = 0;
  for (char c : in) {
    if (c == '=') {
      ++padding;
      continue;
    }
    if (padding) return std::nullopt;  // Data after padding.
    const int v = Base64Value(c);
    if (v < 0) return std::nullopt;
    acc = (acc << 6) | static_cast<uint32_t>(v);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back(static_cast<char>((acc >> bits) & 0xFF));
    }
  }
  if (padding > 2) return std::nullopt;
  return out;
}

// Distance from (px, py) to the segment (ax, ay)-(bx, by).
double SegmentDistance(double px, double py, double ax, double ay, double bx, double by) {
  const double dx = bx - ax, dy = by - ay;
  const double len2 = dx * dx + dy * dy;
  double t = len2 > 0 ? ((px - ax) * dx + (py - ay) * dy) / len2 : 0;
  t = std::clamp(t, 0.0, 1.0);
  const double ex = ax + t * dx - px, ey = ay + t * dy - py;
  return std::sqrt(ex * ex + ey * ey);
}

struct Point {
  double x, y;
};

// Is (x, y) within |half| of the polyline through |points| (16-unit grid)?
bool OnPolyline(double x, double y, std::initializer_list<Point> points, double half,
                bool closed) {
  const Point* p = points.begin();
  const size_t n = points.size();
  for (size_t i = 0; i + 1 < n + (closed ? 1 : 0); ++i) {
    const Point& a = p[i];
    const Point& b = p[(i + 1) % n];
    if (SegmentDistance(x, y, a.x, a.y, b.x, b.y) <= half) return true;
  }
  return false;
}

}  // namespace

size_t FitCount(const std::vector<int>& widths, int available, int spacing, int chevron) {
  long long used = 0;
  size_t count = 0;
  for (; count < widths.size(); ++count) {
    const long long need = std::max(0, widths[count]) + (count ? spacing : 0);
    if (used + need > available) break;
    used += need;
  }
  if (count == widths.size()) return count;
  // Make room for the chevron at the end.
  while (count > 0 && used + spacing + chevron > available) {
    --count;
    used -= std::max(0, widths[count]) + (count ? spacing : 0);
  }
  return count;
}

std::string HostOf(std::string_view url) {
  const size_t scheme_end = url.find("://");
  if (scheme_end == std::string_view::npos || scheme_end == 0) return {};
  std::string_view rest = url.substr(scheme_end + 3);
  rest = rest.substr(0, rest.find_first_of("/?#"));
  if (const size_t at = rest.rfind('@'); at != std::string_view::npos) rest = rest.substr(at + 1);
  if (!rest.empty() && rest.front() == '[') {
    const size_t close = rest.find(']');
    rest = close == std::string_view::npos ? std::string_view() : rest.substr(0, close + 1);
  } else if (const size_t colon = rest.find(':'); colon != std::string_view::npos) {
    rest = rest.substr(0, colon);
  }
  std::string host;
  host.reserve(rest.size());
  for (char c : rest) host.push_back(Lower(c));
  if (host.rfind("www.", 0) == 0 && host.size() > 4) host.erase(0, 4);
  return host;
}

std::string Label(const Item& item, size_t max_chars) {
  std::string text;
  bool space = false;
  for (unsigned char c : item.title) {
    if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v') {
      space = !text.empty();
      continue;
    }
    if (c < 0x20 || c == 0x7F) continue;
    if (space) text.push_back(' ');
    space = false;
    text.push_back(static_cast<char>(c));
  }
  if (text.empty()) text = HostOf(item.url);
  if (text.empty()) text = item.url;
  if (text.empty()) text = "(untitled)";
  // Cut at a character boundary (UTF-8 continuation bytes are 10xxxxxx).
  size_t chars = 0;
  for (size_t i = 0; i < text.size(); ++i) {
    if ((static_cast<unsigned char>(text[i]) & 0xC0) == 0x80) continue;
    if (chars == max_chars) {
      text.resize(i);
      while (!text.empty() && text.back() == ' ') text.pop_back();
      return text + "\xE2\x80\xA6";  // "…"
    }
    ++chars;
  }
  return text;
}

size_t CountNodes(const std::vector<Item>& items) {
  size_t n = 0;
  for (const Item& item : items) n += 1 + CountNodes(item.children);
  return n;
}

std::optional<std::string> PngFromDataUrl(std::string_view data_url) {
  constexpr std::string_view kPrefix = "data:image/png;base64,";
  if (!StartsWithNoCase(data_url, kPrefix)) return std::nullopt;
  std::optional<std::string> png = Base64Decode(data_url.substr(kPrefix.size()));
  if (!png || PngWidth(*png) <= 0) return std::nullopt;
  return png;
}

int PngWidth(std::string_view png) {
  // 8-byte signature, then the IHDR chunk: length (4), "IHDR", width (4, BE).
  constexpr std::string_view kSignature = "\x89PNG\r\n\x1a\n";
  if (png.size() < 24 || png.substr(0, 8) != kSignature || png.substr(12, 4) != "IHDR") return 0;
  uint32_t w = 0;
  for (size_t i = 16; i < 20; ++i) w = (w << 8) | static_cast<unsigned char>(png[i]);
  return w > 0 && w <= 4096 ? static_cast<int>(w) : 0;
}

std::vector<uint32_t> DrawGlyph(Glyph glyph, int size, uint32_t argb) {
  std::vector<uint32_t> out(static_cast<size_t>(std::max(size, 0)) * std::max(size, 0), 0);
  if (size <= 0) return out;
  // Shapes on a 16-unit grid, stroked 1.4 units (at least one pixel).
  const double unit = size / 16.0;
  const double half = std::max(0.7, 1.4 * unit / 2.0) / unit;
  auto inside = [&](double x, double y) {
    switch (glyph) {
      case Glyph::kFolder:
        return OnPolyline(x, y, {{1.75, 3.25}, {6.0, 3.25}, {7.5, 4.75}, {14.25, 4.75},
                                 {14.25, 12.75}, {1.75, 12.75}},
                          half, /*closed=*/true);
      case Glyph::kPage: {
        // A globe: circle, equator and one meridian (an ellipse).
        const double dx = x - 8.0, dy = y - 8.0;
        const double r = std::sqrt(dx * dx + dy * dy);
        if (std::abs(r - 6.0) <= half) return true;
        if (std::abs(dy) <= half && std::abs(dx) <= 6.0) return true;
        const double e = std::sqrt((dx * dx) / (2.6 * 2.6) + (dy * dy) / 36.0);
        return std::abs(e - 1.0) * 2.6 <= half;
      }
      case Glyph::kChevron:
        return OnPolyline(x, y, {{4.0, 4.5}, {7.5, 8.0}, {4.0, 11.5}}, half, false) ||
               OnPolyline(x, y, {{8.75, 4.5}, {12.25, 8.0}, {8.75, 11.5}}, half, false);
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
          if (inside((px + (sx + 0.5) / kSamples) / unit, (py + (sy + 0.5) / kSamples) / unit)) {
            ++hits;
          }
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

}  // namespace veyra::bookmarks_bar
