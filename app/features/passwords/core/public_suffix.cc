#include "app/features/passwords/core/public_suffix.h"

#include <algorithm>
#include <cstdint>
#include <deque>
#include <iterator>
#include <vector>

#include "app/features/privacy/core/site_keys.h"

namespace veyra::passwords {
namespace {

// Sections a rule kind was listed in (bit 1 ICANN, bit 2 private; 0 = not listed).
struct Rule {
  std::string_view name;  // Without "!" / "*.", ASCII (punycode).
  uint8_t normal = 0;
  uint8_t wildcard = 0;
  uint8_t exception = 0;
};

struct RawRule {
  const char* text;
  size_t size;
  uint8_t section;
};

#define R(s, f) {s, sizeof(s) - 1, f},
constexpr RawRule kRawRules[] = {
#include "veyra_psl_rules.inc"
};
#undef R

struct Table {
  std::vector<Rule> rules;            // Sorted by name, one per name.
  std::deque<std::string> converted;  // Punycode names of IDN rules (stable addresses).
};

bool IsAscii(std::string_view s) {
  for (char c : s) {
    if (static_cast<unsigned char>(c) >= 0x80) return false;
  }
  return true;
}

// UTF-8 -> code points; false on invalid input (overlong forms, surrogates, > U+10FFFF).
bool DecodeUtf8(std::string_view s, std::vector<uint32_t>* out) {
  out->clear();
  for (size_t i = 0; i < s.size();) {
    const auto b = static_cast<unsigned char>(s[i]);
    uint32_t cp = 0;
    size_t n = 0;
    if (b < 0x80) {
      cp = b;
      n = 1;
    } else if ((b & 0xE0) == 0xC0) {
      cp = b & 0x1F;
      n = 2;
    } else if ((b & 0xF0) == 0xE0) {
      cp = b & 0x0F;
      n = 3;
    } else if ((b & 0xF8) == 0xF0) {
      cp = b & 0x07;
      n = 4;
    } else {
      return false;
    }
    if (i + n > s.size()) return false;
    for (size_t k = 1; k < n; ++k) {
      const auto c = static_cast<unsigned char>(s[i + k]);
      if ((c & 0xC0) != 0x80) return false;
      cp = (cp << 6) | (c & 0x3F);
    }
    static constexpr uint32_t kMin[] = {0, 0, 0x80, 0x800, 0x10000};
    if (cp < kMin[n] || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
    out->push_back(cp);
    i += n;
  }
  return true;
}

// RFC 3492 section 6.1.
uint32_t Adapt(uint32_t delta, uint32_t points, bool first) {
  constexpr uint32_t kBase = 36, kTMin = 1, kTMax = 26, kSkew = 38, kDamp = 700;
  delta = first ? delta / kDamp : delta / 2;
  delta += delta / points;
  uint32_t k = 0;
  while (delta > ((kBase - kTMin) * kTMax) / 2) {
    delta /= kBase - kTMin;
    k += kBase;
  }
  return k + (kBase - kTMin + 1) * delta / (delta + kSkew);
}

char Digit(uint32_t d) { return static_cast<char>(d < 26 ? 'a' + d : '0' + (d - 26)); }

// ASCII form of a dotted name (each non-ASCII label punycoded), or "" if one label cannot be.
std::string ToAscii(std::string_view name) {
  std::string out;
  size_t start = 0;
  while (true) {
    const size_t dot = name.find('.', start);
    const std::string_view label =
        name.substr(start, dot == std::string_view::npos ? std::string_view::npos : dot - start);
    const std::optional<std::string> a = PunycodeLabel(label);
    if (!a) return {};
    out += *a;
    if (dot == std::string_view::npos) break;
    out.push_back('.');
    start = dot + 1;
  }
  return out;
}

const Table& Rules() {
  static const Table* table = [] {
    auto* t = new Table();
    struct Item {
      std::string_view name;
      int kind;  // 0 normal, 1 wildcard, 2 exception.
      uint8_t section;
    };
    std::vector<Item> items;
    items.reserve(std::size(kRawRules));
    for (const RawRule& raw : kRawRules) {
      std::string_view name(raw.text, raw.size);
      int kind = 0;
      if (name.rfind("!", 0) == 0) {
        kind = 2;
        name.remove_prefix(1);
      } else if (name.rfind("*.", 0) == 0) {
        kind = 1;
        name.remove_prefix(2);
      }
      if (name.empty() || name.find('*') != std::string_view::npos ||
          name.find('!') != std::string_view::npos) {
        continue;  // Not a form the list uses.
      }
      if (!IsAscii(name)) {
        std::string a = ToAscii(name);
        if (a.empty()) continue;
        t->converted.push_back(std::move(a));
        name = t->converted.back();
      }
      items.push_back({name, kind, raw.section});
    }
    std::sort(items.begin(), items.end(),
              [](const Item& a, const Item& b) { return a.name < b.name; });
    for (const Item& item : items) {
      if (t->rules.empty() || t->rules.back().name != item.name) t->rules.push_back({item.name});
      Rule& r = t->rules.back();
      uint8_t& slot = item.kind == 0 ? r.normal : item.kind == 1 ? r.wildcard : r.exception;
      slot = static_cast<uint8_t>(slot | item.section);
    }
    t->rules.shrink_to_fit();
    return t;
  }();
  return *table;
}

const Rule* Find(std::string_view name) {
  const std::vector<Rule>& rules = Rules().rules;
  auto it = std::lower_bound(rules.begin(), rules.end(), name,
                             [](const Rule& r, std::string_view n) { return r.name < n; });
  return it != rules.end() && it->name == name ? &*it : nullptr;
}

struct Split {
  std::string original;  // Lowercased (ASCII letters), trailing dot removed.
  std::string ascii;     // The lookup form.
  std::vector<size_t> ascii_starts;
  std::vector<size_t> original_starts;
};

bool SplitLabels(std::string_view s, std::vector<size_t>* starts) {
  starts->clear();
  if (s.empty()) return false;
  starts->push_back(0);
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] != '.') continue;
    if (i + 1 >= s.size() || i == 0 || s[i - 1] == '.') return false;  // Empty label.
    starts->push_back(i + 1);
  }
  return true;
}

