#include "app/features/readinglist/core/page_snapshot.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <utility>
#include <vector>

#include "app/features/readinglist/core/reading_list_url.h"

namespace veyra::readinglist {
namespace {

// ------------------------------------------------------------------ text helpers

char Lower(char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); }

std::string LowerCopy(std::string_view s) {
  std::string out(s.size(), '\0');
  std::transform(s.begin(), s.end(), out.begin(), Lower);
  return out;
}

// |title| without the site name sites add to it ("The story | Example News", "Example News - The story"), when the
// name is the page's site name or host. Titles that are only the site name stay as they are.
std::string StripSiteName(const std::string& title, std::string_view site, std::string_view host) {
  // | - en dash, em dash, middle dot :: and right guillemet (UTF-8).
  static constexpr std::string_view kSeparators[] = {" | ",          " - ",  " \xE2\x80\x93 ", " \xE2\x80\x94 ",
                                                     " \xC2\xB7 ", " :: ", " \xC2\xBB "};
  std::vector<std::string> names;
  if (!site.empty()) names.push_back(LowerCopy(site));
  if (!host.empty()) names.push_back(LowerCopy(host));  // SiteOfUrl: without "www."
  const std::string lower = LowerCopy(title);
  for (std::string_view sep : kSeparators) {
    for (const std::string& name : names) {
      const std::string suffix = std::string(sep) + name;
      if (lower.size() > suffix.size() && lower.compare(lower.size() - suffix.size(), suffix.size(), suffix) == 0) {
        return title.substr(0, title.size() - suffix.size());
      }
      const std::string prefix = name + std::string(sep);
      if (lower.size() > prefix.size() && lower.compare(0, prefix.size(), prefix) == 0) return title.substr(prefix.size());
    }
  }
  return title;
}

bool IsSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }

// Case-insensitive find of |needle| (lowercase) in |s| from |from|.
size_t FindNoCase(std::string_view s, std::string_view needle, size_t from) {
  if (needle.empty()) return from;
  for (size_t i = from; i + needle.size() <= s.size(); ++i) {
    size_t k = 0;
    while (k < needle.size() && Lower(s[i + k]) == needle[k]) ++k;
    if (k == needle.size()) return i;
  }
  return std::string_view::npos;
}

void AppendUtf8(uint32_t cp, std::string* out) {
  if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) cp = 0xFFFD;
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

// Character references a serialized DOM uses (&amp; &lt; &gt; &quot; &nbsp;, numeric ones) plus a few common
// named ones in attribute values. Unknown names stay as they are.
std::string DecodeEntities(std::string_view s) {
  if (s.find('&') == std::string_view::npos) return std::string(s);
  static constexpr std::pair<std::string_view, uint32_t> kNamed[] = {
      {"amp", '&'},     {"lt", '<'},       {"gt", '>'},       {"quot", '"'},     {"apos", '\''},
      {"nbsp", 0xA0},   {"mdash", 0x2014}, {"ndash", 0x2013}, {"hellip", 0x2026}, {"rsquo", 0x2019},
      {"lsquo", 0x2018}, {"rdquo", 0x201D}, {"ldquo", 0x201C}, {"copy", 0xA9}};
  std::string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size();) {
    if (s[i] != '&') {
      out.push_back(s[i++]);
      continue;
    }
    const size_t semi = s.find(';', i + 1);
    if (semi == std::string_view::npos || semi - i > 12) {
      out.push_back(s[i++]);
      continue;
    }
    const std::string_view name = s.substr(i + 1, semi - i - 1);
    bool done = false;
    if (name.size() > 1 && name[0] == '#') {
      uint32_t cp = 0;
      bool ok = true;
      const bool hex = name[1] == 'x' || name[1] == 'X';
      for (size_t k = hex ? 2 : 1; k < name.size() && ok; ++k) {
        const char c = name[k];
        uint32_t d = 0;
        if (c >= '0' && c <= '9') d = static_cast<uint32_t>(c - '0');
        else if (hex && c >= 'a' && c <= 'f') d = static_cast<uint32_t>(c - 'a' + 10);
        else if (hex && c >= 'A' && c <= 'F') d = static_cast<uint32_t>(c - 'A' + 10);
        else ok = false;
        cp = cp * (hex ? 16 : 10) + d;
        if (cp > 0x10FFFF) ok = false;
      }
      if (ok && name.size() > (hex ? 2u : 1u)) {
        AppendUtf8(cp, &out);
        done = true;
      }
    } else {
      for (const auto& [n, cp] : kNamed) {
        if (n == name) {
          AppendUtf8(cp, &out);
          done = true;
          break;
        }
      }
    }
    if (done) {
      i = semi + 1;
    } else {
      out.push_back(s[i++]);
    }
  }
  return out;
}

