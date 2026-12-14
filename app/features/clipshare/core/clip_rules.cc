#include "app/features/clipshare/core/clip_rules.h"

#include <algorithm>
#include <cctype>

#include "app/services/update/sha256.h"

namespace veyra::clipshare {

namespace pb = sync::pb;

namespace {

bool IsSpace(unsigned char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }

std::string_view Trim(std::string_view s) {
  while (!s.empty() && IsSpace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
  while (!s.empty() && IsSpace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
  return s;
}

bool StartsWithNoCase(std::string_view s, std::string_view prefix) {
  if (s.size() < prefix.size()) return false;
  for (size_t i = 0; i < prefix.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(s[i])) != prefix[i]) return false;
  }
  return true;
}

std::string Sha256String(std::string_view data) {
  const update::Sha256Digest d = update::Sha256Of(data);
  return std::string(reinterpret_cast<const char*>(d.data()), d.size());
}

// (hlc, device_id) order, then the encoding: true if |a| is the later write.
bool Later(const pb::PlainRecord& a, const pb::PlainRecord& b) {
  if (a.hlc != b.hlc) return a.hlc > b.hlc;
  if (a.device_id != b.device_id) return a.device_id > b.device_id;
  return pb::EncodeToString(a) > pb::EncodeToString(b);
}

}  // namespace

bool IsCleanUtf8(std::string_view s) {
  size_t i = 0;
  while (i < s.size()) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    if (c == 0) return false;
    size_t n = 0;
    uint32_t cp = 0;
    if (c < 0x80) {
      ++i;
      continue;
    } else if ((c & 0xE0) == 0xC0) {
      n = 1;
      cp = c & 0x1F;
    } else if ((c & 0xF0) == 0xE0) {
      n = 2;
      cp = c & 0x0F;
    } else if ((c & 0xF8) == 0xF0) {
      n = 3;
      cp = c & 0x07;
    } else {
      return false;
    }
    for (size_t k = 1; k <= n; ++k) {
      if (i + k >= s.size()) return false;
      const unsigned char cc = static_cast<unsigned char>(s[i + k]);
      if ((cc & 0xC0) != 0x80) return false;
      cp = (cp << 6) | (cc & 0x3F);
    }
    // Overlong forms, surrogates, beyond U+10FFFF.
    if ((n == 1 && cp < 0x80) || (n == 2 && cp < 0x800) || (n == 3 && cp < 0x10000) || cp > 0x10FFFF ||
        (cp >= 0xD800 && cp <= 0xDFFF)) {
      return false;
    }
    i += n + 1;
  }
  return true;
}

std::string AsLink(std::string_view text) {
  const std::string_view t = Trim(text);
  if (t.empty() || t.size() > kMaxUrlBytes) return {};
  size_t scheme = 0;
  if (StartsWithNoCase(t, "https://")) {
    scheme = 8;
  } else if (StartsWithNoCase(t, "http://")) {
    scheme = 7;
  } else {
    return {};
  }
  for (char ch : t) {
    const unsigned char c = static_cast<unsigned char>(ch);
    if (c <= 0x20 || c == 0x7F) return {};
  }
  const size_t host_end = t.find_first_of("/?#", scheme);
  const std::string_view authority = t.substr(scheme, host_end == std::string_view::npos ? t.npos : host_end - scheme);
  const size_t at = authority.rfind('@');
  const std::string_view host = at == std::string_view::npos ? authority : authority.substr(at + 1);
  if (host.empty() || host.front() == ':') return {};
  if (!IsCleanUtf8(t)) return {};
  return std::string(t);
}

std::optional<ClipItem> TextItem(std::string_view text) {
  if (text.empty() || text.size() > kMaxTextBytes || !IsCleanUtf8(text)) return std::nullopt;
  if (Trim(text).empty()) return std::nullopt;
  ClipItem item;
  if (std::string link = AsLink(text); !link.empty()) {
    item.kind = ClipKind::kLink;
    item.data = std::move(link);
  } else {
    item.kind = ClipKind::kText;
    item.data = std::string(text);
  }
  return item;
}

std::string ItemIdOf(const std::vector<uint8_t>& random16) {
  static const char kHex[] = "0123456789abcdef";
  std::string out;
  for (size_t i = 0; i < 16 && i < random16.size(); ++i) {
    out.push_back(kHex[random16[i] >> 4]);
    out.push_back(kHex[random16[i] & 15]);
  }
  return out;
}

