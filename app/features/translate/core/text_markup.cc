#include "app/features/translate/core/text_markup.h"

#include <cctype>
#include <cstdint>
#include <cstring>

namespace veyra::translate {
namespace {

void AppendUtf8(std::string& out, uint32_t cp) {
  if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) cp = 0xFFFD;
  if (cp < 0x80) {
    out += static_cast<char>(cp);
  } else if (cp < 0x800) {
    out += static_cast<char>(0xC0 | (cp >> 6));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  } else if (cp < 0x10000) {
    out += static_cast<char>(0xE0 | (cp >> 12));
    out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  } else {
    out += static_cast<char>(0xF0 | (cp >> 18));
    out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
    out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  }
}

bool StartsWithAt(std::string_view s, size_t at, std::string_view what) {
  return s.size() >= at + what.size() && s.substr(at, what.size()) == what;
}

// Length of a space at |i| (ASCII whitespace, NBSP, U+2000..U+200B, U+3000), 0 if none.
size_t SpaceAt(std::string_view s, size_t i) {
  const unsigned char c = static_cast<unsigned char>(s[i]);
  if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v') return 1;
  if (StartsWithAt(s, i, "\xC2\xA0")) return 2;
  if (StartsWithAt(s, i, "\xE3\x80\x80")) return 3;
  if (s.size() >= i + 3 && c == 0xE2 && static_cast<unsigned char>(s[i + 1]) == 0x80 &&
      static_cast<unsigned char>(s[i + 2]) <= 0x8B) {
    return 3;
  }
  return 0;
}

}  // namespace

std::string EscapeHtml(std::string_view text) {
  std::string out;
  out.reserve(text.size() + 8);
  for (char c : text) {
    switch (c) {
      case '&': out += "&amp;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      case '"': out += "&quot;"; break;
      default: out += c;
    }
  }
  return out;
}

