#include "app/features/translate/core/translate_config.h"

#include <algorithm>
#include <cstdlib>
#include <set>

#include "app/features/translate/core/languages.h"
#include "app/services/update/json.h"

namespace veyra::translate {
namespace {

using Json = update::json::Value;
using T = Json::Type;

template <size_t N>
bool OneOf(std::string_view v, const std::string_view (&list)[N]) {
  return std::find(std::begin(list), std::end(list), v) != std::end(list);
}

std::string Lower(std::string_view s) {
  std::string out(s);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
  }
  return out;
}

std::string QuoteList(const std::vector<std::string>& list) {
  std::string out = "[";
  for (size_t i = 0; i < list.size(); ++i) {
    if (i) out += ",";
    out += update::json::Quote(list[i]);
  }
  return out + "]";
}

// A known language code ("" if not).
std::string Lang(std::string_view v) {
  const Language* l = FindLanguage(v);
  return l ? std::string(l->code) : std::string();
}

// Applies one section of a patch (or of the stored document, |strict| false: invalid values are skipped).
std::optional<std::string> ApplyObject(Config& c, const Json& doc, bool strict) {
  auto bad = [&](const char* what) -> std::optional<std::string> {
    if (strict) return std::string(what);
    return std::nullopt;
  };
  if (const Json* s = doc.Find("selection")) {
    if (!s->is_object()) return bad("selection must be an object");
    if (const Json* v = s->Find("mode")) {
      if (!v->is_string() || !OneOf(v->string, kSelectionModes)) {
        if (auto e = bad("invalid selection mode")) return e;
      } else {
        c.sel_mode = v->string;
      }
    }
    if (const Json* v = s->Find("delayMs")) {
      if (v->type != T::kNumber || !v->integer || *v->integer < 0 || *v->integer > 1500) {
        if (auto e = bad("delay must be 0..1500 ms")) return e;
      } else {
        c.sel_delay_ms = static_cast<int>(*v->integer);
      }
    }
    if (const Json* v = s->Find("modifier")) {
      if (!v->is_string() || !OneOf(v->string, kModifiers)) {
        if (auto e = bad("invalid modifier key")) return e;
      } else {
        c.sel_modifier = v->string;
      }
    }
    for (const char* key : {"from", "to"}) {
      if (const Json* v = s->Find(key)) {
        const std::string lang = v->is_string() ? Lang(v->string) : std::string();
        if (lang.empty()) {
          if (auto e = bad("unknown language")) return e;
        } else {
          (std::string_view(key) == "from" ? c.sel_from : c.sel_to) = lang;
        }
      }
    }
    for (const char* key : {"both", "speak"}) {
      if (const Json* v = s->Find(key)) {
        if (!v->is_bool()) {
          if (auto e = bad("expected true or false")) return e;
        } else {
          (std::string_view(key) == "both" ? c.sel_both : c.sel_speak) = v->boolean;
        }
      }
    }
  }
  if (const Json* p = doc.Find("page")) {
    if (!p->is_object()) return bad("page must be an object");
    if (const Json* v = p->Find("target")) {
      const std::string lang = v->is_string() ? Lang(v->string) : std::string();
      if (lang.empty()) {
        if (auto e = bad("unknown language")) return e;
      } else {
        c.page_target = lang;
      }
    }
    if (const Json* v = p->Find("offer")) {
      if (!v->is_bool()) {
        if (auto e = bad("expected true or false")) return e;
      } else {
        c.page_offer = v->boolean;
      }
    }
    for (const char* key : {"always", "never", "neverSites"}) {
      const Json* v = p->Find(key);
      if (!v) continue;
      if (v->type != T::kArray || v->array.size() > kMaxListEntries) {
        if (auto e = bad("expected a list")) return e;
        continue;
      }
      std::vector<std::string> list;
      std::set<std::string> seen;
      bool invalid = false;
      for (const Json& item : v->array) {
        const std::string norm = !item.is_string() ? std::string()
                                 : std::string_view(key) == "neverSites" ? NormalizeSite(item.string)
                                                                         : Lang(item.string);
        if (norm.empty()) {
          invalid = true;
          continue;
        }
        if (seen.insert(norm).second) list.push_back(norm);
      }
      if (invalid) {
        if (auto e = bad(std::string_view(key) == "neverSites" ? "invalid site" : "unknown language")) return e;
      }
      std::string_view k = key;
      (k == "always" ? c.always : k == "never" ? c.never : c.never_sites) = std::move(list);
    }
    // A language is in at most one of the lists: "always" wins over "never" set earlier, and the reverse.
    if (p->Find("always")) {
      for (const std::string& l : c.always) c.never.erase(std::remove(c.never.begin(), c.never.end(), l), c.never.end());
    } else if (p->Find("never")) {
      for (const std::string& l : c.never) c.always.erase(std::remove(c.always.begin(), c.always.end(), l), c.always.end());
    }
  }
  if (const Json* e = doc.Find("engines")) {
    if (!e->is_object()) return bad("engines must be an object");
    if (const Json* v = e->Find("order")) {
      std::vector<std::string> order;
      bool ok = v->type == T::kArray && !v->array.empty() && v->array.size() <= 2;
      for (const Json& item : ok ? v->array : std::vector<Json>{}) {
        if (!item.is_string() || !OneOf(item.string, kEngines) ||
            std::find(order.begin(), order.end(), item.string) != order.end()) {
          ok = false;
          break;
        }
        order.push_back(item.string);
      }
      if (!ok) {
        if (auto err = bad("invalid engine order")) return err;
      } else {
        // Local stays available as the last fallback.
        if (std::find(order.begin(), order.end(), "local") == order.end()) order.push_back("local");
        c.order = order;
      }
    }
    if (const Json* ai = e->Find("ai")) {
      if (!ai->is_object()) return bad("ai must be an object");
      if (const Json* v = ai->Find("enabled")) {
        if (!v->is_bool()) {
          if (auto err = bad("expected true or false")) return err;
        } else {
          c.ai_enabled = v->boolean;
        }
      }
      if (const Json* v = ai->Find("provider")) {
        if (!v->is_string() || !OneOf(v->string, kProviders)) {
          if (auto err = bad("unknown provider")) return err;
        } else {
          c.ai_provider = v->string;
        }
      }
      if (const Json* v = ai->Find("anthropicModel")) {
        if (!v->is_string() || !IsValidModelId(v->string) || v->string.rfind("claude-", 0) != 0) {
          if (auto err = bad("invalid Claude model")) return err;
        } else {
          c.anthropic_model = v->string;
        }
      }
      if (const Json* v = ai->Find("openaiBase")) {
        std::optional<std::string> norm;
        if (v->is_string() && v->string.empty()) norm = std::string();
        else if (v->is_string()) norm = NormalizeAiBaseUrl(v->string);
        if (!norm) {
          if (auto err = bad("the address must be https://, or http:// to this computer or your own network")) return err;
        } else {
          c.openai_base = *norm;
        }
      }
      if (const Json* v = ai->Find("openaiModel")) {
        if (!v->is_string() || (!v->string.empty() && !IsValidModelId(v->string))) {
          if (auto err = bad("invalid model name")) return err;
        } else {
          c.openai_model = v->string;
        }
      }
    }
  }
  return std::nullopt;
}

bool IsHostChar(char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.'; }

// Host part of an http(s) URL (lower case, no port, IPv6 brackets kept); "" if none.
std::string UrlHost(std::string_view url, std::string* scheme) {
  const size_t colon = url.find("://");
  if (colon == std::string_view::npos) return {};
  *scheme = Lower(url.substr(0, colon));
  std::string_view rest = url.substr(colon + 3);
  const size_t end = rest.find_first_of("/?#");
  std::string_view authority = rest.substr(0, end);
  if (authority.find('@') != std::string_view::npos) return {};
  std::string host;
  if (!authority.empty() && authority.front() == '[') {
    const size_t close = authority.find(']');
    if (close == std::string_view::npos) return {};
    host = Lower(authority.substr(0, close + 1));
  } else {
    host = Lower(authority.substr(0, authority.find(':')));
  }
  return host;
}

bool IsPrivateOrLoopbackHost(std::string_view host, bool loopback_only) {
  if (host == "localhost" || host == "[::1]") return true;
  if (host.size() > 10 && host.substr(host.size() - 10) == ".localhost") return true;
  int parts[4] = {};
  int n = 0;
  size_t start = 0;
  while (true) {
    size_t dot = host.find('.', start);
    const std::string_view p = host.substr(start, dot == std::string_view::npos ? std::string_view::npos : dot - start);
    if (n == 4 || p.empty() || p.size() > 3 ||
        !std::all_of(p.begin(), p.end(), [](char c) { return c >= '0' && c <= '9'; })) {
      return false;
    }
    parts[n++] = std::atoi(std::string(p).c_str());
    if (dot == std::string_view::npos) break;
    start = dot + 1;
  }
  if (n != 4) return false;
  if (parts[0] == 127) return true;
  if (loopback_only) return false;
  return parts[0] == 10 || (parts[0] == 192 && parts[1] == 168) || (parts[0] == 172 && parts[1] >= 16 && parts[1] <= 31) ||
         (parts[0] == 100 && parts[1] >= 64 && parts[1] <= 127);
}

}  // namespace

Config ParseConfig(std::string_view json) {
  Config c;
  if (json.empty()) return c;
  std::optional<Json> doc = update::json::Parse(json);
  if (!doc || !doc->is_object()) return c;
  ApplyObject(c, *doc, /*strict=*/false);
  return c;
}

std::string ConfigToJson(const Config& c) {
  using update::json::Quote;
  std::string out = "{\"selection\":{";
  out += "\"mode\":" + Quote(c.sel_mode);
  out += ",\"delayMs\":" + std::to_string(c.sel_delay_ms);
  out += ",\"modifier\":" + Quote(c.sel_modifier);
  out += ",\"from\":" + Quote(c.sel_from);
  out += ",\"to\":" + Quote(c.sel_to);
  out += std::string(",\"both\":") + (c.sel_both ? "true" : "false");
  out += std::string(",\"speak\":") + (c.sel_speak ? "true" : "false");
  out += "},\"page\":{";
  out += "\"target\":" + Quote(c.page_target);
  out += std::string(",\"offer\":") + (c.page_offer ? "true" : "false");
  out += ",\"always\":" + QuoteList(c.always);
  out += ",\"never\":" + QuoteList(c.never);
  out += ",\"neverSites\":" + QuoteList(c.never_sites);
  out += "},\"engines\":{";
  out += "\"order\":" + QuoteList(c.order);
  out += ",\"ai\":{";
  out += std::string("\"enabled\":") + (c.ai_enabled ? "true" : "false");
  out += ",\"provider\":" + Quote(c.ai_provider);
  out += ",\"anthropicModel\":" + Quote(c.anthropic_model);
  out += ",\"openaiBase\":" + Quote(c.openai_base);
  out += ",\"openaiModel\":" + Quote(c.openai_model);
  out += "}}}";
  return out;
}

std::optional<std::string> ApplyConfigPatch(Config& config, std::string_view patch_json) {
  std::optional<Json> doc = update::json::Parse(patch_json);
  if (!doc || !doc->is_object()) return std::string("invalid settings");
  Config next = config;
  if (auto error = ApplyObject(next, *doc, /*strict=*/true)) return error;
  config = std::move(next);
  return std::nullopt;
}

std::string NormalizeSite(std::string_view input) {
  std::string s = Lower(input);
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.erase(0, 1);
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '/')) s.pop_back();
  if (const size_t scheme = s.find("://"); scheme != std::string::npos) s.erase(0, scheme + 3);
  s = s.substr(0, s.find_first_of("/?#"));
  if (s.find('@') != std::string::npos) return {};
  if (const size_t colon = s.find(':'); colon != std::string::npos) s.erase(colon);
  if (s.rfind("*.", 0) == 0) s.erase(0, 2);
  if (s.rfind("www.", 0) == 0) s.erase(0, 4);
  if (s.empty() || s.size() > 253 || s.front() == '.' || s.back() == '.' || s.find("..") != std::string::npos) return {};
  if (!std::all_of(s.begin(), s.end(), IsHostChar)) return {};
  return s;
}

