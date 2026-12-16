#include "app/services/commands/shortcut_table.h"

#include <map>
#include <utility>

#include "app/services/commands/command_registry.h"

namespace veyra::commands {
namespace {

struct Table {
  Platform platform = CurrentPlatform();
  std::map<std::string, std::vector<Chord>, std::less<>> keys;
  std::map<int, std::function<void()>> observers;
  int next_observer = 1;
  bool recording = false;
};

Table& TheTable() {
  static Table* table = new Table();  // Never destroyed (used until exit).
  return *table;
}

}  // namespace

std::string ShortcutFor(std::string_view id) {
  const Table& t = TheTable();
  const auto it = t.keys.find(id);
  return it == t.keys.end() || it->second.empty() ? std::string() : FormatChord(it->second.front(), t.platform);
}

std::vector<Chord> ShortcutsFor(std::string_view id) {
  const Table& t = TheTable();
  const auto it = t.keys.find(id);
  return it == t.keys.end() ? std::vector<Chord>() : it->second;
}

int AddShortcutsObserver(std::function<void()> observer) {
  Table& t = TheTable();
  const int id = t.next_observer++;
  t.observers.emplace(id, std::move(observer));
  return id;
}

void RemoveShortcutsObserver(int id) { TheTable().observers.erase(id); }

bool IsPublishedCommand(std::string_view id) {
  const Table& t = TheTable();
  return t.keys.find(id) != t.keys.end();
}

bool ShortcutRecordingActive() { return TheTable().recording; }

void SetShortcutRecordingActive(bool active) { TheTable().recording = active; }

void PublishShortcuts(const Registry& registry) {
  std::map<std::string, std::vector<Chord>, std::less<>> keys;
  for (const Command& c : registry.commands()) keys.emplace(c.spec.id, c.chords);  // Also the ones without keys.
  Table& t = TheTable();
  if (keys == t.keys && registry.platform() == t.platform) return;
  t.keys = std::move(keys);
  t.platform = registry.platform();
  // A copy: an observer may add or remove observers.
  std::vector<std::function<void()>> run;
  for (const auto& [id, fn] : t.observers) run.push_back(fn);
  for (const auto& fn : run) fn();
}

void ResetShortcutTableForTest() {
  Table& t = TheTable();
  t.keys.clear();
  t.observers.clear();
  t.platform = CurrentPlatform();
  t.recording = false;
}

}  // namespace veyra::commands
