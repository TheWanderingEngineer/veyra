#include "app/features/newtab/newtab_feature.h"

#include <optional>
#include <string>
#include <vector>

#include "app/features/newtab/core/newtab_config.h"
#include "app/features/newtab/core/newtab_store.h"
#include "app/features/newtab/core/shortcut_url.h"
#include "app/features/newtab/core/wallpaper.h"
#include "include/base/cef_logging.h"

namespace veyra {
namespace {

using newtab::Config;
using newtab::ConfigPatch;
using newtab::ConfigValue;
using newtab::Shortcut;
using newtab::StoreError;

// Raw argument caps before any parsing (the core cleans and caps further).
constexpr size_t kMaxTitleArgBytes = 1024;
constexpr size_t kMaxUrlArgBytes = newtab::kMaxShortcutUrlBytes + 256;
constexpr size_t kMaxPatchKeys = 64;
constexpr size_t kMaxKeyBytes = 64;
constexpr size_t kMaxConfigStringBytes = 1024;

bool IsPageCommand(std::string_view cmd) {
  return cmd == "newtab.getConfig" || cmd == "newtab.setConfig" ||
         cmd == "newtab.listShortcuts" || cmd == "newtab.addShortcut" ||
         cmd == "newtab.updateShortcut" || cmd == "newtab.removeShortcut" ||
         cmd == "newtab.moveShortcut" || cmd == "newtab.getWallpaper" ||
         cmd == "newtab.setWallpaper" || cmd == "newtab.clearWallpaper";
}

CefRefPtr<CefDictionaryValue> ConfigToDict(const Config& config) {
  CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
  for (const auto& [key, value] : config) {
    CefRefPtr<CefDictionaryValue> target = out;
    std::string leaf = key;
    if (const size_t dot = key.find('.'); dot != std::string::npos) {
      const std::string group = key.substr(0, dot);
      leaf = key.substr(dot + 1);
      if (out->GetType(group) != VTYPE_DICTIONARY) {
        out->SetDictionary(group, CefDictionaryValue::Create());
      }
      // GetDictionary returns a reference into |out|: writes go through.
      target = out->GetDictionary(group);
    }
    if (const bool* b = std::get_if<bool>(&value)) {
      target->SetBool(leaf, *b);
    } else if (const int64_t* i = std::get_if<int64_t>(&value)) {
      target->SetInt(leaf, static_cast<int>(*i));
    } else {
      target->SetString(leaf, std::get<std::string>(value));
    }
  }
  return out;
}

// One JSON value -> ConfigValue (types only; ranges are checked in core).
std::optional<ConfigValue> ToConfigValue(CefRefPtr<CefValue> v,
                                         const std::string& key,
                                         std::string* error) {
  switch (v->GetType()) {
    case VTYPE_BOOL:
      return ConfigValue(v->GetBool());
    case VTYPE_INT:
      return ConfigValue(static_cast<int64_t>(v->GetInt()));
    case VTYPE_STRING: {
      std::string s = v->GetString().ToString();
      if (s.size() > kMaxConfigStringBytes) {
        *error = key + ": too long";
        return std::nullopt;
      }
      return ConfigValue(std::move(s));
    }
    default:
      *error = key + ": unsupported type";
      return std::nullopt;
  }
}

// {"style": "clock", "clock": {"rows": 2}} -> {"style": ..., "clock.rows": 2}.
bool FlattenPatch(CefRefPtr<CefDictionaryValue> args, ConfigPatch& patch,
                  std::string* error) {
  CefDictionaryValue::KeyList keys;
  args->GetKeys(keys);
  for (const CefString& k : keys) {
    const std::string key = k.ToString();
    if (key.empty() || key.size() > kMaxKeyBytes) {
      *error = "invalid key";
      return false;
    }
    CefRefPtr<CefValue> value = args->GetValue(k);
    if (value->GetType() == VTYPE_DICTIONARY) {
      CefRefPtr<CefDictionaryValue> group = value->GetDictionary();
      CefDictionaryValue::KeyList sub_keys;
      group->GetKeys(sub_keys);
      for (const CefString& sk : sub_keys) {
        const std::string sub = sk.ToString();
        if (sub.empty() || sub.size() > kMaxKeyBytes ||
            sub.find('.') != std::string::npos) {
          *error = "invalid key";
          return false;
        }
        const std::string full = key + "." + sub;
        auto v = ToConfigValue(group->GetValue(sk), full, error);
        if (!v) return false;
        patch[full] = std::move(*v);
        if (patch.size() > kMaxPatchKeys) {
          *error = "too many keys";
          return false;
        }
      }
      continue;
    }
    if (key.find('.') != std::string::npos) {
      *error = "invalid key";
      return false;
    }
    auto v = ToConfigValue(value, key, error);
    if (!v) return false;
    patch[key] = std::move(*v);
    if (patch.size() > kMaxPatchKeys) {
      *error = "too many keys";
      return false;
    }
  }
  return true;
}

CefRefPtr<CefDictionaryValue> ShortcutToDict(const Shortcut& s) {
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  d->SetInt("id", static_cast<int>(s.id));
  d->SetString("title", s.title);
  d->SetString("url", s.url);
  d->SetInt("position", s.position);
  return d;
}

CefRefPtr<CefDictionaryValue> ShortcutListToDict(const std::vector<Shortcut>& list) {
  CefRefPtr<CefListValue> items = CefListValue::Create();
  for (size_t i = 0; i < list.size(); ++i) {
    items->SetDictionary(i, ShortcutToDict(list[i]));
  }
  CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
  out->SetList("items", items);
  out->SetInt("max", static_cast<int>(newtab::kMaxShortcuts));
  return out;
}

void ReplyStoreError(BridgeCallback callback, StoreError error) {
  switch (error) {
    case StoreError::kInvalid:
      ReplyError(callback, 400, "invalid url");
      return;
    case StoreError::kNotFound:
      ReplyError(callback, 404, "unknown shortcut");
      return;
    case StoreError::kFull:
      ReplyError(callback, 409, "shortcut limit reached");
      return;
    case StoreError::kDuplicate:
      ReplyError(callback, 409, "already a shortcut");
      return;
    case StoreError::kStorage:
    case StoreError::kNone:
      ReplyError(callback, 500, "storage error");
      return;
  }
}

// Positive integer id, or 0.
int64_t IdArg(CefRefPtr<CefDictionaryValue> args) {
  if (args->GetType("id") != VTYPE_INT) return 0;
  const int id = args->GetInt("id");
  return id > 0 ? id : 0;
}

// Optional string argument: nullopt if absent; sets |bad| if present with
// the wrong type or longer than |max_bytes|.
std::optional<std::string> OptionalString(CefRefPtr<CefDictionaryValue> args,
                                          const char* key, size_t max_bytes,
                                          bool* bad) {
  const cef_value_type_t type = args->GetType(key);
  if (type == VTYPE_INVALID || type == VTYPE_NULL) return std::nullopt;
  if (type != VTYPE_STRING) {
    *bad = true;
    return std::nullopt;
  }
  std::string s = args->GetString(key).ToString();
  if (s.size() > max_bytes) {
    *bad = true;
    return std::nullopt;
  }
  return s;
}

}  // namespace

NewtabFeature::NewtabFeature() = default;
NewtabFeature::~NewtabFeature() = default;

void NewtabFeature::Start(FeatureHost& host) {
  host_ = &host;
  // No data folder: settings live in memory for this run instead of in a
  // stray "/newtab.db" at the drive root (REL-004).
  const std::string dir = host.DataDir();
  worker_ = std::make_unique<db::DbWorker>(
      dir.empty() ? std::string(":memory:") : dir + "/newtab.db", newtab::Migrations(),
      [](const std::string& error) { LOG(ERROR) << "newtab: " << error; });
}

void NewtabFeature::Shutdown() {
  if (worker_) worker_->Shutdown();  // Drains pending writes.
  worker_.reset();
  alive_.reset();
  host_ = nullptr;
}

bool NewtabFeature::AllowCommandFromPage(std::string_view page_host,
                                         std::string_view cmd) const {
  if (page_host == "newtab") return IsPageCommand(cmd);
  if (page_host == "settings") {
    return cmd == "newtab.getConfig" || cmd == "newtab.setConfig";
  }
  return false;
}

void NewtabFeature::HandleCommand(const BridgeRequest& request,
                                  BridgeCallback callback) {
  // REL-004: an unreadable database answers "unavailable", not defaults and
  // an empty shortcut list that look like a reset.
  if (!worker_ || worker_->failed()) {
    ReplyError(callback, 503, "not available");
    return;
  }
  const std::string& cmd = request.cmd;
  if (cmd == "newtab.getConfig") {
    GetConfig(callback);
  } else if (cmd == "newtab.setConfig") {
    SetConfig(request, callback);
  } else if (cmd == "newtab.listShortcuts") {
    ListShortcuts(callback);
  } else if (cmd == "newtab.addShortcut") {
    AddShortcut(request, callback);
  } else if (cmd == "newtab.updateShortcut") {
    UpdateShortcut(request, callback);
  } else if (cmd == "newtab.removeShortcut") {
    RemoveShortcut(request, callback);
  } else if (cmd == "newtab.moveShortcut") {
    MoveShortcut(request, callback);
  } else if (cmd == "newtab.getWallpaper") {
    GetWallpaper(callback);
  } else if (cmd == "newtab.setWallpaper") {
    SetWallpaper(request, callback);
  } else if (cmd == "newtab.clearWallpaper") {
    ClearWallpaper(request, callback);
  } else {
    ReplyError(callback, 404, "unknown command");
  }
}

void NewtabFeature::NotifyChanged(const char* what) {
  if (!host_) return;
  CefRefPtr<CefDictionaryValue> data = CefDictionaryValue::Create();
  data->SetString("what", what);
  host_->Broadcast("newtab.changed", data);
}

void NewtabFeature::GetConfig(BridgeCallback callback) {
  worker_->Post([callback](db::Database& db) {
    Config config = newtab::LoadConfig(db);
    PostToUi([callback, config = std::move(config)] {
      ReplyDictionary(callback, ConfigToDict(config));
    });
  });
}

void NewtabFeature::SetConfig(const BridgeRequest& request,
                              BridgeCallback callback) {
  ConfigPatch patch;
  std::string error;
  if (!FlattenPatch(request.args, patch, &error) ||
      !newtab::ValidatePatch(patch, &error)) {
    ReplyError(callback, 400, error);
    return;
  }
  std::weak_ptr<int> alive = alive_;
  worker_->Post([this, alive, callback, patch = std::move(patch)](db::Database& db) {
    const bool changed = !patch.empty();
    const bool ok = !changed || newtab::SaveConfig(db, patch);
    Config config = newtab::LoadConfig(db);
    PostToUi([this, alive, callback, ok, changed, config = std::move(config)] {
      if (!ok) {
        ReplyError(callback, 500, "storage error");
        return;
      }
      ReplyDictionary(callback, ConfigToDict(config));
      if (changed && !alive.expired()) NotifyChanged("config");
    });
  });
}

void NewtabFeature::ListShortcuts(BridgeCallback callback) {
  worker_->Post([callback](db::Database& db) {
    std::vector<Shortcut> list = newtab::ListShortcuts(db);
    PostToUi([callback, list = std::move(list)] {
      ReplyDictionary(callback, ShortcutListToDict(list));
    });
  });
}

void NewtabFeature::AddShortcut(const BridgeRequest& request,
                                BridgeCallback callback) {
  bool bad = false;
  std::optional<std::string> url =
      OptionalString(request.args, "url", kMaxUrlArgBytes, &bad);
  std::optional<std::string> title =
      OptionalString(request.args, "title", kMaxTitleArgBytes, &bad);
  std::optional<int64_t> index;
  const cef_value_type_t index_type = request.args->GetType("index");
  if (index_type == VTYPE_INT) {
    index = request.args->GetInt("index");
  } else if (index_type != VTYPE_INVALID && index_type != VTYPE_NULL) {
    bad = true;
  }
  if (bad || !url) {
    ReplyError(callback, 400, "expected {url: string, title?: string, index?: integer}");
    return;
  }
  std::weak_ptr<int> alive = alive_;
  worker_->Post([this, alive, callback, url = std::move(*url),
                 title = title.value_or(std::string()), index](db::Database& db) {
    newtab::ShortcutResult result = newtab::AddShortcut(db, title, url, index);
    PostToUi([this, alive, callback, result = std::move(result)] {
      if (result.error != StoreError::kNone) {
        ReplyStoreError(callback, result.error);
        return;
      }
      ReplyDictionary(callback, ShortcutToDict(result.shortcut));
      if (!alive.expired()) NotifyChanged("shortcuts");
    });
  });
}

void NewtabFeature::UpdateShortcut(const BridgeRequest& request,
                                   BridgeCallback callback) {
  bool bad = false;
  const int64_t id = IdArg(request.args);
  std::optional<std::string> url =
      OptionalString(request.args, "url", kMaxUrlArgBytes, &bad);
  std::optional<std::string> title =
      OptionalString(request.args, "title", kMaxTitleArgBytes, &bad);
  if (bad || id <= 0 || (!url && !title)) {
    ReplyError(callback, 400, "expected {id: integer, title?: string, url?: string}");
    return;
  }
  std::weak_ptr<int> alive = alive_;
  worker_->Post([this, alive, callback, id, url = std::move(url),
                 title = std::move(title)](db::Database& db) {
    std::optional<std::string_view> url_view;
    std::optional<std::string_view> title_view;
    if (url) url_view = *url;
    if (title) title_view = *title;
    newtab::ShortcutResult result =
        newtab::UpdateShortcut(db, id, title_view, url_view);
    PostToUi([this, alive, callback, result = std::move(result)] {
      if (result.error != StoreError::kNone) {
        ReplyStoreError(callback, result.error);
        return;
      }
      ReplyDictionary(callback, ShortcutToDict(result.shortcut));
      if (!alive.expired()) NotifyChanged("shortcuts");
    });
  });
}

void NewtabFeature::RemoveShortcut(const BridgeRequest& request,
                                   BridgeCallback callback) {
  const int64_t id = IdArg(request.args);
  if (id <= 0) {
    ReplyError(callback, 400, "expected {id: integer}");
    return;
  }
  std::weak_ptr<int> alive = alive_;
  worker_->Post([this, alive, callback, id](db::Database& db) {
    const StoreError error = newtab::RemoveShortcut(db, id);
    PostToUi([this, alive, callback, error] {
      if (error != StoreError::kNone) {
        ReplyStoreError(callback, error);
        return;
      }
      ReplyOk(callback);
      if (!alive.expired()) NotifyChanged("shortcuts");
    });
  });
}

void NewtabFeature::MoveShortcut(const BridgeRequest& request,
                                 BridgeCallback callback) {
  const int64_t id = IdArg(request.args);
  if (id <= 0 || request.args->GetType("index") != VTYPE_INT) {
    ReplyError(callback, 400, "expected {id: integer, index: integer}");
    return;
  }
  const int64_t index = request.args->GetInt("index");
  std::weak_ptr<int> alive = alive_;
  worker_->Post([this, alive, callback, id, index](db::Database& db) {
    const StoreError error = newtab::MoveShortcut(db, id, index);
    std::vector<Shortcut> list;
    if (error == StoreError::kNone) list = newtab::ListShortcuts(db);
    PostToUi([this, alive, callback, error, list = std::move(list)] {
      if (error != StoreError::kNone) {
        ReplyStoreError(callback, error);
        return;
      }
      ReplyDictionary(callback, ShortcutListToDict(list));
      if (!alive.expired()) NotifyChanged("shortcuts");
    });
  });
}

void NewtabFeature::GetWallpaper(BridgeCallback callback) {
  worker_->Post([callback](db::Database& db) {
    std::optional<newtab::Wallpaper> w = newtab::LoadWallpaper(db);
    PostToUi([callback, w = std::move(w)] {
      CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
      if (w) {
        out->SetString("image", "data:" + w->mime + ";base64," + w->base64);
        out->SetInt("bytes", static_cast<int>(w->base64.size() / 4 * 3));
      } else {
        out->SetNull("image");
        out->SetInt("bytes", 0);
      }
      ReplyDictionary(callback, out);
    });
  });
}

// {token, part, parts, mime?, data}: one chunk of the base64 image. The last
// chunk stores it (all chunks are validated, the image by its signature).
void NewtabFeature::SetWallpaper(const BridgeRequest& request,
                                 BridgeCallback callback) {
  // INC-001: a private window never writes to the profile.
  if (request.is_private) {
    ReplyError(callback, 403, "not available in private windows");
    return;
  }
  const auto& args = request.args;
  if (args->GetType("token") != VTYPE_STRING || args->GetType("part") != VTYPE_INT ||
      args->GetType("parts") != VTYPE_INT || args->GetType("data") != VTYPE_STRING) {
    ReplyError(callback, 400,
               "expected {token: string, part: integer, parts: integer, data: string}");
    return;
  }
  const std::string token = args->GetString("token").ToString();
  const std::string data = args->GetString("data").ToString();
  std::string error;
  const auto status = upload_.Add(token, args->GetInt("part"), args->GetInt("parts"),
                                  data, &error);
  if (status == newtab::WallpaperUpload::Status::kInvalid) {
    ReplyError(callback, 400, error);
    return;
  }
  if (status == newtab::WallpaperUpload::Status::kPartial) {
    CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
    out->SetBool("ok", true);
    out->SetBool("complete", false);
    ReplyDictionary(callback, out);
    return;
  }
  const std::string mime = upload_.mime();
  const size_t bytes = upload_.bytes();
  std::weak_ptr<int> alive = alive_;
  worker_->Post([this, alive, callback, mime, bytes,
                 base64 = upload_.TakeData()](db::Database& db) {
    const bool ok = newtab::SaveWallpaper(db, mime, base64);
    PostToUi([this, alive, callback, ok, bytes] {
      if (!ok) {
        ReplyError(callback, 500, "storage error");
        return;
      }
      CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
      out->SetBool("ok", true);
      out->SetBool("complete", true);
      out->SetInt("bytes", static_cast<int>(bytes));
      ReplyDictionary(callback, out);
      if (!alive.expired()) NotifyChanged("wallpaper");
    });
  });
}

void NewtabFeature::ClearWallpaper(const BridgeRequest& request,
                                   BridgeCallback callback) {
  if (request.is_private) {
    ReplyError(callback, 403, "not available in private windows");
    return;
  }
  upload_.Reset();
  std::weak_ptr<int> alive = alive_;
  worker_->Post([this, alive, callback](db::Database& db) {
    const bool ok = newtab::ClearWallpaper(db);
    PostToUi([this, alive, callback, ok] {
      if (!ok) {
        ReplyError(callback, 500, "storage error");
        return;
      }
      ReplyOk(callback);
      if (!alive.expired()) NotifyChanged("wallpaper");
    });
  });
}

VEYRA_REGISTER_FEATURE(NewtabFeature);

}  // namespace veyra