bool SiteMatches(std::string_view host, std::string_view site) {
  if (site.empty() || host.empty()) return false;
  if (host == site) return true;
  return host.size() > site.size() && host.substr(host.size() - site.size()) == site &&
         host[host.size() - site.size() - 1] == '.';
}

bool IsNeverSite(const Config& config, std::string_view host) {
  const std::string h = Lower(host);
  for (const std::string& s : config.never_sites) {
    if (SiteMatches(h, s)) return true;
  }
  return false;
}

std::optional<std::string> NormalizeAiBaseUrl(std::string_view url) {
  std::string s(url);
  while (!s.empty() && (s.back() == ' ' || s.back() == '/')) s.pop_back();
  while (!s.empty() && s.front() == ' ') s.erase(0, 1);
  if (s.empty() || s.size() > 300) return std::nullopt;
  if (s.find_first_of("?# \t\r\n\"'<>\\") != std::string::npos) return std::nullopt;
  std::string scheme;
  const std::string host = UrlHost(s, &scheme);
  if (host.empty()) return std::nullopt;
  if (scheme == "https") return s;
  if (scheme == "http" && IsPrivateOrLoopbackHost(host, /*loopback_only=*/false)) return s;
  return std::nullopt;
}

bool IsLoopbackUrl(std::string_view url) {
  std::string scheme;
  const std::string host = UrlHost(url, &scheme);
  return !host.empty() && (scheme == "http" || scheme == "https") && IsPrivateOrLoopbackHost(host, true);
}

bool IsValidModelId(std::string_view id) {
  return !id.empty() && id.size() <= 100 && std::all_of(id.begin(), id.end(), [](char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.' ||
           c == '_' || c == ':' || c == '/';
  });
}

std::vector<std::string> EnginesFor(const Config& config, bool is_private, bool ai_configured) {
  std::vector<std::string> out;
  for (const std::string& e : config.order) {
    if (e == "ai" && (!config.ai_enabled || !ai_configured || is_private)) continue;
    if (std::find(out.begin(), out.end(), e) == out.end()) out.push_back(e);
  }
  if (std::find(out.begin(), out.end(), "local") == out.end()) out.push_back("local");
  return out;
}

}  // namespace veyra::translate