std::optional<Split> Prepare(std::string_view host) {
  if (host.empty() || privacy::IsIpLiteral(host)) return std::nullopt;
  Split s;
  s.original.assign(host);
  if (s.original.back() == '.') s.original.pop_back();
  for (char& c : s.original) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    // Host names only: no ports, brackets, paths or white space.
    if (c == ':' || c == '/' || c == '[' || c == ']' || c == '@' || c == ' ' || c == '\t')
      return std::nullopt;
  }
  if (!SplitLabels(s.original, &s.original_starts)) return std::nullopt;
  s.ascii = IsAscii(s.original) ? s.original : ToAscii(s.original);
  if (s.ascii.empty() || !SplitLabels(s.ascii, &s.ascii_starts) ||
      s.ascii_starts.size() != s.original_starts.size()) {
    return std::nullopt;
  }
  return s;
}

// Index (into the label starts) of the first label of the public suffix.
size_t PublicSuffixIndex(const Split& s, bool include_private) {
  const auto listed = [include_private](uint8_t sections) {
    return (sections & 1) != 0 || (include_private && (sections & 2) != 0);
  };
  const std::vector<size_t>& starts = s.ascii_starts;
  const std::string_view host = s.ascii;
  std::optional<size_t> best;
  for (size_t i = 0; i < starts.size(); ++i) {
    const std::string_view suffix = host.substr(starts[i]);
    const Rule* r = Find(suffix);
    // An exception rule prevails over every other match: its suffix minus the first label.
    if (r && listed(r->exception)) return i + 1;
    if (best)
      continue;  // Longest normal / wildcard match already found; still look for exceptions.
    if (r && listed(r->normal)) {
      best = i;
    } else if (i + 1 < starts.size()) {
      const Rule* w = Find(host.substr(starts[i + 1]));
      if (w && listed(w->wildcard)) best = i;
    }
  }
  // No rule matched: the implicit "*" rule (the last label).
  return best ? *best : starts.size() - 1;
}

}  // namespace

std::optional<std::string> PunycodeLabel(std::string_view utf8_label) {
  if (IsAscii(utf8_label)) return std::string(utf8_label);
  std::vector<uint32_t> cps;
  if (!DecodeUtf8(utf8_label, &cps)) return std::nullopt;
  std::string out;
  for (uint32_t c : cps) {
    if (c < 0x80) out.push_back(static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c));
  }
  const uint32_t basic = static_cast<uint32_t>(out.size());
  uint32_t handled = basic;
  if (basic > 0) out.push_back('-');
  uint32_t n = 128, delta = 0, bias = 72;
  constexpr uint32_t kBase = 36, kTMin = 1, kTMax = 26;
  const uint32_t total = static_cast<uint32_t>(cps.size());
  while (handled < total) {
    uint32_t m = UINT32_MAX;
    for (uint32_t c : cps) {
      if (c >= n && c < m) m = c;
    }
    const uint64_t step = static_cast<uint64_t>(m - n) * (handled + 1);
    if (step > UINT32_MAX - delta) return std::nullopt;
    delta += static_cast<uint32_t>(step);
    n = m;
    for (uint32_t c : cps) {
      if (c < n && ++delta == 0) return std::nullopt;
      if (c != n) continue;
      uint32_t q = delta;
      for (uint32_t k = kBase;; k += kBase) {
        const uint32_t t = k <= bias ? kTMin : k >= bias + kTMax ? kTMax : k - bias;
        if (q < t) break;
        out.push_back(Digit(t + (q - t) % (kBase - t)));
        q = (q - t) / (kBase - t);
      }
      out.push_back(Digit(q));
      bias = Adapt(delta, handled + 1, handled == basic);
      delta = 0;
      ++handled;
    }
    ++delta;
    ++n;
  }
  out.insert(0, "xn--");
  if (out.size() > 63) return std::nullopt;
  return out;
}

std::string PslRegistrableDomain(std::string_view host, bool include_private) {
  const std::optional<Split> s = Prepare(host);
  if (!s) return {};
  const size_t ps = PublicSuffixIndex(*s, include_private);
  if (ps == 0 || ps > s->original_starts.size()) return {};  // The host is a public suffix.
  return s->original.substr(s->original_starts[ps - 1]);
}

std::string PslPublicSuffix(std::string_view host, bool include_private) {
  const std::optional<Split> s = Prepare(host);
  if (!s) return {};
  const size_t ps = PublicSuffixIndex(*s, include_private);
  if (ps >= s->original_starts.size()) return {};
  return s->original.substr(s->original_starts[ps]);
}

size_t PslRuleCount() { return Rules().rules.size(); }

}  // namespace veyra::passwords
