#include "app/core/extension_registry.h"

#include <algorithm>
#include <cctype>
#include <climits>
#include <cstdlib>
#include <fstream>
#include <iterator>

#include "include/cef_parser.h"
#include "include/cef_values.h"

namespace veyra {
namespace {

// Chromium's ManifestLocation values that are part of the browser itself.
constexpr int kLocationComponent = 5;
constexpr int kLocationExternalComponent = 10;

constexpr size_t kMaxJsonBytes = 8 * 1024 * 1024;
constexpr size_t kMaxIconBytes = 128 * 1024;

bool ReadFile(const std::string& path, size_t max_bytes, std::string& out) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  return out.size() <= max_bytes;
}

CefRefPtr<CefDictionaryValue> ReadJsonDict(const std::string& path) {
  std::string text;
  if (!ReadFile(path, kMaxJsonBytes, text)) return nullptr;
  // Strip a UTF-8 BOM (some extensions ship one).
  if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
      static_cast<unsigned char>(text[1]) == 0xBB &&
      static_cast<unsigned char>(text[2]) == 0xBF) {
    text.erase(0, 3);
  }
  CefRefPtr<CefValue> value = CefParseJSON(text, JSON_PARSER_ALLOW_TRAILING_COMMAS);
  if (!value || value->GetType() != VTYPE_DICTIONARY) return nullptr;
  return value->GetDictionary();
}

CefRefPtr<CefDictionaryValue> GetDict(CefRefPtr<CefDictionaryValue> d,
                                      const char* key) {
  return d && d->GetType(key) == VTYPE_DICTIONARY ? d->GetDictionary(key)
                                                  : nullptr;
}

std::string GetString(CefRefPtr<CefDictionaryValue> d, const char* key) {
  return d && d->GetType(key) == VTYPE_STRING ? d->GetString(key).ToString()
                                              : std::string();
}

std::string ToLower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

bool IsAbsolutePath(const std::string& p) {
  return (p.size() > 2 && p[1] == ':') || (!p.empty() && (p[0] == '/' || p[0] == '\\'));
}

// Only plain relative paths inside the extension folder (no traversal).
bool IsSafeRelative(const std::string& p) {
  return !p.empty() && p.find("..") == std::string::npos && !IsAbsolutePath(p) &&
         p.find(':') == std::string::npos;
}

std::string StripLeadingSlash(std::string p) {
  while (!p.empty() && (p.front() == '/' || p.front() == '\\')) p.erase(0, 1);
  return p;
}

// Resolves "__MSG_key__" via _locales/<default_locale>/messages.json.
std::string Localize(const std::string& raw, const std::string& ext_dir,
                     CefRefPtr<CefDictionaryValue> manifest) {
  if (raw.rfind("__MSG_", 0) != 0 || raw.size() < 9) return raw;
  const std::string key = ToLower(raw.substr(6, raw.size() - 8));
  std::string locale = GetString(manifest, "default_locale");
  if (locale.empty()) locale = "en";
  for (const std::string& loc : {locale, std::string("en")}) {
    CefRefPtr<CefDictionaryValue> messages =
        ReadJsonDict(ext_dir + "/_locales/" + loc + "/messages.json");
    if (!messages) continue;
    CefDictionaryValue::KeyList keys;
    messages->GetKeys(keys);
    for (const auto& k : keys) {
      if (ToLower(k.ToString()) == key) {
        const std::string msg = GetString(GetDict(messages, k.ToString().c_str()), "message");
        if (!msg.empty()) return msg;
      }
    }
  }
  return raw;
}

// Picks the icon path closest to 32 px (prefer >= 32, else the largest).
std::string PickIconPath(CefRefPtr<CefDictionaryValue> manifest) {
  CefRefPtr<CefDictionaryValue> action = GetDict(manifest, "action");
  if (!action) action = GetDict(manifest, "browser_action");
  const std::string single = GetString(action, "default_icon");
  if (!single.empty()) return single;
  CefRefPtr<CefDictionaryValue> icons = GetDict(action, "default_icon");
  if (!icons) icons = GetDict(manifest, "icons");
  if (!icons) return {};
  CefDictionaryValue::KeyList keys;
  icons->GetKeys(keys);
  std::string best;
  int best_size = 0;
  for (const auto& k : keys) {
    const int size = std::atoi(k.ToString().c_str());
    const std::string path = GetString(icons, k.ToString().c_str());
    if (size <= 0 || path.empty()) continue;
    const bool better =
        best.empty() ||
        (best_size < 32 && size > best_size) ||
        (size >= 32 && size < best_size);
    if (better) {
      best = path;
      best_size = size;
    }
  }
  return best;
}

