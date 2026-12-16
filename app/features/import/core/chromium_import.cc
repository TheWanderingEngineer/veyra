#include "app/features/import/core/chromium_import.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <system_error>

#include "app/features/bookmarks/core/bookmark_store.h"
#include "app/features/bookmarks/core/bookmark_url.h"
#include "app/features/history/core/history_url.h"
#include "app/features/import/core/import_json.h"
#include "app/services/db/database.h"
#include "app/services/util/utf8_path.h"

namespace veyra::importer {
namespace {

namespace fs = std::filesystem;

// Microseconds between 1601-01-01 and 1970-01-01.
constexpr int64_t kEpochDeltaUs = 11644473600LL * 1000000LL;
constexpr size_t kMaxProfilesPerBrowser = 50;
constexpr size_t kMaxLocalStateBytes = 16u * 1024 * 1024;
constexpr size_t kMaxEngines = 50;

bool ReadFile(const fs::path& path, size_t max_bytes, std::string* out) {
  std::error_code ec;
  const auto size = fs::file_size(path, ec);
  if (ec || size > max_bytes) return false;
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  out->resize(static_cast<size_t>(size));
  if (size && !in.read(out->data(), static_cast<std::streamsize>(size))) return false;
  return true;
}

bool IsFile(const fs::path& p) {
  std::error_code ec;
  return fs::is_regular_file(p, ec);
}

// "Default", "Profile 3", "Guest Profile" (not imported: guests keep nothing), "System Profile" (Chromium's own).
bool IsProfileDirName(std::string_view name) {
  if (name == "Default") return true;
  if (name.rfind("Profile ", 0) != 0 || name.size() <= 8 || name.size() > 14) return false;
  return std::all_of(name.begin() + 8, name.end(), [](char c) { return c >= '0' && c <= '9'; });
}

int64_t ParseInt64(std::string_view s) {
  if (s.empty() || s.size() > 19) return 0;
  int64_t v = 0;
  for (char c : s) {
    if (c < '0' || c > '9') return 0;
    v = v * 10 + (c - '0');
  }
  return v;
}

struct BookmarkWalk {
  size_t max_nodes;
  size_t nodes = 0;
  ParsedBookmarks* out;
};

// Adds the children of Chromium folder |folder| to |into|. |depth| is the nesting of |into| below its root folder.
void WalkChildren(const JsonValue& folder, std::vector<bookmarks::ImportedNode>* into, int depth, BookmarkWalk* w) {
  const JsonValue* children = folder.Find("children");
  if (!children || !children->is_array()) return;
  for (const JsonValue& child : children->array) {
    if (!child.is_object()) continue;
    if (w->nodes >= w->max_nodes) {
      ++w->out->skipped;
      continue;
    }
    const std::string type = child.StringOf("type");
    if (type == "url") {
      const std::string url = child.StringOf("url");
      if (!bookmarks::IsBookmarkableUrl(url)) {
        ++w->out->skipped;
        continue;
      }
      bookmarks::ImportedNode node;
      node.url = url;
      node.title = bookmarks::CleanTitle(child.StringOf("name"));
      node.added_ms = ChromiumTimeToUnixMs(ParseInt64(child.StringOf("date_added")));
      into->push_back(std::move(node));
      ++w->nodes;
      ++w->out->bookmarks;
    } else if (type == "folder") {
      // Too deep for Veyra's tree: its contents go into the deepest folder allowed (nothing is lost).
      if (depth + 1 > bookmarks::kMaxDepth - 2) {
        WalkChildren(child, into, depth, w);
        continue;
      }
      bookmarks::ImportedNode node;
      node.folder = true;
      node.title = bookmarks::CleanTitle(child.StringOf("name"));
      node.added_ms = ChromiumTimeToUnixMs(ParseInt64(child.StringOf("date_added")));
      ++w->nodes;
      ++w->out->folders;
      WalkChildren(child, &node.children, depth + 1, w);
      into->push_back(std::move(node));
    }
  }
}

std::string ReplaceAll(std::string s, std::string_view from, std::string_view to) {
  size_t pos = 0;
  while ((pos = s.find(from, pos)) != std::string::npos) {
    s.replace(pos, from.size(), to);
    pos += to.size();
  }
  return s;
}

// Chromium's template ("https://x.com/?q={searchTerms}&ie={inputEncoding}") as Veyra's ("...?q=%s"): the search
// terms placeholder becomes %s, every other {parameter} (optional ones end in '?') is removed with its value.
std::string ConvertTemplate(const std::string& t) {
  if (t.rfind("https://", 0) != 0 && t.rfind("http://", 0) != 0) return {};
  if (t.find("{searchTerms}") == std::string::npos) return {};
  if (t.find("%s") != std::string::npos) return {};
  std::string out = ReplaceAll(t, "{searchTerms}", "%s");
  // Other parameters: drop "{name}" / "{name?}" (leaving e.g. "&ie=" with an empty value, which engines ignore).
  for (size_t open = out.find('{'); open != std::string::npos; open = out.find('{', open)) {
    const size_t close = out.find('}', open);
    if (close == std::string::npos) return {};
    out.erase(open, close - open + 1);
  }
  return out;
}

}  // namespace

std::vector<BrowserSpec> KnownBrowsers(const std::string& base, bool mac) {
  if (base.empty()) return {};
  const fs::path b = PathFromUtf8(base);
  if (mac) {
    return {{"chrome", "Chrome", PathToUtf8(b / "Google" / "Chrome")},
            {"edge", "Edge", PathToUtf8(b / "Microsoft Edge")},
            {"brave", "Brave", PathToUtf8(b / "BraveSoftware" / "Brave-Browser")}};
  }
  return {{"chrome", "Chrome", PathToUtf8(b / "Google" / "Chrome" / "User Data")},
          {"edge", "Edge", PathToUtf8(b / "Microsoft" / "Edge" / "User Data")},
          {"brave", "Brave", PathToUtf8(b / "BraveSoftware" / "Brave-Browser" / "User Data")}};
}

std::vector<SourceProfile> DetectProfiles(const std::vector<BrowserSpec>& browsers) {
  std::vector<SourceProfile> out;
  for (const BrowserSpec& browser : browsers) {
    const fs::path root = PathFromUtf8(browser.user_data);
    std::error_code ec;
    if (!fs::is_directory(root, ec)) continue;
    std::vector<std::pair<std::string, std::string>> listed;  // dir name, display name
    std::string local_state;
    if (ReadFile(root / "Local State", kMaxLocalStateBytes, &local_state)) {
      if (auto json = ParseJson(local_state)) {
        const JsonValue* profile = json->Find("profile");
        const JsonValue* cache = profile ? profile->Find("info_cache") : nullptr;
        if (cache && cache->is_object()) {
          for (const auto& [dir_name, info] : cache->object) {
            if (!IsProfileDirName(dir_name)) continue;
            std::string name = info.StringOf("name");
            if (name.empty() || name.size() > 200) name = dir_name;
            listed.emplace_back(dir_name, name);
          }
          // The browser's own profile menu order, when Local State has one; the others keep info_cache's order.
          const JsonValue* order = profile->Find("profiles_order");
          if (order && order->is_array()) {
            auto rank = [order](const std::string& dir_name) {
              for (size_t i = 0; i < order->array.size(); ++i) {
                if (order->array[i].is_string() && order->array[i].string == dir_name) return i;
              }
              return order->array.size();
            };
            std::stable_sort(listed.begin(), listed.end(),
                             [&](const auto& a, const auto& b) { return rank(a.first) < rank(b.first); });
          }
        }
      }
    }
    // Folders Local State does not list (a missing or unreadable Local State).
    std::vector<std::string> extra;
    for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
      std::error_code dir_ec;
      if (!it->is_directory(dir_ec)) continue;
      const std::string dir_name = PathToUtf8(it->path().filename());
      if (!IsProfileDirName(dir_name)) continue;
      if (std::none_of(listed.begin(), listed.end(), [&](const auto& l) { return l.first == dir_name; })) {
        extra.push_back(dir_name);
      }
    }
    std::sort(extra.begin(), extra.end(), [](const std::string& a, const std::string& b) {
      if (a == "Default" || b == "Default") return a == "Default" && b != "Default";
      return ParseInt64(a.substr(8)) < ParseInt64(b.substr(8));
    });
    for (const std::string& e : extra) listed.emplace_back(e, e);
    size_t kept = 0;
    for (const auto& [dir_name, name] : listed) {
      if (kept >= kMaxProfilesPerBrowser) break;
      const fs::path dir = root / PathFromUtf8(dir_name);
      SourceProfile p;
      p.browser = browser.id;
      p.browser_name = browser.name;
      p.dir = PathToUtf8(dir);
      p.dir_name = dir_name;
      p.name = name;
      p.bookmarks = IsFile(dir / "Bookmarks");
      p.history = IsFile(dir / "History");
      p.engines = IsFile(dir / "Web Data");
      if (!p.bookmarks && !p.history) continue;  // Nothing worth offering (a profile never used).
      out.push_back(std::move(p));
      ++kept;
    }
  }
  return out;
}

