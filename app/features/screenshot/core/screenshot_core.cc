#include "app/features/screenshot/core/screenshot_core.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace veyra::screenshot {
namespace {

std::string Lower(std::string_view s) {
  std::string out(s);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

// Length of the UTF-8 sequence starting with |b| (1 for invalid lead bytes).
size_t SeqLen(unsigned char b) {
  if (b >= 0xF0 && b <= 0xF4) return 4;
  if (b >= 0xE0) return 3;
  if (b >= 0xC2 && b <= 0xDF) return 2;
  return 1;
}

}  // namespace

std::string SafeFileName(std::string_view name, size_t max_bytes) {
  std::string out;
  out.reserve(name.size());
  for (size_t i = 0; i < name.size();) {
    const unsigned char c = static_cast<unsigned char>(name[i]);
    if (c < 0x80) {
      const bool bad = c < 0x20 || c == 0x7F || c == '\\' || c == '/' || c == ':' || c == '*' || c == '?' ||
                       c == '"' || c == '<' || c == '>' || c == '|';
      out.push_back(bad ? '_' : static_cast<char>(c));
      ++i;
      continue;
    }
    size_t len = SeqLen(c);
    bool valid = len > 1 && i + len <= name.size();
    for (size_t k = 1; valid && k < len; ++k) valid = (static_cast<unsigned char>(name[i + k]) & 0xC0) == 0x80;
    if (!valid) {
      out.push_back('_');
      ++i;
      continue;
    }
    out.append(name.substr(i, len));
    i += len;
  }
  // Cut at |max_bytes| on a sequence boundary.
  if (out.size() > max_bytes) {
    size_t cut = max_bytes;
    while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80) --cut;
    out.resize(cut);
  }
  auto trim = [](char c) { return c == ' ' || c == '.'; };
  while (!out.empty() && trim(out.back())) out.pop_back();
  size_t start = 0;
  while (start < out.size() && trim(out[start])) ++start;
  out.erase(0, start);
  return out.empty() ? std::string("Screenshot") : out;
}

std::string SiteForFileName(std::string_view url) {
  const std::string lower = Lower(url.substr(0, std::min<size_t>(url.size(), 2048)));
  size_t start;
  if (lower.rfind("https://", 0) == 0) start = 8;
  else if (lower.rfind("http://", 0) == 0) start = 7;
  else return {};
  size_t end = lower.find_first_of("/?#", start);
  std::string host = lower.substr(start, end == std::string::npos ? std::string::npos : end - start);
  if (const size_t at = host.rfind('@'); at != std::string::npos) host.erase(0, at + 1);
  if (!host.empty() && host[0] == '[') return {};  // An IPv6 address: not a readable site name.
  if (const size_t colon = host.find(':'); colon != std::string::npos) host.resize(colon);
  if (host.rfind("www.", 0) == 0 && host.size() > 4) host.erase(0, 4);
  const bool plain = !host.empty() && std::all_of(host.begin(), host.end(), [](char c) {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_';
  });
  return plain && host.size() <= 80 ? host : std::string();
}

std::string FileName(const LocalTime& t, std::string_view site, std::string_view ext) {
  char stamp[64];
  std::snprintf(stamp, sizeof stamp, "Screenshot %04d-%02d-%02d at %02d.%02d", t.year, t.month, t.day, t.hour,
                t.minute);
  std::string base = stamp;
  if (!site.empty()) base += std::string(" \xE2\x80\x93 ") + std::string(site);  // " – site"
  const std::string e = ext == "jpg" || ext == "jpeg" ? "jpg" : "png";
  return SafeFileName(base, 115) + "." + e;
}

Rect FromPoints(double x1, double y1, double x2, double y2) {
  Rect r;
  r.x = std::min(x1, x2);
  r.y = std::min(y1, y2);
  r.width = std::fabs(x2 - x1);
  r.height = std::fabs(y2 - y1);
  return r;
}

PixelRect ToImagePixels(const Rect& r, double view_width, double view_height, int image_width, int image_height) {
  PixelRect out;
  if (r.empty() || !(view_width > 0) || !(view_height > 0) || image_width <= 0 || image_height <= 0) return out;
  const double sx = image_width / view_width;
  const double sy = image_height / view_height;
  // Outward rounding, with a little tolerance so 10.0000001 does not become an extra pixel.
  constexpr double kEps = 1e-6;
  double left = std::floor(r.x * sx + kEps);
  double top = std::floor(r.y * sy + kEps);
  double right = std::ceil((r.x + r.width) * sx - kEps);
  double bottom = std::ceil((r.y + r.height) * sy - kEps);
  left = std::clamp(left, 0.0, static_cast<double>(image_width));
  top = std::clamp(top, 0.0, static_cast<double>(image_height));
  right = std::clamp(right, 0.0, static_cast<double>(image_width));
  bottom = std::clamp(bottom, 0.0, static_cast<double>(image_height));
  if (right <= left || bottom <= top) return out;
  out.x = static_cast<int>(left);
  out.y = static_cast<int>(top);
  out.width = static_cast<int>(right - left);
  out.height = static_cast<int>(bottom - top);
  return out;
}

std::string SizeLabel(const PixelRect& r) {
  return std::to_string(std::max(0, r.width)) + " \xC3\x97 " + std::to_string(std::max(0, r.height));
}

Rect PageToOverlay(const Rect& page_css, double zoom) {
  const double z = zoom > 0 ? zoom : 1;
  return {page_css.x * z, page_css.y * z, page_css.width * z, page_css.height * z};
}

void OverlayToPage(double x, double y, double zoom, double* page_x, double* page_y) {
  const double z = zoom > 0 ? zoom : 1;
  *page_x = x / z;
  *page_y = y / z;
}

FullPagePlan PlanFullPage(double content_width, double content_height, double device_scale) {
  FullPagePlan p;
  if (!(content_width >= 1) || !(content_height >= 1) || !(device_scale > 0)) return p;
  const double s = device_scale;
  double w = std::min(content_width, kMaxSidePx / s);
  double h = content_height;
  double max_h = kMaxSidePx / s;
  // Keep the area under the limit too (a very wide page).
  max_h = std::min(max_h, static_cast<double>(kMaxAreaPx) / (w * s * s));
  if (h > max_h) {
    h = std::floor(max_h);
    p.truncated = true;
  }
  if (content_width > w) p.truncated = true;
  p.clip_width = std::floor(w);
  p.clip_height = std::floor(h);
  p.image_width = static_cast<int>(std::lround(p.clip_width * s));
  p.image_height = static_cast<int>(std::lround(p.clip_height * s));
  p.ok = p.image_width > 0 && p.image_height > 0;
  return p;
}

bool PngSize(const unsigned char* data, size_t size, int* width, int* height) {
  static const unsigned char kSig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
  if (!data || size < 24) return false;
  for (int i = 0; i < 8; ++i) {
    if (data[i] != kSig[i]) return false;
  }
  if (data[12] != 'I' || data[13] != 'H' || data[14] != 'D' || data[15] != 'R') return false;
  auto be32 = [&](size_t at) {
    return (static_cast<uint32_t>(data[at]) << 24) | (static_cast<uint32_t>(data[at + 1]) << 16) |
           (static_cast<uint32_t>(data[at + 2]) << 8) | static_cast<uint32_t>(data[at + 3]);
  };
  const uint32_t w = be32(16), h = be32(20);
  if (w == 0 || h == 0 || w > 0x7FFFFFFF || h > 0x7FFFFFFF) return false;
  *width = static_cast<int>(w);
  *height = static_cast<int>(h);
  return true;
}

}  // namespace veyra::screenshot
