#include "app/features/search/core/suggest.h"

#include <algorithm>
#include <cctype>
#include <set>

#include "app/core/url_input.h"
#include "app/features/search/core/search_engines.h"

namespace veyra::search {
namespace {

bool IsSpace(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

std::string_view Trim(std::string_view s) {
  while (!s.empty() && IsSpace(s.front())) s.remove_prefix(1);
  while (!s.empty() && IsSpace(s.back())) s.remove_suffix(1);
  return s;
}

std::string Lower(std::string_view s) {
  std::string out(s);
  std::transform(out.begin(), out.end(), out.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return out;
}

// "about:config", "mailto:a@b", "javascript:x": a scheme-like word before the
// first ':' of a single word.
bool LooksLikeSchemeInput(std::string_view text) {
  if (std::any_of(text.begin(), text.end(), IsSpace)) return false;
  const size_t colon = text.find(':');
  if (colon == std::string_view::npos || colon == 0) return false;
  const std::string_view scheme = text.substr(0, colon);
  if (!std::isalpha(static_cast<unsigned char>(scheme.front()))) return false;
  return std::all_of(scheme.begin(), scheme.end(), [](char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '+' || c == '-' || c == '.';
  });
}

void AppendUtf8(uint32_t cp, std::string* out) {
  if (cp < 0x80) {
    out->push_back(static_cast<char>(cp));
  } else if (cp < 0x800) {
    out->push_back(static_cast<char>(0xC0 | (cp >> 6)));
    out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp < 0x10000) {
    out->push_back(static_cast<char>(0xE0 | (cp >> 12)));
    out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else {
    out->push_back(static_cast<char>(0xF0 | (cp >> 18)));
    out->push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
    out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  }
}

// A minimal JSON reader for the OpenSearch reply: strings are decoded, every
// other value is only skipped. Depth-limited; any syntax error stops it.
class JsonReader {
 public:
  explicit JsonReader(std::string_view s) : s_(s) {}

  void SkipWs() {
    while (i_ < s_.size() && (s_[i_] == ' ' || s_[i_] == '\t' || s_[i_] == '\n' ||
                              s_[i_] == '\r')) {
      ++i_;
    }
  }
  bool Peek(char c) {
    SkipWs();
    return i_ < s_.size() && s_[i_] == c;
  }
  bool Consume(char c) {
    if (!Peek(c)) return false;
    ++i_;
    return true;
  }

  bool ReadString(std::string* out) {
    if (!Consume('"')) return false;
    out->clear();
    while (i_ < s_.size()) {
      const char c = s_[i_++];
      if (c == '"') return true;
      if (static_cast<unsigned char>(c) < 0x20) return false;
      if (c != '\\') {
        out->push_back(c);
        continue;
      }
      if (i_ >= s_.size()) return false;
      const char e = s_[i_++];
      switch (e) {
        case '"': out->push_back('"'); break;
        case '\\': out->push_back('\\'); break;
        case '/': out->push_back('/'); break;
        case 'b': out->push_back('\b'); break;
        case 'f': out->push_back('\f'); break;
        case 'n': out->push_back('\n'); break;
        case 'r': out->push_back('\r'); break;
        case 't': out->push_back('\t'); break;
        case 'u': {
          uint32_t cp = 0;
          if (!ReadHex4(&cp)) return false;
          if (cp >= 0xD800 && cp <= 0xDBFF) {
            uint32_t lo = 0;
            if (i_ + 1 >= s_.size() || s_[i_] != '\\' || s_[i_ + 1] != 'u') return false;
            i_ += 2;
            if (!ReadHex4(&lo) || lo < 0xDC00 || lo > 0xDFFF) return false;
            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
          } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
            return false;
          }
          AppendUtf8(cp, out);
          break;
        }
        default:
          return false;
      }
    }
    return false;
  }

  // Skips any value.
  bool SkipValue(int depth = 0) {
    if (depth > 32) return false;
    SkipWs();
    if (i_ >= s_.size()) return false;
    const char c = s_[i_];
    if (c == '"') {
      std::string ignored;
      return ReadString(&ignored);
    }
    if (c == '[' || c == '{') {
      const char close = c == '[' ? ']' : '}';
      ++i_;
      if (Consume(close)) return true;
      while (true) {
        if (c == '{') {
          std::string key;
          if (!ReadString(&key) || !Consume(':')) return false;
        }
        if (!SkipValue(depth + 1)) return false;
        if (Consume(close)) return true;
        if (!Consume(',')) return false;
      }
    }
    // Number, true, false, null.
    const size_t start = i_;
    while (i_ < s_.size() && (std::isalnum(static_cast<unsigned char>(s_[i_])) ||
                              s_[i_] == '-' || s_[i_] == '+' || s_[i_] == '.')) {
      ++i_;
    }
    return i_ > start;
  }

 private:
  bool ReadHex4(uint32_t* out) {
    if (i_ + 4 > s_.size()) return false;
    uint32_t v = 0;
    for (int k = 0; k < 4; ++k) {
      const char h = s_[i_++];
      v <<= 4;
      if (h >= '0' && h <= '9') v |= h - '0';
      else if (h >= 'a' && h <= 'f') v |= h - 'a' + 10;
      else if (h >= 'A' && h <= 'F') v |= h - 'A' + 10;
      else return false;
    }
    *out = v;
    return true;
  }

  std::string_view s_;
  size_t i_ = 0;
};

bool IsCleanSuggestion(std::string_view s) {
  if (s.empty() || s.size() > kMaxSuggestionBytes) return false;
  for (char c : s) {
    const unsigned char uc = static_cast<unsigned char>(c);
    if (uc < 0x20 || uc == 0x7F) return false;
  }
  // Decoded \u escapes are valid UTF-8 by construction; raw bytes are not
  // checked by the reader, so check them here (structure only: lead byte,
  // continuation bytes, no overlong two-byte forms).
  size_t i = 0;
  while (i < s.size()) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    size_t extra = 0;
    if (c < 0x80) {
      extra = 0;
    } else if (c >= 0xC2 && c <= 0xDF) {
      extra = 1;
    } else if (c >= 0xE0 && c <= 0xEF) {
      extra = 2;
    } else if (c >= 0xF0 && c <= 0xF4) {
      extra = 3;
    } else {
      return false;
    }
    if (i + extra >= s.size() && extra > 0) return false;
    for (size_t k = 1; k <= extra; ++k) {
      if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) return false;
    }
    i += extra + 1;
  }
  return true;
}

}  // namespace

const char* SuggestGateName(SuggestGate gate) {
  switch (gate) {
    case SuggestGate::kAllowed: return "allowed";
    case SuggestGate::kDisabled: return "disabled";
    case SuggestGate::kPrivate: return "private";
    case SuggestGate::kNoEndpoint: return "no-endpoint";
    case SuggestGate::kEmpty: return "empty";
    case SuggestGate::kTooLong: return "too-long";
    case SuggestGate::kNavigation: return "navigation";
    case SuggestGate::kLocal: return "local";
  }
  return "unknown";
}

SuggestGate CheckSuggest(std::string_view raw, const SuggestContext& context) {
  // Window kind and settings first: in a private window with suggestions
  // off nothing else is even looked at.
  if (context.is_private ? !context.private_enabled : !context.enabled) {
    return context.is_private ? SuggestGate::kPrivate : SuggestGate::kDisabled;
  }
  if (context.suggest_template.empty() || !IsValidSearchTemplate(context.suggest_template)) {
    return SuggestGate::kNoEndpoint;
  }
  const std::string_view query = Trim(raw);
  if (query.empty()) return SuggestGate::kEmpty;
  if (query.size() > kMaxSuggestQueryBytes) return SuggestGate::kTooLong;
  if (IsNavigationInput(query) || LooksLikeSchemeInput(query)) return SuggestGate::kNavigation;
  if (query.front() == '=') return SuggestGate::kLocal;
  return SuggestGate::kAllowed;
}

std::string BuildSuggestUrl(std::string_view suggest_template, std::string_view query) {
  if (!IsValidSearchTemplate(suggest_template)) return {};
  return FillSearchTemplate(suggest_template, Trim(query));
}

std::vector<std::string> ParseSuggestResponse(std::string_view body, std::string_view query) {
  std::vector<std::string> out;
  if (body.size() > kMaxSuggestBodyBytes) return out;
  // A UTF-8 byte order mark is tolerated.
  if (body.size() >= 3 && body.substr(0, 3) == "\xEF\xBB\xBF") body.remove_prefix(3);
  JsonReader r(body);
  std::string first;
  if (!r.Consume('[') || !r.ReadString(&first) || !r.Consume(',') || !r.Consume('[')) {
    return out;
  }
  std::vector<std::string> raw;
  if (!r.Consume(']')) {
    while (true) {
      std::string s;
      if (r.Peek('"')) {
        if (!r.ReadString(&s)) return {};
        raw.push_back(std::move(s));
      } else if (!r.SkipValue()) {
        return {};
      }
      if (r.Consume(']')) break;
      if (!r.Consume(',')) return {};
    }
  }
  const std::string typed = Lower(Trim(query));
  std::set<std::string> seen;
  for (std::string& s : raw) {
    const std::string_view trimmed = Trim(s);
    if (!IsCleanSuggestion(trimmed)) continue;
    const std::string key = Lower(trimmed);
    if (key == typed || !seen.insert(key).second) continue;
    out.emplace_back(trimmed);
    if (out.size() >= kMaxSuggestions) break;
  }
  return out;
}

}  // namespace veyra::search