int64_t ChromiumTimeToUnixMs(int64_t chromium_us) {
  if (chromium_us <= kEpochDeltaUs) return 0;
  return (chromium_us - kEpochDeltaUs) / 1000;
}

ParsedBookmarks ParseChromiumBookmarks(std::string_view json, size_t max_nodes) {
  ParsedBookmarks out;
  std::string error;
  auto value = ParseJson(json, JsonLimits{}, &error);
  if (!value) {
    out.error = "The bookmarks file could not be read (" + error + ").";
    return out;
  }
  const JsonValue* roots = value->Find("roots");
  if (!roots || !roots->is_object()) {
    out.error = "The bookmarks file has no bookmarks.";
    return out;
  }
  out.ok = true;
  BookmarkWalk walk{max_nodes, 0, &out};
  if (const JsonValue* bar = roots->Find("bookmark_bar")) WalkChildren(*bar, &out.bar, 1, &walk);
  if (const JsonValue* other = roots->Find("other")) WalkChildren(*other, &out.other, 1, &walk);
  if (const JsonValue* synced = roots->Find("synced")) WalkChildren(*synced, &out.mobile, 1, &walk);
  return out;
}

ParsedHistory ReadChromiumHistory(const std::string& db_path, int64_t since_ms, size_t max_visits) {
  ParsedHistory out;
  std::string error;
  std::unique_ptr<db::Database> db = db::Database::OpenReadOnly(db_path, &error);
  if (!db) {
    out.error = "The history file could not be opened.";
    return out;
  }
  const int64_t since_us = since_ms > 0 ? since_ms * 1000 + kEpochDeltaUs : 0;
  auto s = db->Prepare(
      "SELECT u.url, u.title, v.visit_time, v.transition FROM visits v JOIN urls u ON u.id = v.url"
      " WHERE v.visit_time >= ?1 ORDER BY v.visit_time DESC LIMIT ?2;");
  if (!s) {
    out.error = "The history file is not a Chromium history database.";
    return out;
  }
  s->Bind(1, since_us).Bind(2, static_cast<int64_t>(max_visits));
  while (s->Step()) {
    ChromiumVisit v;
    v.url = s->ColumnText(0);
    if (!history::ShouldRecordUrl(v.url)) {
      ++out.skipped;
      continue;
    }
    v.title = s->ColumnText(1);
    v.time_ms = ChromiumTimeToUnixMs(s->ColumnInt64(2));
    if (v.time_ms <= 0) {
      ++out.skipped;
      continue;
    }
    // Chromium's core transition: 1 typed, 2 auto bookmark, 8 reload, 9 keyword, 10 keyword generated.
    const int64_t core = s->ColumnInt64(3) & 0xFF;
    v.typed = core == 1 || core == 2 || core == 9;
    out.visits.push_back(std::move(v));
  }
  if (!s->ok()) {
    out.error = "The history file could not be read to the end.";
    out.visits.clear();
    return out;
  }
  out.ok = true;
  return out;
}