// Number of code points of UTF-8 |s| (continuation bytes are not counted).
size_t CodePoints(std::string_view s) {
  size_t n = 0;
  for (char c : s) n += (static_cast<unsigned char>(c) & 0xC0) != 0x80;
  return n;
}

// ------------------------------------------------------------------ tokenizer

struct Attr {
  std::string name;  // lowercase
  std::string value;  // decoded
};

struct Tag {
  std::string name;  // lowercase
  bool end = false;
  bool self_closing = false;
  std::vector<Attr> attrs;
  size_t begin = 0;  // index of '<'
  size_t after = 0;  // index after '>'

  const std::string* Get(std::string_view attr) const {
    for (const Attr& a : attrs) {
      if (a.name == attr) return &a.value;
    }
    return nullptr;
  }
  std::string Value(std::string_view attr) const {
    const std::string* v = Get(attr);
    return v ? *v : std::string();
  }
};

bool IsNameChar(char c) {
  return std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == ':' || c == '.';
}

// Parses the tag starting at html[lt] == '<' (followed by a letter or '/'). False if it is not a tag.
bool ParseTag(std::string_view html, size_t lt, Tag* tag) {
  size_t i = lt + 1;
  tag->end = i < html.size() && html[i] == '/';
  if (tag->end) ++i;
  if (i >= html.size() || !std::isalpha(static_cast<unsigned char>(html[i]))) return false;
  const size_t name_start = i;
  while (i < html.size() && IsNameChar(html[i])) ++i;
  tag->name = LowerCopy(html.substr(name_start, i - name_start));
  tag->begin = lt;
  tag->attrs.clear();
  tag->self_closing = false;
  while (i < html.size()) {
    while (i < html.size() && IsSpace(html[i])) ++i;
    if (i >= html.size()) break;
    if (html[i] == '>') {
      tag->after = i + 1;
      return true;
    }
    if (html[i] == '/') {
      tag->self_closing = true;
      ++i;
      continue;
    }
    const size_t an = i;
    while (i < html.size() && !IsSpace(html[i]) && html[i] != '=' && html[i] != '>' && html[i] != '/') ++i;
    Attr attr;
    attr.name = LowerCopy(html.substr(an, i - an));
    while (i < html.size() && IsSpace(html[i])) ++i;
    if (i < html.size() && html[i] == '=') {
      ++i;
      while (i < html.size() && IsSpace(html[i])) ++i;
      if (i < html.size() && (html[i] == '"' || html[i] == '\'')) {
        const char q = html[i++];
        const size_t close = html.find(q, i);
        if (close == std::string_view::npos) return false;
        attr.value = DecodeEntities(html.substr(i, close - i));
        i = close + 1;
      } else {
        const size_t vs = i;
        while (i < html.size() && !IsSpace(html[i]) && html[i] != '>') ++i;
        attr.value = DecodeEntities(html.substr(vs, i - vs));
      }
    }
    if (!attr.name.empty() && !tag->end) tag->attrs.push_back(std::move(attr));
    if (i == an) ++i;  // never stall on an odd character
  }
  tag->after = html.size();
  return true;
}

bool IsVoid(std::string_view name) {
  static constexpr std::string_view kVoid[] = {"area", "base", "br",   "col",    "embed", "hr",    "img",
                                               "input", "link", "meta", "param", "source", "track", "wbr"};
  return std::find(std::begin(kVoid), std::end(kVoid), name) != std::end(kVoid);
}

// Elements whose content is serialized literally (no tags inside).
bool IsRawText(std::string_view name) {
  static constexpr std::string_view kRaw[] = {"script", "style",   "textarea", "title",    "xmp",
                                              "iframe", "noembed", "noframes", "noscript", "plaintext"};
  return std::find(std::begin(kRaw), std::end(kRaw), name) != std::end(kRaw);
}