bool IsItemId(std::string_view id) {
  if (id.size() != 32) return false;
  return std::all_of(id.begin(), id.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

// ---------------------------------------------------------------- images

std::pair<uint32_t, uint32_t> ImagePlan(uint32_t w, uint32_t h, int attempt) {
  if (w == 0 || h == 0 || w > kMaxImageSide || h > kMaxImageSide || attempt < 0 || attempt > 8) return {0, 0};
  double scale = 1.0;
  const uint32_t side = std::max(w, h);
  if (side > kTargetImageSide) scale = static_cast<double>(kTargetImageSide) / side;
  for (int i = 0; i < attempt; ++i) scale *= 0.75;
  const auto to_w = static_cast<uint32_t>(std::max(1.0, w * scale + 0.5));
  const auto to_h = static_cast<uint32_t>(std::max(1.0, h * scale + 0.5));
  if (attempt > 0 && std::max(to_w, to_h) < 64) return {0, 0};
  return {std::min(to_w, w), std::min(to_h, h)};
}

std::vector<uint8_t> ResizeBgra(const std::vector<uint8_t>& px, uint32_t w, uint32_t h, uint32_t to_w, uint32_t to_h) {
  if (w == 0 || h == 0 || to_w == 0 || to_h == 0 || to_w > w || to_h > h) return {};
  if (px.size() != static_cast<size_t>(w) * h * 4) return {};
  if (to_w == w && to_h == h) return px;
  std::vector<uint8_t> out(static_cast<size_t>(to_w) * to_h * 4);
  std::vector<uint64_t> acc(static_cast<size_t>(to_w) * 4);
  for (uint32_t y = 0; y < to_h; ++y) {
    const uint32_t y0 = static_cast<uint32_t>(static_cast<uint64_t>(y) * h / to_h);
    uint32_t y1 = static_cast<uint32_t>(static_cast<uint64_t>(y + 1) * h / to_h);
    if (y1 <= y0) y1 = y0 + 1;
    std::fill(acc.begin(), acc.end(), 0);
    std::vector<uint32_t> count(to_w, 0);
    for (uint32_t sy = y0; sy < y1; ++sy) {
      const uint8_t* row = px.data() + static_cast<size_t>(sy) * w * 4;
      for (uint32_t x = 0; x < to_w; ++x) {
        const uint32_t x0 = static_cast<uint32_t>(static_cast<uint64_t>(x) * w / to_w);
        uint32_t x1 = static_cast<uint32_t>(static_cast<uint64_t>(x + 1) * w / to_w);
        if (x1 <= x0) x1 = x0 + 1;
        uint64_t* a = &acc[static_cast<size_t>(x) * 4];
        for (uint32_t sx = x0; sx < x1; ++sx) {
          const uint8_t* p = row + static_cast<size_t>(sx) * 4;
          a[0] += p[0];
          a[1] += p[1];
          a[2] += p[2];
          a[3] += p[3];
        }
        count[x] += x1 - x0;
      }
    }
    uint8_t* o = out.data() + static_cast<size_t>(y) * to_w * 4;
    for (uint32_t x = 0; x < to_w; ++x) {
      const uint64_t n = count[x];
      for (int c = 0; c < 4; ++c) o[x * 4 + c] = static_cast<uint8_t>((acc[static_cast<size_t>(x) * 4 + c] + n / 2) / n);
    }
  }
  return out;
}

bool HasAlpha(const std::vector<uint8_t>& bgra) {
  for (size_t i = 3; i < bgra.size(); i += 4) {
    if (bgra[i] != 255) return true;
  }
  return false;
}

// ---------------------------------------------------------------- records

std::string HeadNaturalId(std::string_view device_id) { return "clip:" + std::string(device_id); }

std::string ChunkNaturalId(std::string_view device_id, uint32_t part) {
  return "clip:" + std::string(device_id) + ":" + std::to_string(part);
}

std::vector<std::pair<std::string, pb::PlainRecord>> ClipRecordsOf(const ClipItem& item) {
  std::vector<std::pair<std::string, pb::PlainRecord>> out;
  const auto base = [&] {
    pb::PlainRecord r;
    r.schema = 1;
    r.hlc = item.hlc;
    r.device_id = item.device_id;
    r.clipboard.emplace();
    r.clipboard->item_id = item.item_id;
    return r;
  };
  pb::PlainRecord head = base();
  pb::ClipboardItem& h = *head.clipboard;
  h.kind = static_cast<uint32_t>(item.kind);
  h.size = item.data.size();
  h.digest = Sha256String(item.data);
  h.mime = item.mime;
  h.width = item.width;
  h.height = item.height;
  h.title = item.title;
  h.created_ms = item.created_ms;
  h.device_name = item.device_name;
  h.platform = item.platform;
  if (item.data.size() <= kInlineBytes) {
    h.data = item.data;
  } else {
    const auto parts = static_cast<uint32_t>((item.data.size() + kChunkBytes - 1) / kChunkBytes);
    h.parts = parts;
    for (uint32_t p = 1; p <= parts; ++p) {
      pb::PlainRecord c = base();
      c.clipboard->part = p;
      c.clipboard->data = item.data.substr(static_cast<size_t>(p - 1) * kChunkBytes, kChunkBytes);
      out.emplace_back(ChunkNaturalId(item.device_id, p), std::move(c));
    }
  }
  // Chunks first: a receiver that downloads in order sees the head after its data.
  out.emplace_back(HeadNaturalId(item.device_id), std::move(head));
  return out;
}

bool ValidClipRecord(const pb::PlainRecord& r) {
  if (!r.clipboard) return false;
  const pb::ClipboardItem& c = *r.clipboard;
  if (!IsItemId(c.item_id) || r.device_id.empty() || r.device_id.size() > 128 || r.hlc == 0) return false;
  if (c.part > kMaxParts) return false;
  if (c.part > 0) return !c.data.empty() && c.data.size() <= kChunkBytes;
  if (c.kind < 1 || c.kind > 3 || c.parts > kMaxParts || c.digest.size() != 32 || c.created_ms <= 0) return false;
  if (c.device_name.size() > kMaxDeviceNameBytes || c.platform.size() > 16 || c.title.size() > kMaxTitleBytes) {
    return false;
  }
  const auto kind = static_cast<ClipKind>(c.kind);
  const size_t cap = kind == ClipKind::kImage ? kMaxImageBytes : kind == ClipKind::kLink ? kMaxUrlBytes : kMaxTextBytes;
  if (c.size == 0 || c.size > cap) return false;
  if (c.parts == 0) {
    if (c.data.size() != c.size || c.size > kInlineBytes) return false;
  } else {
    if (!c.data.empty() || c.size <= kInlineBytes) return false;
    if ((c.size + kChunkBytes - 1) / kChunkBytes != c.parts) return false;
  }
  if (kind == ClipKind::kImage) {
    if (c.mime != "image/png" && c.mime != "image/jpeg") return false;
    if (c.width == 0 || c.height == 0 || c.width > kMaxImageSide || c.height > kMaxImageSide) return false;
  } else if (!c.mime.empty()) {
    return false;
  }
  return true;
}

pb::PlainRecord MergeClipRecords(const pb::PlainRecord& a, const pb::PlainRecord& b) { return Later(b, a) ? b : a; }

// ---------------------------------------------------------------- assembly

std::optional<ClipItem> ClipAssembler::Add(const pb::PlainRecord& r) {
  if (r.deleted || !ValidClipRecord(r)) return std::nullopt;
  Device& d = devices_[r.device_id];
  const pb::ClipboardItem& c = *r.clipboard;
  if (c.part == 0) {
    if (d.head && !Later(r, *d.head)) return std::nullopt;
    d.head = r;
    // Only the chunks of the newest head are worth keeping.
    for (auto it = d.chunks.begin(); it != d.chunks.end();) {
      it = it->first == c.item_id ? std::next(it) : d.chunks.erase(it);
    }
  } else {
    if (d.head && d.head->clipboard->item_id != c.item_id && d.head->hlc >= r.hlc) return std::nullopt;
    if (c.item_id == d.done_item) return std::nullopt;
    auto& parts = d.chunks[c.item_id];
    parts[c.part] = c.data;
    // A burst of chunks of several items: keep at most the two newest items' chunks.
    while (d.chunks.size() > 2) {
      auto victim = d.chunks.begin();
      if (d.head && victim->first == d.head->clipboard->item_id) ++victim;
      if (victim == d.chunks.end() || victim->first == c.item_id) break;
      d.chunks.erase(victim);
    }
  }
  return TryComplete(d);
}

std::optional<ClipItem> ClipAssembler::TryComplete(Device& d) {
  if (!d.head) return std::nullopt;
  const pb::PlainRecord& head = *d.head;
  const pb::ClipboardItem& h = *head.clipboard;
  if (h.item_id == d.done_item) return std::nullopt;
  std::string data;
  if (h.parts == 0) {
    data = h.data;
  } else {
    auto it = d.chunks.find(h.item_id);
    if (it == d.chunks.end()) return std::nullopt;
    for (uint32_t p = 1; p <= h.parts; ++p) {
      auto part = it->second.find(p);
      if (part == it->second.end()) return std::nullopt;
      data += part->second;
    }
  }
  if (data.size() != h.size || Sha256String(data) != h.digest) {
    // Chunks of an earlier write under the same item ID cannot exist (IDs are random per copy): wait for the rest.
    return std::nullopt;
  }
  ClipItem item;
  item.item_id = h.item_id;
  item.kind = static_cast<ClipKind>(h.kind);
  item.mime = h.mime;
  item.width = h.width;
  item.height = h.height;
  item.title = h.title;
  item.created_ms = h.created_ms;
  item.device_id = head.device_id;
  item.device_name = h.device_name;
  item.platform = h.platform;
  item.hlc = head.hlc;
  d.done_item = h.item_id;
  d.chunks.erase(h.item_id);
  if (item.kind == ClipKind::kLink) {
    if (AsLink(data) != data) return std::nullopt;
  } else if (item.kind == ClipKind::kText) {
    if (!IsCleanUtf8(data)) return std::nullopt;
  }
  item.data = std::move(data);
  return item;
}

// ---------------------------------------------------------------- decisions

ShareDecision DecideShare(const ShareInput& in) {
  if (in.source == Source::kSelf) return ShareDecision::kSelf;
  if (in.source == Source::kConcealed) return ShareDecision::kConcealed;
  if (in.excluded) return ShareDecision::kExcluded;
  if (in.source == Source::kOtherApp && !in.other_apps) return ShareDecision::kOtherApp;
  if (in.source == Source::kVeyra && in.private_window) return ShareDecision::kPrivate;
  if (in.dangerous) return ShareDecision::kDangerous;
  if (!in.syncing) return ShareDecision::kNotSyncing;
  return ShareDecision::kShare;
}

const char* ShareDecisionName(ShareDecision d) {
  switch (d) {
    case ShareDecision::kShare: return "share";
    case ShareDecision::kNotSyncing: return "not_syncing";
    case ShareDecision::kPrivate: return "private";
    case ShareDecision::kConcealed: return "concealed";
    case ShareDecision::kExcluded: return "excluded";
    case ShareDecision::kOtherApp: return "other_app";
    case ShareDecision::kSelf: return "self";
    case ShareDecision::kDangerous: return "dangerous";
  }
  return "?";
}

ApplyDecision DecideApply(const ClipItem& item, const ApplyState& st, int64_t now_ms) {
  if (item.device_id == st.own_device_id) return ApplyDecision::kOwn;
  if (item.created_ms > now_ms + kClockSkewMs || now_ms - item.created_ms > st.lifetime_ms) {
    return ApplyDecision::kExpired;
  }
  if (item.hlc <= st.applied_hlc) return ApplyDecision::kOlder;
  if (item.created_ms <= st.last_local_change_ms) return ApplyDecision::kLocalNewer;
  if (item.created_ms < st.started_ms - kStartGraceMs) return ApplyDecision::kBeforeStart;
  return ApplyDecision::kApply;
}

const char* ApplyDecisionName(ApplyDecision d) {
  switch (d) {
    case ApplyDecision::kApply: return "apply";
    case ApplyDecision::kOwn: return "own";
    case ApplyDecision::kExpired: return "expired";
    case ApplyDecision::kOlder: return "older";
    case ApplyDecision::kLocalNewer: return "local_newer";
    case ApplyDecision::kBeforeStart: return "before_start";
  }
  return "?";
}

std::string FromLabel(const ClipItem& item) {
  if (item.platform == "macos") return "Mac";
  if (item.platform == "windows") return "PC";
  if (!item.device_name.empty()) return item.device_name.substr(0, 64);
  return "other device";
}

}  // namespace veyra::clipshare
