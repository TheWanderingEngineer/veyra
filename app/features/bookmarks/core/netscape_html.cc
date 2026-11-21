#include "app/features/bookmarks/core/netscape_html.h"

#include <cstdlib>

#include "app/features/bookmarks/core/bookmark_url.h"

namespace veyra::bookmarks {
namespace {

char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

// Case-insensitive find of an ASCII |needle| (lowercase) in |s| from |from|.
size_t FindCi(std::string_view s, std::string_view needle, size_t from) {
  if (needle.empty() || s.size() < needle.size()) return std::string_view::npos;
  for (size_t i = from; i + needle.size() <= s.size(); ++i) {
    size_t k = 0;
    while (k < needle.size() && Lower(s[i + k]) == needle[k]) ++k;
    if (k == needle.size()) return i;
  }
  return std::string_view::npos;
}

void AppendUtf8(std::string& out, unsigned long cp) {
  if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) cp = 0xFFFD;
  if (cp < 0x80) {
    out.push_back(static_cast<char>(cp));
  } else if (cp < 0x800) {
    out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp < 0x10000) {
    out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else {
    out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  }
}

std::string DecodeEntities(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] != '&') {
      out.push_back(s[i]);
      continue;
    }
    const size_t semi = s.find(';', i);
    if (semi == std::string_view::npos || semi - i > 10) {
      out.push_back('&');
      continue;
    }
    const std::string_view name = s.substr(i + 1, semi - i - 1);
    if (name == "amp") out.push_back('&');
    else if (name == "lt") out.push_back('<');
    else if (name == "gt") out.push_back('>');
    else if (name == "quot") out.push_back('"');
    else if (name == "apos") out.push_back('\'');
    else if (name == "nbsp") out.push_back(' ');
    else if (name.size() > 1 && name[0] == '#') {
      const bool hex = name[1] == 'x' || name[1] == 'X';
      const std::string digits(name.substr(hex ? 2 : 1));
      char* end = nullptr;
      const unsigned long cp = std::strtoul(digits.c_str(), &end, hex ? 16 : 10);
      if (digits.empty() || *end != '\0') {
        out.push_back('&');
        continue;
      }
      AppendUtf8(out, cp);
    } else {
      out.push_back('&');
      continue;
    }
    i = semi;
  }
  return out;
}

// Value of attribute |name| (lowercase) in a tag's attribute text, decoded.
std::string Attr(std::string_view attrs, std::string_view name) {
  size_t pos = 0;
  while ((pos = FindCi(attrs, name, pos)) != std::string_view::npos) {
    const bool boundary = pos == 0 || attrs[pos - 1] == ' ' || attrs[pos - 1] == '\t' ||
                          attrs[pos - 1] == '\n' || attrs[pos - 1] == '\r';
    size_t i = pos + name.size();
    while (i < attrs.size() && attrs[i] == ' ') ++i;
    if (!boundary || i >= attrs.size() || attrs[i] != '=') {
      pos += name.size();
      continue;
    }
    ++i;
    while (i < attrs.size() && attrs[i] == ' ') ++i;
    if (i >= attrs.size()) return {};
    const char quote = attrs[i];
    if (quote == '"' || quote == '\'') {
      const size_t end = attrs.find(quote, i + 1);
      return DecodeEntities(attrs.substr(i + 1, end == std::string_view::npos ? std::string_view::npos : end - i - 1));
    }
    size_t end = i;
    while (end < attrs.size() && attrs[end] != ' ' && attrs[end] != '\t') ++end;
    return DecodeEntities(attrs.substr(i, end - i));
  }
  return {};
}

int64_t SecondsAttrToMs(const std::string& v) {
  if (v.empty() || v.size() > 12) return 0;
  char* end = nullptr;
  const long long s = std::strtoll(v.c_str(), &end, 10);
  return *end == '\0' && s > 0 ? static_cast<int64_t>(s) * 1000 : 0;
}

// Text of an element up to its closing tag (e.g. "</a"); advances |pos|.
std::string ElementText(std::string_view html, std::string_view close, size_t* pos) {
  const size_t end = FindCi(html, close, *pos);
  const std::string_view raw = html.substr(*pos, end == std::string_view::npos ? std::string_view::npos : end - *pos);
  *pos = end == std::string_view::npos ? html.size() : end;
  return CleanTitle(DecodeEntities(raw));
}

std::string Escape(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (char c : s) {
    switch (c) {
      case '&': out += "&amp;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      case '"': out += "&quot;"; break;
      default: out.push_back(c);
    }
  }
  return out;
}

void WriteNode(std::string& out, const TreeNode& t, int indent, bool toolbar = false) {
  const std::string pad(static_cast<size_t>(indent) * 4, ' ');
  const Node& n = t.node;
  if (n.is_folder()) {
    out += pad + "<DT><H3 ADD_DATE=\"" + std::to_string(n.created / 1000) + "\" LAST_MODIFIED=\"" +
           std::to_string(n.modified / 1000) + "\"";
    if (toolbar) out += " PERSONAL_TOOLBAR_FOLDER=\"true\"";
    out += ">" + Escape(n.title) + "</H3>\n" + pad + "<DL><p>\n";
    for (const TreeNode& c : t.children) WriteNode(out, c, indent + 1);
    out += pad + "</DL><p>\n";
  } else {
    out += pad + "<DT><A HREF=\"" + Escape(n.url) + "\" ADD_DATE=\"" +
           std::to_string(n.created / 1000) + "\">" + Escape(n.title) + "</A>\n";
  }
}

}  // namespace