// Readability-readerable.js 0.6.0 (REGEXPS.unlikelyCandidates / okMaybeItsACandidate), as substrings.
bool UnlikelyCandidate(std::string_view class_and_id) {
  if (class_and_id.size() <= 1) return false;
  const std::string s = LowerCopy(class_and_id);
  static constexpr std::string_view kUnlikely[] = {
      "-ad-",   "ai2html",  "banner",      "breadcrumbs", "combx",     "comment", "community", "cover-wrap",
      "disqus", "extra",    "footer",      "gdpr",        "header",    "legends", "menu",      "related",
      "remark", "replies",  "rss",         "shoutbox",    "sidebar",   "skyscraper", "social", "sponsor",
      "supplemental", "ad-break", "agegate", "pagination", "pager",   "popup",   "yom-remote"};
  static constexpr std::string_view kOk[] = {"and", "article", "body", "column", "content", "main", "mathjax", "shadow"};
  bool unlikely = false;
  for (std::string_view w : kUnlikely) unlikely = unlikely || s.find(w) != std::string::npos;
  if (!unlikely) return false;
  for (std::string_view w : kOk) {
    if (s.find(w) != std::string::npos) return false;
  }
  return true;
}

bool HiddenByAttributes(const Tag& t) {
  if (t.Get("hidden")) return true;
  const std::string aria = LowerCopy(t.Value("aria-hidden"));
  if (aria == "true" && t.Value("class").find("fallback-image") == std::string::npos) return true;
  std::string style = LowerCopy(t.Value("style"));
  std::erase_if(style, [](char c) { return IsSpace(c); });
  return style.find("display:none") != std::string::npos || style.find("visibility:hidden") != std::string::npos;
}

bool IsContentBlock(std::string_view n) {
  static constexpr std::string_view kBlocks[] = {"p",  "li", "pre", "blockquote", "h1", "h2", "h3",
                                                 "h4", "h5", "h6",  "dd",         "figcaption", "td"};
  return std::find(std::begin(kBlocks), std::end(kBlocks), n) != std::end(kBlocks);
}

bool IsExcludedContainer(std::string_view n) {
  static constexpr std::string_view kExcluded[] = {"nav", "header", "footer", "aside", "form", "button", "select", "menu"};
  return std::find(std::begin(kExcluded), std::end(kExcluded), n) != std::end(kExcluded);
}

// ------------------------------------------------------------------ analysis

struct Open {
  std::string name;
  bool hidden = false;    // this element or an ancestor
  bool excluded = false;  // inside navigation, a header, footer, aside, form or an unlikely container
  bool candidate = false;  // p, pre, article, div (Readability's nodes)
  bool skip = false;       // unlikely class/id, "li p", hidden
  bool unlikely_tree = false;  // inside an unlikely container (Readability removes it with its children)
  bool br_child = false;   // div > br
  bool started = false;    // trimmed text length bookkeeping
  size_t len = 0;
  size_t trail = 0;
  bool content = false;    // counts as article text
  bool capture = false;    // collects the excerpt fallback
};

class Analyzer {
 public:
  Analyzer(std::string_view html, std::string_view page_url) : html_(html), page_url_(page_url) {}

  PageMeta Run() {
    size_t i = 0;
    const size_t n = html_.size();
    while (i < n) {
      const size_t lt = html_.find('<', i);
      if (lt == std::string_view::npos) {
        Text(html_.substr(i));
        break;
      }
      if (lt > i) Text(html_.substr(i, lt - i));
      if (html_.compare(lt, 4, "<!--") == 0) {
        const size_t end = html_.find("-->", lt + 4);
        i = end == std::string_view::npos ? n : end + 3;
        continue;
      }
      if (lt + 1 < n && (html_[lt + 1] == '!' || html_[lt + 1] == '?')) {
        const size_t end = html_.find('>', lt);
        i = end == std::string_view::npos ? n : end + 1;
        continue;
      }
      Tag tag;
      if (!ParseTag(html_, lt, &tag)) {
        Text(html_.substr(lt, 1));
        i = lt + 1;
        continue;
      }
      i = tag.after;
      if (tag.end) {
        End(tag.name);
        continue;
      }
      Start(tag);
      if (IsRawText(tag.name) && !tag.self_closing) {
        const size_t close = FindNoCase(html_, "</" + tag.name, i);
        const size_t content_end = close == std::string_view::npos ? n : close;
        if (tag.name == "title" && meta_title_.empty()) {
          meta_title_ = CleanText(DecodeEntities(html_.substr(i, content_end - i)), 1024);
        }
        if (close == std::string_view::npos) {
          i = n;
        } else {
          const size_t gt = html_.find('>', close);
          i = gt == std::string_view::npos ? n : gt + 1;
        }
        End(tag.name);
      }
    }
    while (!stack_.empty()) Pop();
    return Finish();
  }