std::string DecodeEntities(std::string_view html) {
  std::string out;
  out.reserve(html.size());
  for (size_t i = 0; i < html.size(); ++i) {
    if (html[i] != '&') {
      out += html[i];
      continue;
    }
    const size_t semi = html.find(';', i);
    if (semi == std::string_view::npos || semi - i > 10) {
      out += '&';
      continue;
    }
    const std::string_view name = html.substr(i + 1, semi - i - 1);
    std::string decoded;
    if (name == "amp") decoded = "&";
    else if (name == "lt") decoded = "<";
    else if (name == "gt") decoded = ">";
    else if (name == "quot") decoded = "\"";
    else if (name == "apos" || name == "#39") decoded = "'";
    else if (name == "nbsp") decoded = "\xC2\xA0";
    else if (name.size() > 1 && name[0] == '#') {
      uint32_t cp = 0;
      bool ok = true;
      const bool hex = name[1] == 'x' || name[1] == 'X';
      for (size_t k = hex ? 2 : 1; k < name.size() && ok; ++k) {
        const char c = name[k];
        int d = -1;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (hex && c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (hex && c >= 'A' && c <= 'F') d = c - 'A' + 10;
        if (d < 0 || cp > 0x10FFFF) ok = false;
        else cp = cp * (hex ? 16 : 10) + static_cast<uint32_t>(d);
      }
      if (ok && name.size() > (hex ? 2u : 1u)) AppendUtf8(decoded, cp);
    }
    if (decoded.empty()) {
      out += '&';
      continue;
    }
    out += decoded;
    i = semi;
  }
  return out;
}

std::string MarkSelection(std::string_view before, std::string_view selected, std::string_view after) {
  return EscapeHtml(before) + "<b>" + EscapeHtml(selected) + "</b>" + EscapeHtml(after);
}

std::vector<MarkedPart> ParseMarked(std::string_view html) {
  std::vector<MarkedPart> parts;
  int depth = 0;
  std::string text;
  auto flush = [&] {
    if (text.empty()) return;
    std::string decoded = DecodeEntities(text);
    text.clear();
    const bool mark = depth > 0;
    if (!parts.empty() && parts.back().mark == mark) {
      parts.back().text += decoded;
    } else {
      parts.push_back({std::move(decoded), mark});
    }
  };
  for (size_t i = 0; i < html.size();) {
    if (html[i] == '<') {
      const size_t close = html.find('>', i);
      if (close == std::string_view::npos) {
        text += html.substr(i);
        break;
      }
      std::string_view tag = html.substr(i + 1, close - i - 1);
      flush();
      const bool end = !tag.empty() && tag.front() == '/';
      if (end) tag.remove_prefix(1);
      const std::string_view name = tag.substr(0, tag.find_first_of(" \t\n/"));
      if (name == "b" || name == "B") depth = end ? (depth > 0 ? depth - 1 : 0) : depth + 1;
      i = close + 1;
      continue;
    }
    text += html[i++];
  }
  flush();
  return parts;
}

std::string TrimSpace(std::string_view s) {
  size_t a = 0, b = s.size();
  while (a < b) {
    const size_t n = SpaceAt(s, a);
    if (!n) break;
    a += n;
  }
  while (b > a) {
    size_t n = 0;
    for (size_t k = 1; k <= 3 && k <= b - a; ++k) {
      if (SpaceAt(s, b - k) == k) {
        n = k;
        break;
      }
    }
    if (!n) break;
    b -= n;
  }
  return std::string(s.substr(a, b - a));
}

std::string MarkedText(const std::vector<MarkedPart>& parts) {
  std::string out;
  for (const MarkedPart& p : parts) {
    if (!p.mark) continue;
    const std::string t = TrimSpace(p.text);
    if (t.empty()) continue;
    if (!out.empty()) out += ' ';
    out += t;
  }
  return out;
}

std::string ContextMeaning(std::string_view marked, std::string_view alone) {
  std::string m = TrimSpace(marked);
  std::string a = TrimSpace(alone);
  while (!a.empty() && std::strchr(".,;:!?\"'", a.back()) != nullptr) a.pop_back();
  a = TrimSpace(a);
  if (m.empty()) return a;
  if (a.empty() || a.size() >= m.size()) return m;
  auto lower = [](unsigned char c) { return c < 0x80 ? static_cast<char>(std::tolower(c)) : static_cast<char>(c); };
  // Bytes of other scripts count as letters: a match must not start or end inside a word.
  auto letter = [](unsigned char c) { return c >= 0x80 || std::isalnum(c) != 0; };
  for (size_t at = 0; at + a.size() <= m.size(); ++at) {
    bool same = true;
    for (size_t k = 0; k < a.size() && same; ++k) {
      same = lower(static_cast<unsigned char>(m[at + k])) == lower(static_cast<unsigned char>(a[k]));
    }
    if (!same) continue;
    const bool start_ok = at == 0 || !letter(static_cast<unsigned char>(m[at - 1]));
    const size_t end = at + a.size();
    const bool end_ok = end == m.size() || !letter(static_cast<unsigned char>(m[end]));
    if (start_ok && end_ok) return m.substr(at, a.size());
  }
  return m;
}

std::string PlainText(const std::vector<MarkedPart>& parts) {
  std::string out;
  for (const MarkedPart& p : parts) out += p.text;
  return TrimSpace(out);
}

bool IsShortSelection(std::string_view selected) {
  const std::string s = TrimSpace(selected);
  if (s.empty() || s.size() > 64) return false;
  int words = 1;
  for (size_t i = 0; i < s.size(); ++i) {
    const char c = s[i];
    if (c == '.' || c == '!' || c == '?' || c == ';' || c == '\n') {
      // A trailing full stop is fine ("etc."), one inside is a sentence break.
      if (i + 1 < s.size()) return false;
    }
    if (StartsWithAt(s, i, "\xD8\x9F")) {  // Arabic question mark
      if (i + 2 < s.size()) return false;
    }
    const size_t n = SpaceAt(s, i);
    if (n) {
      ++words;
      i += n - 1;
    }
  }
  return words <= 6;
}

std::string TranslationCache::Scope(std::string_view engine, std::string_view from, std::string_view to) {
  return std::string(engine) + "|" + std::string(from) + "|" + std::string(to);
}

std::optional<std::string> TranslationCache::Get(std::string_view scope, std::string_view source) {
  std::string key = std::string(scope) + '\n' + std::string(source);
  auto it = map_.find(key);
  if (it == map_.end()) return std::nullopt;
  order_.splice(order_.begin(), order_, it->second);
  return it->second->value;
}

void TranslationCache::Put(std::string_view scope, std::string_view source, std::string translation) {
  std::string key = std::string(scope) + '\n' + std::string(source);
  const size_t size = key.size() + translation.size();
  if (size > max_bytes_ / 4) return;  // one huge segment never pushes everything else out
  if (auto it = map_.find(key); it != map_.end()) {
    bytes_ -= it->second->key.size() + it->second->value.size();
    order_.erase(it->second);
    map_.erase(it);
  }
  order_.push_front({key, std::move(translation)});
  map_[std::move(key)] = order_.begin();
  bytes_ += size;
  Evict();
}

void TranslationCache::Evict() {
  while (bytes_ > max_bytes_ && !order_.empty()) {
    const Entry& last = order_.back();
    bytes_ -= last.key.size() + last.value.size();
    map_.erase(last.key);
    order_.pop_back();
  }
}

void TranslationCache::Clear() {
  order_.clear();
  map_.clear();
  bytes_ = 0;
}

}  // namespace veyra::translate