std::string IconDataUrl(const std::string& ext_dir, const std::string& rel) {
  const std::string path = StripLeadingSlash(rel);
  if (!IsSafeRelative(path)) return {};
  const std::string lower = ToLower(path);
  std::string mime;
  if (lower.size() > 4 && lower.compare(lower.size() - 4, 4, ".png") == 0) {
    mime = "image/png";
  } else if (lower.size() > 4 && (lower.compare(lower.size() - 4, 4, ".jpg") == 0 ||
                                  lower.compare(lower.size() - 5, 5, ".jpeg") == 0)) {
    mime = "image/jpeg";
  } else {
    return {};  // SVG and others are not inlined (CSP + safety).
  }
  std::string bytes;
  if (!ReadFile(ext_dir + "/" + path, kMaxIconBytes, bytes) || bytes.empty()) {
    return {};
  }
  return "data:" + mime + ";base64," +
         CefBase64Encode(bytes.data(), bytes.size()).ToString();
}

bool IsExtensionId(const std::string& id) {
  return id.size() == 32 && std::all_of(id.begin(), id.end(), [](char c) {
           return c >= 'a' && c <= 'p';
         });
}

}  // namespace

std::vector<ExtensionInfo> ScanInstalledExtensions(const std::string& profile_dir) {
  std::vector<ExtensionInfo> result;
  CefRefPtr<CefDictionaryValue> prefs = ReadJsonDict(profile_dir + "/Secure Preferences");
  CefRefPtr<CefDictionaryValue> settings = GetDict(GetDict(prefs, "extensions"), "settings");
  if (!settings) return result;

  CefDictionaryValue::KeyList ids;
  settings->GetKeys(ids);
  for (const auto& key : ids) {
    const std::string id = key.ToString();
    if (!IsExtensionId(id)) continue;
    CefRefPtr<CefDictionaryValue> entry = GetDict(settings, id.c_str());
    if (!entry) continue;
    const int location =
        entry->GetType("location") == VTYPE_INT ? entry->GetInt("location") : 0;
    if (location == kLocationComponent || location == kLocationExternalComponent) {
      continue;
    }
    const std::string rel_path = GetString(entry, "path");
    if (rel_path.empty()) continue;
    const std::string ext_dir = IsAbsolutePath(rel_path)
                                    ? rel_path
                                    : profile_dir + "/Extensions/" + rel_path;

    CefRefPtr<CefDictionaryValue> manifest = GetDict(entry, "manifest");
    if (!manifest) manifest = ReadJsonDict(ext_dir + "/manifest.json");
    if (!manifest) continue;
    // Themes and apps have no action; skip anything without a name.
    if (manifest->HasKey("theme")) continue;

    ExtensionInfo info;
    info.id = id;
    info.name = Localize(GetString(manifest, "name"), ext_dir, manifest);
    if (info.name.empty()) info.name = id;

    CefRefPtr<CefDictionaryValue> action = GetDict(manifest, "action");
    if (!action) action = GetDict(manifest, "browser_action");
    const std::string popup = StripLeadingSlash(GetString(action, "default_popup"));
    if (IsSafeRelative(popup)) {
      info.popup_url = "chrome-extension://" + id + "/" + popup;
    }
    info.icon_data_url = IconDataUrl(ext_dir, PickIconPath(manifest));
    std::string options = StripLeadingSlash(GetString(GetDict(manifest, "options_ui"), "page"));
    if (options.empty()) options = StripLeadingSlash(GetString(manifest, "options_page"));
    if (IsSafeRelative(options)) info.options_url = "chrome-extension://" + id + "/" + options;

    if (entry->GetType("disable_reasons") == VTYPE_LIST) {
      info.enabled = entry->GetList("disable_reasons")->GetSize() == 0;
    } else if (entry->GetType("disable_reasons") == VTYPE_INT) {
      info.enabled = entry->GetInt("disable_reasons") == 0;
    }
    if (entry->GetType("state") == VTYPE_INT && entry->GetInt("state") == 0) {
      info.enabled = false;
    }
    result.push_back(std::move(info));
  }
  std::sort(result.begin(), result.end(),
            [](const ExtensionInfo& a, const ExtensionInfo& b) {
              return ToLower(a.name) < ToLower(b.name);
            });
  return result;
}

}  // namespace veyra