 private:
  void Start(const Tag& t) {
    const std::string& name = t.name;
    if (name == "html") {
      meta_.lang = CleanText(t.Value("lang"), 35);
      const std::string dir = LowerCopy(t.Value("dir"));
      if (dir == "rtl" || dir == "ltr") meta_.dir = dir;
    } else if (name == "meta") {
      Meta(t);
    }
    if (name == "br" && !stack_.empty() && stack_.back().name == "div") stack_.back().br_child = true;
    if (IsVoid(name) || t.self_closing) return;
    Open o;
    o.name = name;
    const Open* parent = stack_.empty() ? nullptr : &stack_.back();
    const std::string class_and_id = t.Value("class") + " " + t.Value("id");
    const bool unlikely = UnlikelyCandidate(class_and_id);
    o.hidden = (parent && parent->hidden) || HiddenByAttributes(t);
    o.excluded = (parent && parent->excluded) || IsExcludedContainer(name) ||
                 (unlikely && (name == "div" || name == "section" || name == "aside" || name == "ul"));
    o.candidate = name == "p" || name == "pre" || name == "article" || name == "div";
    bool in_li = false;
    for (const Open& a : stack_) in_li = in_li || a.name == "li";
    o.skip = o.hidden || unlikely || (name == "p" && in_li);
    o.unlikely_tree = (parent && parent->unlikely_tree) ||
                      (unlikely && (name == "div" || name == "section" || name == "aside" || name == "ul"));
    bool in_content = false;
    for (const Open& a : stack_) in_content = in_content || a.content;
    o.content = IsContentBlock(name) && !in_content;
    o.capture = name == "p" && excerpt_fallback_.empty() && !capturing_ && !o.hidden && !o.excluded;
    if (o.capture) {
      capturing_ = true;
      capture_.clear();
    }
    stack_.push_back(std::move(o));
  }

  void End(const std::string& name) {
    auto it = std::find_if(stack_.rbegin(), stack_.rend(), [&](const Open& o) { return o.name == name; });
    if (it == stack_.rend()) return;
    const size_t keep = static_cast<size_t>(stack_.rend() - it) - 1;
    while (stack_.size() > keep) Pop();
  }

  void Pop() {
    Open o = std::move(stack_.back());
    stack_.pop_back();
    if (o.capture) {
      capturing_ = false;
      const std::string text = CleanText(DecodeEntities(capture_), 4096);
      if (CodePoints(text) >= 80) excerpt_fallback_ = text;
    }
    if (!o.candidate || o.skip || o.unlikely_tree) return;
    if (o.name == "div" && !o.br_child) return;
    const size_t length = o.len - o.trail;
    if (length < 140) return;
    score_ += std::sqrt(static_cast<double>(length - 140));
  }

  void Text(std::string_view raw) {
    if (stack_.empty() || raw.empty()) return;
    const std::string decoded = DecodeEntities(raw);
    std::string_view text = decoded;
    if (capturing_ && capture_.size() < 8192) capture_.append(raw.substr(0, 8192 - capture_.size()));
    // Article text: inside a content block, not hidden or excluded.
    const Open& top = stack_.back();
    bool in_content = false;
    for (const Open& a : stack_) in_content = in_content || a.content;
    if (in_content && !top.hidden && !top.excluded) {
      bool space = false;
      for (size_t k = 0; k < text.size(); ++k) {
        const char c = text[k];
        if ((static_cast<unsigned char>(c) & 0xC0) == 0x80) continue;
        if (IsSpace(c)) {
          space = true;
          continue;
        }
        if (space) ++text_chars_;
        space = false;
        ++text_chars_;
      }
    }
    // Candidates: textContent().trim().length, every open candidate (nested ones each count, as in Readability).
    for (Open& o : stack_) {
      if (!o.candidate || o.skip) continue;
      for (size_t k = 0; k < text.size(); ++k) {
        const unsigned char c = static_cast<unsigned char>(text[k]);
        if ((c & 0xC0) == 0x80) continue;
        // JavaScript's trim() also removes U+00A0 (C2 A0).
        const bool ws = IsSpace(static_cast<char>(c)) || (c == 0xC2 && k + 1 < text.size() &&
                                                          static_cast<unsigned char>(text[k + 1]) == 0xA0);
        if (ws) {
          if (o.started) {
            ++o.len;
            ++o.trail;
          }
        } else {
          o.started = true;
          ++o.len;
          o.trail = 0;
        }
      }
    }
  }

