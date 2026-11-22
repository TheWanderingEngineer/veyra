#include "app/features/shields/core/site_policy.h"

#include <algorithm>
#include <cctype>

namespace veyra::shields {
namespace {

std::string Lower(std::string_view s) {
  std::string out(s);
  for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

bool StartsWithCI(std::string_view s, std::string_view prefix) {
  if (s.size() < prefix.size()) return false;
  for (size_t i = 0; i < prefix.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(s[i])) != prefix[i]) return false;
  }
  return true;
}

std::string_view StripWww(std::string_view host) {
  if (host.size() > 4 && host.substr(0, 4) == "www.") host.remove_prefix(4);
  return host;
}

}  // namespace

std::string HostOfUrl(std::string_view url) {
  size_t start;
  if (StartsWithCI(url, "http://")) {
    start = 7;
  } else if (StartsWithCI(url, "https://")) {
    start = 8;
  } else {
    return {};
  }
  std::string_view rest = url.substr(start);
  rest = rest.substr(0, rest.find_first_of("/?#"));
  if (const size_t at = rest.rfind('@'); at != std::string_view::npos) {
    rest.remove_prefix(at + 1);
  }
  if (!rest.empty() && rest.front() == '[') {
    const size_t close = rest.find(']');
    if (close == std::string_view::npos) return {};
    return Lower(rest.substr(0, close + 1));
  }
  rest = rest.substr(0, rest.find(':'));
  while (!rest.empty() && rest.back() == '.') rest.remove_suffix(1);
  return Lower(rest);
}

std::string SiteKeyForUrl(std::string_view url) {
  return std::string(StripWww(HostOfUrl(url)));
}

std::optional<std::string> NormalizeHost(std::string_view input, bool strip_www) {
  while (!input.empty() && std::isspace(static_cast<unsigned char>(input.front()))) {
    input.remove_prefix(1);
  }
  while (!input.empty() && std::isspace(static_cast<unsigned char>(input.back()))) {
    input.remove_suffix(1);
  }
  if (input.empty() || input.size() > 2048) return std::nullopt;
  std::string host;
  if (StartsWithCI(input, "http://") || StartsWithCI(input, "https://")) {
    host = HostOfUrl(input);
  } else {
    std::string_view rest = input.substr(0, input.find_first_of("/?#"));
    if (!rest.empty() && rest.front() == '[') {
      host = Lower(rest.substr(0, rest.find(']') + 1));
    } else {
      rest = rest.substr(0, rest.find(':'));
      host = Lower(rest);
    }
  }
  while (!host.empty() && host.back() == '.') host.pop_back();
  if (host.empty() || host.size() > 253) return std::nullopt;
  if (host.front() == '[') {
    if (host.size() < 4 || host.back() != ']') return std::nullopt;
    for (size_t i = 1; i + 1 < host.size(); ++i) {
      const char c = host[i];
      if (!std::isxdigit(static_cast<unsigned char>(c)) && c != ':' && c != '.') {
        return std::nullopt;
      }
    }
    return host;
  }
  size_t label = 0;
  for (char c : host) {
    if (c == '.') {
      if (label == 0) return std::nullopt;
      label = 0;
      continue;
    }
    const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
    if (!ok || ++label > 63) return std::nullopt;
  }
  if (label == 0) return std::nullopt;
  if (strip_www) host = std::string(StripWww(host));
  return host;
}

bool HostMatches(const std::set<std::string, std::less<>>& set, std::string_view host) {
  if (set.empty() || host.empty()) return false;
  for (;;) {
    if (set.find(host) != set.end()) return true;
    const size_t dot = host.find('.');
    if (dot == std::string_view::npos) return false;
    host.remove_prefix(dot + 1);
  }
}

