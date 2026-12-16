// Small typed key/value store for user settings (UI-020): theme, search
// engine, download folder, ... Values live in memory (reads are free and
// synchronous) and every change is written to <profile>/Veyra/prefs.db on a
// background thread. One instance per loaded profile (app/core/profile_hub.h):
// features reach theirs through FeatureHost::Prefs().
//
// Ownership: the feature that *uses* a setting registers it (with its default)
// in Feature::Start(); the settings feature only edits registered keys. Keys
// are "<area>.<name>" in lower camelCase, e.g. "downloads.askWhere".
//
// Threading: UI thread only (no locking). No CEF dependency (unit tested).

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace veyra::db {
class DbWorker;
}

namespace veyra::prefs {

using Value = std::variant<bool, int64_t, std::string>;

class Prefs {
 public:
  Prefs();
  ~Prefs();
  Prefs(const Prefs&) = delete;
  Prefs& operator=(const Prefs&) = delete;

  // Reads every stored value from |db_path| (blocking; the file is tiny) and
  // keeps the database open for writes. ":memory:" for tests. Values stored
  // for keys nobody registered are kept (a feature may register them later).
  void Load(const std::string& db_path);
  // True if the last Load created the database (a brand-new profile: ONB-001 shows the welcome page only then;
  // ":memory:" counts as new). False before Load.
  bool WasNew() const { return was_new_; }
  // Finishes pending writes and closes the database. Idempotent.
  void Shutdown();

  // Declares |key| with its default (which also fixes its type). A stored
  // value of the same type wins over the default; one of another type is
  // dropped. Registering a key again with the same type is a no-op.
  void Register(const std::string& key, Value default_value);
  bool IsRegistered(std::string_view key) const;

  // Current value; the type's zero value for an unknown key or wrong type.
  bool GetBool(std::string_view key) const;
  int64_t GetInt(std::string_view key) const;
  std::string GetString(std::string_view key) const;
  // Current value of a registered key (nullptr if unknown).
  const Value* Find(std::string_view key) const;
  const Value* Default(std::string_view key) const;

  // Changes a registered key. False (and nothing happens) if the key is
  // unknown or |value| has another type. Setting the current value is a
  // successful no-op without notifications. Observers run synchronously.
  bool Set(std::string_view key, Value value);
  // Back to the registered default (stored row removed).
  bool Reset(std::string_view key);

  // Called with the key after every effective change. Returns an id for
  // RemoveObserver.
  using Observer = std::function<void(const std::string& key)>;
  int AddObserver(Observer observer);
  void RemoveObserver(int id);

  // Every registered key with its current value, sorted by key.
  std::vector<std::pair<std::string, Value>> All() const;

 private:
  struct Entry {
    Value value;
    Value default_value;
  };
  void Persist(const std::string& key, const Value* value);  // null = delete
  void Notify(const std::string& key);

  std::map<std::string, Entry, std::less<>> entries_;
  // Loaded rows not registered yet: key -> (type index, text).
  std::map<std::string, std::pair<int, std::string>, std::less<>> stored_;
  std::map<int, Observer> observers_;
  int next_observer_id_ = 1;
  bool was_new_ = false;
  std::unique_ptr<db::DbWorker> worker_;
};

}  // namespace veyra::prefs
