#include "app/services/commands/command_registry.h"

#include <algorithm>
#include <utility>

#include "app/services/commands/custom_shortcuts.h"

namespace veyra::commands {

// static
bool Registry::IsValidId(std::string_view id) {
  if (id.empty() || id.size() > 64) return false;
  if (!(id.front() >= 'a' && id.front() <= 'z')) return false;
  if (id.back() == '.') return false;
  return std::all_of(id.begin(), id.end(), [](char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '.';
  });
}

// static
const std::vector<std::string>& Registry::KeysFor(const CommandSpec& spec,
                                                  Platform platform) {
  const std::vector<std::string>& specific =
      platform == Platform::kMac ? spec.mac_keys : spec.win_keys;
  return specific.empty() ? spec.keys : specific;
}

AddResult Registry::Add(CommandSpec spec, std::string owner) {
  if (!IsValidId(spec.id)) return AddResult::kInvalidId;
  if (Find(spec.id)) return AddResult::kDuplicateId;
  AddResult result = AddResult::kOk;
  Command command;
  for (const std::string& text : KeysFor(spec, platform_)) {
    const std::optional<Chord> chord = ParseChord(text, platform_);
    if (!chord) {
      bad_shortcuts_.push_back(spec.id + ": " + text);
      if (result == AddResult::kOk) result = AddResult::kBadShortcut;
      continue;
    }
    if (const Command* taken = Match(*chord)) {
      conflicts_.push_back({*chord, taken->spec.id, spec.id});
      result = AddResult::kConflict;
      continue;
    }
    // The same chord twice in one spec is harmless: keep one.
    if (std::find(command.chords.begin(), command.chords.end(), *chord) ==
        command.chords.end()) {
      command.chords.push_back(*chord);
    }
  }
  command.default_chords = command.chords;
  command.spec = std::move(spec);
  command.owner = std::move(owner);
  commands_.push_back(std::move(command));
  return result;
}

void Registry::ApplyCustom(const CustomShortcuts& custom) {
  if (custom.empty()) return;
  // 1. Custom commands get exactly their keys.
  std::vector<std::pair<Chord, const std::string*>> taken;  // Chord -> the custom command's id.
  const auto holder = [&taken](const Chord& chord) -> const std::string* {
    for (const auto& [c, id] : taken) {
      if (c == chord) return id;
    }
    return nullptr;
  };
  for (Command& c : commands_) {
    const std::vector<Chord>* keys = custom.Find(c.spec.id);
    if (!keys) continue;
    c.custom = true;
    c.chords.clear();
    for (const Chord& chord : *keys) {
      if (const std::string* first = holder(chord)) {
        conflicts_.push_back({chord, *first, c.spec.id});
        continue;
      }
      c.chords.push_back(chord);
      taken.emplace_back(chord, &c.spec.id);
    }
  }
  // 2. Defaults of the other commands give way to them.
  for (Command& c : commands_) {
    if (!c.custom) std::erase_if(c.chords, [&](const Chord& chord) { return holder(chord) != nullptr; });
  }
}

const Command* Registry::Find(std::string_view id) const {
  for (const Command& c : commands_) {
    if (c.spec.id == id) return &c;
  }
  return nullptr;
}

const Command* Registry::Match(const Chord& chord) const {
  if (!chord.valid()) return nullptr;
  for (const Command& c : commands_) {
    if (std::find(c.chords.begin(), c.chords.end(), chord) != c.chords.end()) {
      return &c;
    }
  }
  return nullptr;
}

std::string Registry::ShortcutText(const Command& command) const {
  return command.chords.empty() ? std::string()
                                : FormatChord(command.chords.front(), platform_);
}

}  // namespace veyra::commands