  void Meta(const Tag& t) {
    std::string key = LowerCopy(t.Value("property"));
    if (key.empty()) key = LowerCopy(t.Value("name"));
    const std::string* content = t.Get("content");
    if (key.empty() || !content) return;
    auto set = [&](std::string* field, size_t max) {
      if (field->empty()) *field = CleanText(*content, max);
    };
    if (key == "og:title") set(&og_title_, 1024);
    else if (key == "twitter:title") set(&tw_title_, 1024);
    else if (key == "og:site_name") set(&meta_.site, 200);
    else if (key == "og:description") set(&og_desc_, 2048);
    else if (key == "description") set(&desc_, 2048);
    else if (key == "twitter:description") set(&tw_desc_, 2048);
    else if (key == "og:image" || key == "og:image:secure_url" || key == "og:image:url") set(&og_image_, 4096);
    else if (key == "twitter:image" || key == "twitter:image:src") set(&tw_image_, 4096);
  }

  // |ref| resolved against the page URL; https only (http becomes nothing: it would be mixed content).
  std::string Resolve(const std::string& ref) const {
    if (ref.empty()) return {};
    std::string url;
    if (ref.rfind("https://", 0) == 0) {
      url = ref;
    } else if (ref.rfind("//", 0) == 0) {
      url = "https:" + ref;
    } else if (ref.front() == '/' && page_url_.rfind("https://", 0) == 0) {
      const size_t slash = page_url_.find('/', 8);
      url = std::string(page_url_.substr(0, slash)) + ref;
    } else {
      return {};
    }
    return IsSaveableUrl(url) ? url : std::string();
  }

  PageMeta Finish() {
    meta_.title = StripSiteName(!og_title_.empty() ? og_title_ : !tw_title_.empty() ? tw_title_ : meta_title_, meta_.site,
                                SiteOfUrl(page_url_));
    const std::string& desc = !og_desc_.empty() ? og_desc_ : !desc_.empty() ? desc_ : !tw_desc_.empty() ? tw_desc_ : excerpt_fallback_;
    meta_.excerpt = CleanText(desc, 600);
    meta_.lead_image = Resolve(!og_image_.empty() ? og_image_ : tw_image_);
    meta_.score = score_;
    meta_.readerable = score_ > 20;
    meta_.text_chars = text_chars_;
    return meta_;
  }

  std::string_view html_;
  std::string_view page_url_;
  std::vector<Open> stack_;
  PageMeta meta_;
  double score_ = 0;
  size_t text_chars_ = 0;
  std::string meta_title_, og_title_, tw_title_, og_desc_, desc_, tw_desc_, og_image_, tw_image_;
  bool capturing_ = false;
  std::string capture_;
  std::string excerpt_fallback_;
};

}  // namespace

PageMeta AnalyzePage(std::string_view html, std::string_view page_url) {
  if (html.size() > kMaxSourceBytes) return PageMeta();
  return Analyzer(html, page_url).Run();
}