ParseResult ParseNetscapeHtml(std::string_view html, size_t max_nodes) {
  ParseResult result;
  // Children lists of the open <DL>s. A folder's list stays valid while it is
  // open: nothing is added to its parent until its </DL>.
  std::vector<std::vector<ImportedNode>*> stack{&result.roots};
  std::vector<ImportedNode>* pending = nullptr;  // Folder whose <DL> comes next.
  size_t count = 0;
  // Keep room for an "Imported" folder under a root.
  const size_t max_depth = static_cast<size_t>(kMaxDepth) - 2;

  size_t i = 0;
  while ((i = html.find('<', i)) != std::string_view::npos) {
    if (html.substr(i, 4) == "<!--") {
      const size_t end = html.find("-->", i + 4);
      if (end == std::string_view::npos) break;
      i = end + 3;
      continue;
    }
    const size_t end = html.find('>', i);
    if (end == std::string_view::npos) break;
    std::string_view tag = html.substr(i + 1, end - i - 1);
    i = end + 1;
    const bool closing = !tag.empty() && tag.front() == '/';
    if (closing) tag.remove_prefix(1);
    size_t name_end = 0;
    while (name_end < tag.size() && tag[name_end] != ' ' && tag[name_end] != '\t' &&
           tag[name_end] != '\n' && tag[name_end] != '\r') {
      ++name_end;
    }
    std::string name;
    for (char c : tag.substr(0, name_end)) name.push_back(Lower(c));
    const std::string_view attrs = tag.substr(name_end);

    if (name == "dl") {
      if (closing) {
        if (stack.size() > 1) stack.pop_back();
      } else {
        stack.push_back(pending ? pending : stack.back());
      }
      pending = nullptr;
    } else if (name == "h3" && !closing) {
      std::string title = ElementText(html, "</h3", &i);
      if (count >= max_nodes) {
        ++result.skipped;
        pending = stack.back();  // Contents go to the current folder.
        continue;
      }
      if (stack.size() > max_depth) {
        pending = stack.back();  // Too deep: flatten into the current folder.
        continue;
      }
      ImportedNode folder;
      folder.folder = true;
      folder.toolbar = Attr(attrs, "personal_toolbar_folder") == "true";
      folder.title = std::move(title);
      folder.added_ms = SecondsAttrToMs(Attr(attrs, "add_date"));
      stack.back()->push_back(std::move(folder));
      pending = &stack.back()->back().children;
      ++count;
      ++result.folders;
    } else if (name == "a" && !closing) {
      pending = nullptr;
      std::string title = ElementText(html, "</a", &i);
      const std::string url = Attr(attrs, "href");
      if (count >= max_nodes || !IsBookmarkableUrl(url)) {
        ++result.skipped;
        continue;
      }
      ImportedNode bookmark;
      bookmark.url = url;
      bookmark.title = title.empty() ? url : std::move(title);
      bookmark.added_ms = SecondsAttrToMs(Attr(attrs, "add_date"));
      stack.back()->push_back(std::move(bookmark));
      ++count;
      ++result.bookmarks;
    }
  }
  return result;
}

std::string ExportNetscapeHtml(const std::vector<TreeNode>& roots) {
  std::string out =
      "<!DOCTYPE NETSCAPE-Bookmark-file-1>\n"
      "<!-- This is an automatically generated file.\n"
      "     It will be read and overwritten.\n"
      "     DO NOT EDIT! -->\n"
      "<META HTTP-EQUIV=\"Content-Type\" CONTENT=\"text/html; charset=UTF-8\">\n"
      "<TITLE>Bookmarks</TITLE>\n"
      "<H1>Bookmarks</H1>\n"
      "<DL><p>\n";
  for (const TreeNode& r : roots) {
    if (r.node.root == "bar") {
      WriteNode(out, r, 1, /*toolbar=*/true);
    } else if (r.node.root == "other") {
      for (const TreeNode& c : r.children) WriteNode(out, c, 1);
    } else if (!r.children.empty()) {
      WriteNode(out, r, 1);
    }
  }
  out += "</DL><p>\n";
  return out;
}

Status ImportNodes(BookmarkStore& store, int64_t parent_id,
                   const std::vector<ImportedNode>& nodes, int* added) {
  for (const ImportedNode& n : nodes) {
    int64_t id = 0;
    const Status status = n.folder ? store.AddFolder(parent_id, -1, n.title, &id)
                                   : store.AddBookmark(parent_id, -1, n.title, n.url, &id);
    if (status == Status::kInvalidArgument) continue;  // e.g. a URL the store refuses.
    if (status != Status::kOk) return status;
    if (added) ++*added;
    if (n.folder) {
      const Status inner = ImportNodes(store, id, n.children, added);
      if (inner != Status::kOk) return inner;
    }
  }
  return Status::kOk;
}

}  // namespace veyra::bookmarks