ParsedEngines ReadChromiumEngines(const std::string& db_path) {
  ParsedEngines out;
  std::unique_ptr<db::Database> db = db::Database::OpenReadOnly(db_path);
  if (!db) {
    out.error = "The search engines file could not be opened.";
    return out;
  }
  // The user's own engines: not shipped with the browser (prepopulate_id 0), not added by visiting a site
  // (safe_for_autoreplace 0, which Chromium sets for engines it found itself).
  auto s = db->Prepare(
      "SELECT short_name, keyword, url FROM keywords WHERE prepopulate_id = 0 AND safe_for_autoreplace = 0"
      " ORDER BY id;");
  if (!s) {
    out.error = "The search engines file is not a Chromium Web Data database.";
    return out;
  }
  std::set<std::string> seen;
  while (s->Step()) {
    ChromiumEngine e;
    e.name = s->ColumnText(0);
    e.keyword = s->ColumnText(1);
    e.url_template = ConvertTemplate(s->ColumnText(2));
    if (e.name.empty() || e.url_template.empty() || e.url_template.size() > 2048 || e.name.size() > 64) continue;
    if (!seen.insert(e.url_template).second) continue;
    out.engines.push_back(std::move(e));
    if (out.engines.size() >= kMaxEngines) break;
  }
  out.ok = s->ok();
  if (!out.ok) out.error = "The search engines file could not be read to the end.";
  return out;
}

bool CopyDatabase(const std::string& src, const std::string& dest, std::string* error) {
  std::error_code ec;
  const fs::path from = PathFromUtf8(src);
  const fs::path to = PathFromUtf8(dest);
  if (!fs::is_regular_file(from, ec)) {
    if (error) *error = "missing";
    return false;
  }
  fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec);
  if (ec) {
    if (error) *error = "copy failed";
    return false;
  }
  // Committed pages not yet in the main file (WAL mode). A rollback journal is not copied: it holds old pages that
  // SQLite would try to write back, which a read-only connection cannot.
  for (const char* suffix : {"-wal"}) {
    const fs::path side = PathFromUtf8(src + suffix);
    std::error_code side_ec;
    if (fs::is_regular_file(side, side_ec)) fs::copy_file(side, PathFromUtf8(dest + suffix), fs::copy_options::overwrite_existing, side_ec);
  }
  return true;
}

}  // namespace veyra::importer