std::string StripForSnapshot(std::string_view html) {
  if (html.size() > kMaxSourceBytes) return {};
  static constexpr std::string_view kDropWithContent[] = {"script", "style", "template", "iframe", "object",
                                                          "svg",    "canvas", "audio",  "video",  "math"};
  static constexpr std::string_view kDropTag[] = {"link", "embed", "base"};
  std::string out;
  out.reserve(std::min(html.size(), kMaxSnapshotBytes));
  size_t i = 0;
  const size_t n = html.size();
  while (i < n) {
    const size_t lt = html.find('<', i);
    if (lt == std::string_view::npos) {
      out.append(html.substr(i));
      break;
    }
    out.append(html.substr(i, lt - i));
    if (html.compare(lt, 4, "<!--") == 0) {
      const size_t end = html.find("-->", lt + 4);
      i = end == std::string_view::npos ? n : end + 3;
      continue;
    }
    Tag tag;
    if (lt + 1 >= n || html[lt + 1] == '!' || html[lt + 1] == '?' || !ParseTag(html, lt, &tag)) {
      // Doctype and the like are kept; anything else that is not a tag is text.
      const size_t end = (lt + 1 < n && (html[lt + 1] == '!' || html[lt + 1] == '?')) ? html.find('>', lt) : lt;
      const size_t stop = end == std::string_view::npos ? n : end + 1;
      out.append(html.substr(lt, stop - lt));
      i = stop;
      continue;
    }
    const bool drop_all = std::find(std::begin(kDropWithContent), std::end(kDropWithContent), tag.name) !=
                          std::end(kDropWithContent);
    const bool drop_tag =
        std::find(std::begin(kDropTag), std::end(kDropTag), tag.name) != std::end(kDropTag);
    if (drop_tag) {
      i = tag.after;
      continue;
    }
    if (!drop_all) {
      out.append(html.substr(lt, tag.after - lt));
      i = tag.after;
      if (!tag.end && !tag.self_closing && IsRawText(tag.name)) {
        // Copy the literal content as is (noscript, title, textarea).
        const size_t close = FindNoCase(html, "</" + tag.name, i);
        const size_t stop = close == std::string_view::npos ? n : close;
        out.append(html.substr(i, stop - i));
        i = stop;
      }
      continue;
    }
    if (tag.end || tag.self_closing) {
      i = tag.after;
      continue;
    }
    // Skip to the matching end tag (nested elements of the same name counted, for svg and math).
    size_t depth = 1;
    size_t pos = tag.after;
    const std::string open = "<" + tag.name;
    const std::string close = "</" + tag.name;
    if (IsRawText(tag.name)) {
      const size_t c = FindNoCase(html, close, pos);
      pos = c == std::string_view::npos ? n : c;
      depth = 0;
      if (pos < n) {
        const size_t gt = html.find('>', pos);
        pos = gt == std::string_view::npos ? n : gt + 1;
      }
    }
    while (depth > 0 && pos < n) {
      const size_t c = FindNoCase(html, close, pos);
      if (c == std::string_view::npos) {
        pos = n;
        break;
      }
      size_t o = FindNoCase(html, open, pos);
      while (o != std::string_view::npos && o < c) {
        const char next = o + open.size() < n ? html[o + open.size()] : '>';
        if (IsSpace(next) || next == '>' || next == '/') ++depth;
        o = FindNoCase(html, open, o + open.size());
      }
      --depth;
      const size_t gt = html.find('>', c);
      pos = gt == std::string_view::npos ? n : gt + 1;
    }
    i = pos;
  }
  if (out.size() > kMaxSnapshotBytes) {
    size_t cut = out.rfind('<', kMaxSnapshotBytes);
    if (cut == std::string::npos) cut = kMaxSnapshotBytes;
    // Never in the middle of a UTF-8 sequence ('<' is ASCII, so only the fallback needs this).
    while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80) --cut;
    out.resize(cut);
  }
  return out;
}

uint32_t EstimateMinutes(size_t chars, std::string_view lang) {
  static constexpr std::pair<std::string_view, double> kCpm[] = {
      {"ar", 612}, {"de", 920}, {"es", 1025}, {"en", 987}, {"fi", 1078}, {"fr", 998}, {"he", 833}, {"it", 950},
      {"jw", 357}, {"nl", 978}, {"pl", 916},  {"pt", 913}, {"ru", 986},  {"sk", 885}, {"sv", 917}, {"tr", 1054},
      // Persian and Urdu are not in the study: the Arabic figure (same script) stands in for them.
      {"zh", 255}, {"fa", 612}, {"ur", 612}};
  std::string primary = LowerCopy(lang.substr(0, lang.find_first_of("-_")));
  double cpm = 987;
  for (const auto& [code, value] : kCpm) {
    if (code == primary) cpm = value;
  }
  const double minutes = std::round(static_cast<double>(chars) / cpm);
  return static_cast<uint32_t>(std::max(1.0, minutes));
}

}  // namespace veyra::readinglist