HostListResult NormalizeHostList(const std::vector<std::string>& input,
                                 bool strip_www, size_t max_entries) {
  HostListResult r;
  std::set<std::string> unique;
  for (const std::string& entry : input) {
    std::optional<std::string> host = NormalizeHost(entry, strip_www);
    if (!host) {
      if (r.rejected.size() < 100) r.rejected.push_back(entry.substr(0, 256));
      continue;
    }
    if (unique.size() >= max_entries) {
      if (r.rejected.size() < 100) r.rejected.push_back(entry.substr(0, 256));
      continue;
    }
    unique.insert(*host);
  }
  r.hosts.assign(unique.begin(), unique.end());
  return r;
}

bool SiteSettings::SiteEnabled(std::string_view site_key) const {
  return !HostMatches(allow, site_key);
}

std::optional<Level> SiteSettings::SiteLevel(std::string_view site_key) const {
  if (levels.empty()) return std::nullopt;
  for (;;) {
    auto it = levels.find(site_key);
    if (it != levels.end()) return it->second;
    const size_t dot = site_key.find('.');
    if (dot == std::string_view::npos) return std::nullopt;
    site_key.remove_prefix(dot + 1);
  }
}

Level EffectiveLevel(Level global, const SiteSettings& settings,
                     std::string_view site_key, bool is_private) {
  if (!site_key.empty() && !settings.SiteEnabled(site_key)) return Level::kOff;
  Level level = global;
  if (!site_key.empty()) {
    if (std::optional<Level> site = settings.SiteLevel(site_key)) level = *site;
  }
  if (is_private && level == Level::kOff) level = Level::kStandard;  // INC-007
  return level;
}

const std::vector<db::Migration>& ShieldsDbMigrations() {
  static const std::vector<db::Migration> migrations = {
      {1,
       "CREATE TABLE allow_sites (host TEXT PRIMARY KEY NOT NULL) WITHOUT ROWID;"
       "CREATE TABLE block_hosts (host TEXT PRIMARY KEY NOT NULL) WITHOUT ROWID;"
       "CREATE TABLE site_levels (host TEXT PRIMARY KEY NOT NULL,"
       " level TEXT NOT NULL) WITHOUT ROWID;"},
  };
  return migrations;
}

SiteSettings LoadSiteSettings(db::Database& db) {
  SiteSettings s;
  if (auto st = db.Prepare("SELECT host FROM allow_sites")) {
    while (st->Step()) s.allow.insert(st->ColumnText(0));
  }
  if (auto st = db.Prepare("SELECT host FROM block_hosts")) {
    while (st->Step()) s.block.insert(st->ColumnText(0));
  }
  if (auto st = db.Prepare("SELECT host, level FROM site_levels")) {
    while (st->Step()) {
      const std::optional<Level> level = ParseLevel(st->ColumnText(1));
      if (level && *level != Level::kOff) s.levels[st->ColumnText(0)] = *level;
    }
  }
  return s;
}

bool SaveSiteSettings(db::Database& db, const SiteSettings& settings) {
  db::Transaction tx(db);
  if (!tx.active()) return false;
  if (!db.Execute("DELETE FROM allow_sites; DELETE FROM block_hosts; DELETE FROM site_levels;")) {
    return false;
  }
  auto insert_all = [&](const char* sql, const auto& hosts) {
    auto st = db.Prepare(sql);
    if (!st) return false;
    for (const std::string& host : hosts) {
      st->Reset();
      st->Bind(1, host);
      if (!st->Run()) return false;
    }
    return true;
  };
  if (!insert_all("INSERT INTO allow_sites(host) VALUES(?1)", settings.allow) ||
      !insert_all("INSERT INTO block_hosts(host) VALUES(?1)", settings.block)) {
    return false;
  }
  auto st = db.Prepare("INSERT INTO site_levels(host, level) VALUES(?1, ?2)");
  if (!st) return false;
  for (const auto& [host, level] : settings.levels) {
    st->Reset();
    st->Bind(1, host);
    st->Bind(2, LevelName(level));
    if (!st->Run()) return false;
  }
  return tx.Commit();
}

}  // namespace veyra::shields
