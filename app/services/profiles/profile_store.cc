#include "app/services/profiles/profile_store.h"

#include <algorithm>
#include <charconv>
#include <filesystem>
#include <set>
#include <system_error>

#include "app/services/db/db_worker.h"
#include "app/services/util/utf8_path.h"

namespace veyra::profiles {
namespace {

const std::vector<db::Migration>& Migrations() {
  static const std::vector<db::Migration> migrations = {
      {1,
       "CREATE TABLE profiles ("
       "  id INTEGER PRIMARY KEY,"
       "  name TEXT NOT NULL,"
       "  color TEXT NOT NULL,"
       "  avatar TEXT NOT NULL DEFAULT '',"
       "  dir TEXT NOT NULL UNIQUE,"
       "  ord INTEGER NOT NULL DEFAULT 0,"
       "  created_at INTEGER NOT NULL DEFAULT 0,"
       "  last_used INTEGER NOT NULL DEFAULT 0);"
       "CREATE TABLE meta ("
       "  key TEXT PRIMARY KEY NOT NULL,"
       "  value TEXT NOT NULL) WITHOUT ROWID;"
       "CREATE TABLE pending_deletions ("
       "  dir TEXT PRIMARY KEY NOT NULL) WITHOUT ROWID;"},
      // Version 2: sync link of each profile (PRF/SYNC, app/features/sync/collections).
      {2,
       "ALTER TABLE profiles ADD COLUMN sync_id TEXT NOT NULL DEFAULT '';"
       "ALTER TABLE profiles ADD COLUMN sync_meta TEXT NOT NULL DEFAULT '';"},
      // Version 3: profile pictures (a data URL, "" = none).
      {3, "ALTER TABLE profiles ADD COLUMN picture TEXT NOT NULL DEFAULT '';"},
  };
  return migrations;
}

// Decodes one UTF-8 code point at |s[*i]|; false on malformed input.
bool NextCodePoint(std::string_view s, size_t* i, uint32_t* cp) {
  const unsigned char c = static_cast<unsigned char>(s[*i]);
  int len = 0;
  uint32_t v = 0;
  if (c < 0x80) {
    len = 1;
    v = c;
  } else if ((c & 0xE0) == 0xC0) {
    len = 2;
    v = c & 0x1F;
  } else if ((c & 0xF0) == 0xE0) {
    len = 3;
    v = c & 0x0F;
  } else if ((c & 0xF8) == 0xF0) {
    len = 4;
    v = c & 0x07;
  } else {
    return false;
  }
  if (*i + len > s.size()) return false;
  for (int k = 1; k < len; ++k) {
    const unsigned char cc = static_cast<unsigned char>(s[*i + k]);
    if ((cc & 0xC0) != 0x80) return false;
    v = (v << 6) | (cc & 0x3F);
  }
  // Overlong forms, surrogates and out-of-range values.
  static constexpr uint32_t kMin[] = {0, 0, 0x80, 0x800, 0x10000};
  if (v < kMin[len] || v > 0x10FFFF || (v >= 0xD800 && v <= 0xDFFF)) {
    return false;
  }
  *i += len;
  *cp = v;
  return true;
}

bool IsControl(uint32_t cp) {
  return cp < 0x20 || cp == 0x7F || (cp >= 0x80 && cp <= 0x9F) ||
         cp == 0x2028 || cp == 0x2029;
}

bool IsSpace(uint32_t cp) {
  return cp == ' ' || cp == '\t' || cp == 0xA0 || cp == 0x3000 ||
         (cp >= 0x2000 && cp <= 0x200A);
}

char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

std::string LowerAscii(std::string_view s) {
  std::string out(s);
  for (char& c : out) c = Lower(c);
  return out;
}

std::string JoinIds(const std::vector<int64_t>& ids) {
  std::string out;
  for (int64_t id : ids) {
    if (!out.empty()) out += ',';
    out += std::to_string(id);
  }
  return out;
}

std::vector<int64_t> SplitIds(std::string_view text) {
  std::vector<int64_t> out;
  size_t pos = 0;
  while (pos < text.size()) {
    size_t end = text.find(',', pos);
    if (end == std::string_view::npos) end = text.size();
    int64_t v = 0;
    const char* b = text.data() + pos;
    const char* e = text.data() + end;
    auto [ptr, ec] = std::from_chars(b, e, v);
    if (ec == std::errc() && ptr == e && v > 0) out.push_back(v);
    pos = end + 1;
  }
  return out;
}

// A directory name produced by MakeDirectoryName (or "Default"): defends
// against a tampered database pointing a profile outside the root.
bool IsSafeDirName(std::string_view dir) {
  if (dir == kDefaultDirName) return true;
  if (dir.size() < 9 || dir.size() > 40 || dir.substr(0, 8) != "Profile-") return false;
  return std::all_of(dir.begin() + 8, dir.end(), [](char c) {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
  });
}

// A sync ID as the sync profiles adapter makes them: 8 characters [a-z2-7].
bool ValidSyncId(std::string_view id) {
  return id.size() == 8 && std::all_of(id.begin(), id.end(), [](char c) {
           return (c >= 'a' && c <= 'z') || (c >= '2' && c <= '7');
         });
}

// Strict standard base64 (RFC 4648 section 4): padding required, no whitespace, canonical last group.
bool DecodeBase64(std::string_view in, std::string* out) {
  if (in.empty() || in.size() % 4 != 0) return false;
  auto value = [](char c) -> int {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
  };
  out->clear();
  out->reserve(in.size() / 4 * 3);
  for (size_t i = 0; i < in.size(); i += 4) {
    const bool last = i + 4 == in.size();
    int v[4] = {0, 0, 0, 0};
    int pad = 0;
    for (size_t k = 0; k < 4; ++k) {
      const char c = in[i + k];
      if (c == '=' && last && k >= 2) {
        ++pad;
        continue;
      }
      if (pad > 0) return false;  // data after padding
      v[k] = value(c);
      if (v[k] < 0) return false;
    }
    if ((pad == 1 && (v[2] & 0x3)) || (pad == 2 && (v[1] & 0xF))) return false;
    const uint32_t n = (static_cast<uint32_t>(v[0]) << 18) | (static_cast<uint32_t>(v[1]) << 12) |
                       (static_cast<uint32_t>(v[2]) << 6) | static_cast<uint32_t>(v[3]);
    out->push_back(static_cast<char>((n >> 16) & 0xFF));
    if (pad < 2) out->push_back(static_cast<char>((n >> 8) & 0xFF));
    if (pad < 1) out->push_back(static_cast<char>(n & 0xFF));
  }
  return true;
}

}  // namespace

bool IsValidPicture(std::string_view picture) {
  if (picture.empty()) return true;
  if (picture.size() > kMaxPictureDataUrlBytes) return false;
  struct Format {
    std::string_view prefix;
    std::string_view magic;
    size_t magic_at;
  };
  static constexpr std::string_view kPng("\x89PNG\r\n\x1a\n", 8);
  static constexpr std::string_view kJpeg("\xff\xd8\xff", 3);
  static constexpr Format kFormats[] = {
      {"data:image/png;base64,", kPng, 0},
      {"data:image/jpeg;base64,", kJpeg, 0},
      {"data:image/webp;base64,", "WEBP", 8},  // "RIFF" <u32 size> "WEBP"
  };
  for (const Format& f : kFormats) {
    if (picture.substr(0, f.prefix.size()) != f.prefix) continue;
    std::string bytes;
    if (!DecodeBase64(picture.substr(f.prefix.size()), &bytes)) return false;
    if (bytes.size() > kMaxPictureBytes || bytes.size() < f.magic_at + f.magic.size() + 4) return false;
    if (f.magic_at == 8 && bytes.compare(0, 4, "RIFF") != 0) return false;
    return bytes.compare(f.magic_at, f.magic.size(), f.magic) == 0;
  }
  return false;
}

std::optional<std::string> NormalizeName(std::string_view name) {
  // Trim ASCII whitespace.
  while (!name.empty() && (name.front() == ' ' || name.front() == '\t')) name.remove_prefix(1);
  while (!name.empty() && (name.back() == ' ' || name.back() == '\t')) name.remove_suffix(1);
  if (name.empty() || name.size() > kMaxNameBytes) return std::nullopt;
  size_t i = 0;
  size_t count = 0;
  while (i < name.size()) {
    uint32_t cp = 0;
    if (!NextCodePoint(name, &i, &cp) || IsControl(cp)) return std::nullopt;
    ++count;
  }
  if (count > kMaxNameChars) return std::nullopt;
  return std::string(name);
}

bool IsValidColor(std::string_view color) {
  return std::find(std::begin(kColorIds), std::end(kColorIds), color) !=
         std::end(kColorIds);
}

bool IsValidAvatar(std::string_view avatar) {
  if (avatar.empty()) return true;
  if (avatar.size() > kMaxAvatarBytes) return false;
  size_t i = 0;
  size_t count = 0;
  bool keycap = false;
  bool has_ascii = false;
  bool has_symbol = false;
  while (i < avatar.size()) {
    uint32_t cp = 0;
    if (!NextCodePoint(avatar, &i, &cp) || IsControl(cp) || IsSpace(cp)) return false;
    ++count;
    if (cp < 0x80) {
      // Only the base of a keycap sequence (1️⃣, #️⃣, *️⃣).
      if (!((cp >= '0' && cp <= '9') || cp == '#' || cp == '*')) return false;
      has_ascii = true;
    } else if (cp == 0x20E3) {
      keycap = true;
    } else if (cp == 0xA9 || cp == 0xAE || cp >= 0x2000) {
      has_symbol = true;
    } else {
      return false;  // Latin letters and other text.
    }
  }
  if (count > kMaxAvatarCodePoints) return false;
  if (has_ascii) return keycap;
  return has_symbol;
}

bool SameName(std::string_view a, std::string_view b) {
  return a.size() == b.size() && LowerAscii(a) == LowerAscii(b);
}

std::string MakeDirectoryName(std::string_view name,
                              const std::function<bool(const std::string&)>& taken) {
  std::string slug;
  for (char c : name) {
    const char l = Lower(c);
    if ((l >= 'a' && l <= 'z') || (l >= '0' && l <= '9')) {
      slug += l;
    } else if (!slug.empty() && slug.back() != '-') {
      slug += '-';
    }
    if (slug.size() >= 24) break;
  }
  while (!slug.empty() && slug.back() == '-') slug.pop_back();
  if (slug.empty()) slug = "profile";
  const std::string base = "Profile-" + slug;
  std::string candidate = base;
  for (int n = 2; taken && taken(candidate); ++n) {
    candidate = base + "-" + std::to_string(n);
  }
  return candidate;
}

ProfileStore::ProfileStore() = default;

ProfileStore::~ProfileStore() { Shutdown(); }

bool ProfileStore::Load(const std::string& db_path, int64_t now_ms) {
  Shutdown();
  profiles_.clear();
  open_profiles_.clear();
  pending_deletions_.clear();
  picker_at_startup_ = false;
  keep_running_without_windows_ = false;
  recovered_ = false;
  unavailable_ = false;
  sync_state_.clear();
  worker_ = std::make_unique<db::DbWorker>(db_path, Migrations());
  bool ok = ReadAll();
  // A file written by a newer Veyra, or one that cannot be opened right now
  // (locked, permissions), is not damaged: never move it aside (that would
  // silently reset the profile list after a downgrade). This run keeps the
  // list in memory instead (REL-004/REL-005).
  const db::DbState state = worker_->state();
  if (!ok && db_path != ":memory:" &&
      (state == db::DbState::kNewer || state == db::DbState::kUnavailable)) {
    worker_->Shutdown();
    worker_ = std::make_unique<db::DbWorker>(":memory:", Migrations());
    profiles_.clear();
    open_profiles_.clear();
    pending_deletions_.clear();
    ok = ReadAll();
    unavailable_ = true;
  } else if (!ok && db_path != ":memory:") {
    // Corrupted (or unreadable) file: keep it for inspection, start fresh.
    worker_->Shutdown();
    worker_.reset();
    profiles_.clear();
    open_profiles_.clear();
    pending_deletions_.clear();
    const std::string aside = db_path + ".corrupt-" + std::to_string(now_ms);
    std::error_code ec;
    for (const char* suffix : {"", "-wal", "-shm"}) {
      const std::filesystem::path from = veyra::PathFromUtf8(db_path + suffix);
      if (std::filesystem::exists(from, ec)) {
        std::filesystem::rename(from, veyra::PathFromUtf8(aside + suffix), ec);
        if (ec) std::filesystem::remove(from, ec);
      }
    }
    recovered_ = true;
    worker_ = std::make_unique<db::DbWorker>(db_path, Migrations());
    ok = ReadAll();
  }
  const size_t before = profiles_.size();
  EnsureDefault(now_ms);
  Normalize();
  if (profiles_.size() != before || recovered_) Persist();
  return ok;
}

bool ProfileStore::ReadAll() {
  struct Rows {
    bool ok = false;
    std::vector<Profile> profiles;
    std::vector<std::pair<std::string, std::string>> meta;
    std::vector<std::string> pending;
  } rows;
  worker_->Post([&rows](db::Database& db) {
    auto p = db.Prepare(
        "SELECT id, name, color, avatar, dir, ord, created_at, last_used, sync_id, sync_meta, picture "
        "FROM profiles ORDER BY ord, id");
    auto m = db.Prepare("SELECT key, value FROM meta");
    auto d = db.Prepare("SELECT dir FROM pending_deletions");
    if (!p || !m || !d) return;
    while (p->Step()) {
      Profile profile;
      profile.id = p->ColumnInt64(0);
      profile.name = p->ColumnText(1);
      profile.color = p->ColumnText(2);
      profile.avatar = p->ColumnText(3);
      profile.dir = p->ColumnText(4);
      profile.order = p->ColumnInt(5);
      profile.created_at_ms = p->ColumnInt64(6);
      profile.last_used_ms = p->ColumnInt64(7);
      profile.sync_id = p->ColumnText(8);
      profile.sync_meta = p->ColumnText(9);
      profile.picture = p->ColumnText(10);
      rows.profiles.push_back(std::move(profile));
    }
    while (m->Step()) rows.meta.emplace_back(m->ColumnText(0), m->ColumnText(1));
    while (d->Step()) rows.pending.push_back(d->ColumnText(0));
    rows.ok = p->ok() && m->ok() && d->ok();
  });
  worker_->Flush();
  if (!worker_->healthy() || !rows.ok) return false;
  std::set<int64_t> ids;
  std::set<std::string> dirs;
  for (Profile& p : rows.profiles) {
    // Drop rows a tampered or buggy file could make dangerous or ambiguous.
    if (p.id <= 0 || !IsSafeDirName(p.dir) || !ids.insert(p.id).second ||
        !dirs.insert(LowerAscii(p.dir)).second) {
      continue;
    }
    if ((p.dir == kDefaultDirName) != p.is_default()) continue;
    if (auto name = NormalizeName(p.name)) {
      p.name = *name;
    } else {
      p.name = p.is_default() ? "Default" : "Profile " + std::to_string(p.id);
    }
    if (!IsValidColor(p.color)) p.color = std::string(kColorIds[0]);
    if (!IsValidAvatar(p.avatar)) p.avatar.clear();
    if (!IsValidPicture(p.picture)) p.picture.clear();
    if (!p.sync_id.empty() &&
        (!ValidSyncId(p.sync_id) || std::any_of(profiles_.begin(), profiles_.end(),
                                                [&](const Profile& q) { return q.sync_id == p.sync_id; }))) {
      p.sync_id.clear();
      p.sync_meta.clear();
    }
    next_id_ = std::max(next_id_, p.id + 1);
    profiles_.push_back(std::move(p));
  }
  for (const auto& [key, value] : rows.meta) {
    if (key == "keep_running_without_windows") {
      keep_running_without_windows_ = value == "1";
    } else if (key == "picker_at_startup") {
      picker_at_startup_ = value == "1";
    } else if (key == "open_profiles") {
      open_profiles_ = SplitIds(value);
    } else if (key == "sync_state") {
      sync_state_ = value;
    } else if (key == "next_id") {
      int64_t v = 0;
      auto [ptr, ec] = std::from_chars(value.data(), value.data() + value.size(), v);
      if (ec == std::errc() && v > next_id_) next_id_ = v;
    }
  }
  for (std::string& dir : rows.pending) {
    if (IsSafeDirName(dir) && dir != kDefaultDirName) {
      pending_deletions_.push_back(std::move(dir));
    }
  }
  return true;
}

void ProfileStore::Shutdown() {
  if (!worker_) return;
  worker_->Shutdown();
  worker_.reset();
}

void ProfileStore::EnsureDefault(int64_t now_ms) {
  if (Find(kDefaultProfileId)) return;
  Profile def;
  def.id = kDefaultProfileId;
  def.name = "Default";
  // Another profile may already use that name (renamed rows).
  for (int n = 2; NameTaken(def.name, kDefaultProfileId); ++n) {
    def.name = "Default " + std::to_string(n);
  }
  def.color = std::string(kColorIds[0]);
  def.dir = kDefaultDirName;
  def.order = -1;
  def.created_at_ms = now_ms;
  def.last_used_ms = now_ms;
  profiles_.insert(profiles_.begin(), std::move(def));
}

void ProfileStore::Normalize() {
  std::stable_sort(profiles_.begin(), profiles_.end(),
                   [](const Profile& a, const Profile& b) { return a.order < b.order; });
  for (size_t i = 0; i < profiles_.size(); ++i) profiles_[i].order = static_cast<int>(i);
  // Open profiles that no longer exist are dropped.
  std::erase_if(open_profiles_, [this](int64_t id) { return !Find(id); });
}

const Profile* ProfileStore::Find(int64_t id) const {
  for (const Profile& p : profiles_) {
    if (p.id == id) return &p;
  }
  return nullptr;
}

Profile* ProfileStore::FindMutable(int64_t id) {
  return const_cast<Profile*>(Find(id));
}

const Profile* ProfileStore::FindByNameOrDir(std::string_view text) const {
  for (const Profile& p : profiles_) {
    if (SameName(p.name, text)) return &p;
  }
  for (const Profile& p : profiles_) {
    if (SameName(p.dir, text)) return &p;
  }
  return nullptr;
}

bool ProfileStore::NameTaken(std::string_view name, int64_t except_id) const {
  for (const Profile& p : profiles_) {
    if (p.id != except_id && SameName(p.name, name)) return true;
  }
  return false;
}

Error ProfileStore::Create(std::string_view name, std::string_view color,
                           std::string_view avatar, int64_t now_ms,
                           const std::function<bool(const std::string&)>& dir_exists,
                           Profile* out) {
  Profile p;
  p.id = next_id_;
  if (name.empty()) {
    for (int n = static_cast<int>(profiles_.size()) + 1;; ++n) {
      p.name = "Profile " + std::to_string(n);
      if (!NameTaken(p.name, 0)) break;
    }
  } else {
    std::optional<std::string> normalized = NormalizeName(name);
    if (!normalized) return Error::kInvalidName;
    if (NameTaken(*normalized, 0)) return Error::kDuplicateName;
    p.name = std::move(*normalized);
  }
  if (color.empty()) {
    // First palette color nobody uses (cycling when all are used).
    std::string pick;
    for (size_t round = 0; pick.empty(); ++round) {
      for (std::string_view c : kColorIds) {
        const auto uses = std::count_if(profiles_.begin(), profiles_.end(),
                                        [&](const Profile& q) { return q.color == c; });
        if (static_cast<size_t>(uses) <= round) {
          pick = std::string(c);
          break;
        }
      }
    }
    p.color = pick;
  } else if (!IsValidColor(color)) {
    return Error::kInvalidColor;
  } else {
    p.color = std::string(color);
  }
  if (!IsValidAvatar(avatar)) return Error::kInvalidAvatar;
  p.avatar = std::string(avatar);
  p.dir = MakeDirectoryName(p.name, [&](const std::string& candidate) {
    for (const Profile& q : profiles_) {
      if (SameName(q.dir, candidate)) return true;
    }
    for (const std::string& d : pending_deletions_) {
      if (SameName(d, candidate)) return true;
    }
    return dir_exists && dir_exists(candidate);
  });
  p.order = static_cast<int>(profiles_.size());
  p.created_at_ms = now_ms;
  p.last_used_ms = 0;
  ++next_id_;
  profiles_.push_back(p);
  Persist();
  if (out) *out = std::move(p);
  NotifyObservers();
  return Error::kNone;
}

Error ProfileStore::Update(int64_t id, std::optional<std::string_view> name,
                           std::optional<std::string_view> color,
                           std::optional<std::string_view> avatar) {
  Profile* p = FindMutable(id);
  if (!p) return Error::kNotFound;
  std::string new_name = p->name;
  if (name) {
    std::optional<std::string> normalized = NormalizeName(*name);
    if (!normalized) return Error::kInvalidName;
    if (NameTaken(*normalized, id)) return Error::kDuplicateName;
    new_name = std::move(*normalized);
  }
  if (color && !IsValidColor(*color)) return Error::kInvalidColor;
  if (avatar && !IsValidAvatar(*avatar)) return Error::kInvalidAvatar;
  p->name = std::move(new_name);
  if (color) p->color = std::string(*color);
  if (avatar) p->avatar = std::string(*avatar);
  Persist();
  NotifyObservers();
  return Error::kNone;
}

Error ProfileStore::SetPicture(int64_t id, std::string_view picture) {
  Profile* p = FindMutable(id);
  if (!p) return Error::kNotFound;
  if (!IsValidPicture(picture)) return Error::kInvalidPicture;
  if (p->picture == picture) return Error::kNone;
  p->picture = std::string(picture);
  Persist();
  NotifyObservers();
  return Error::kNone;
}

Error ProfileStore::Remove(int64_t id) {
  if (id == kDefaultProfileId) return Error::kIsDefault;
  auto it = std::find_if(profiles_.begin(), profiles_.end(),
                         [id](const Profile& p) { return p.id == id; });
  if (it == profiles_.end()) return Error::kNotFound;
  pending_deletions_.push_back(it->dir);
  profiles_.erase(it);
  Normalize();
  Persist();
  NotifyObservers();
  return Error::kNone;
}

Error ProfileStore::Reorder(const std::vector<int64_t>& ids) {
  if (ids.size() != profiles_.size()) return Error::kInvalidOrder;
  std::set<int64_t> seen;
  for (int64_t id : ids) {
    if (!Find(id) || !seen.insert(id).second) return Error::kInvalidOrder;
  }
  for (size_t i = 0; i < ids.size(); ++i) FindMutable(ids[i])->order = static_cast<int>(i);
  Normalize();
  Persist();
  NotifyObservers();
  return Error::kNone;
}

void ProfileStore::Touch(int64_t id, int64_t now_ms) {
  if (Profile* p = FindMutable(id)) {
    p->last_used_ms = now_ms;
    Persist();
  }
}

void ProfileStore::SetPickerAtStartup(bool enabled) {
  if (picker_at_startup_ == enabled) return;
  picker_at_startup_ = enabled;
  Persist();
}

void ProfileStore::SetKeepRunningWithoutWindows(bool enabled) {
  if (keep_running_without_windows_ == enabled) return;
  keep_running_without_windows_ = enabled;
  Persist();
}

void ProfileStore::SetOpenProfiles(std::vector<int64_t> ids) {
  std::erase_if(ids, [this](int64_t id) { return !Find(id); });
  if (ids == open_profiles_) return;
  open_profiles_ = std::move(ids);
  Persist();
}

void ProfileStore::ClearPendingDeletion(const std::string& dir) {
  const size_t before = pending_deletions_.size();
  std::erase(pending_deletions_, dir);
  if (pending_deletions_.size() != before) Persist();
}

Error ProfileStore::SetSyncInfo(int64_t id, std::string_view sync_id, std::string_view sync_meta) {
  Profile* p = FindMutable(id);
  if (!p) return Error::kNotFound;
  if (!sync_id.empty() && !ValidSyncId(sync_id)) return Error::kInvalidName;
  if (!sync_id.empty()) {
    const Profile* other = FindBySyncId(sync_id);
    if (other && other->id != id) return Error::kDuplicateName;
  }
  if (p->sync_id == sync_id && p->sync_meta == sync_meta) return Error::kNone;
  p->sync_id = std::string(sync_id);
  p->sync_meta = std::string(sync_meta);
  Persist();
  return Error::kNone;
}

const Profile* ProfileStore::FindBySyncId(std::string_view sync_id) const {
  if (sync_id.empty()) return nullptr;
  for (const Profile& p : profiles_) {
    if (p.sync_id == sync_id) return &p;
  }
  return nullptr;
}

void ProfileStore::SetSyncState(std::string state) {
  if (state == sync_state_) return;
  sync_state_ = std::move(state);
  Persist();
}

int ProfileStore::AddObserver(std::function<void()> observer) {
  const int id = next_observer_id_++;
  observers_[id] = std::move(observer);
  return id;
}

void ProfileStore::RemoveObserver(int id) { observers_.erase(id); }

void ProfileStore::NotifyObservers() {
  // Copy: an observer may add or remove observers.
  std::vector<std::function<void()>> list;
  for (const auto& [id, fn] : observers_) list.push_back(fn);
  for (const auto& fn : list) fn();
}

void ProfileStore::Persist() {
  if (!worker_) return;
  worker_->Post([profiles = profiles_, picker = picker_at_startup_,
                 keep_running = keep_running_without_windows_,
                 open = JoinIds(open_profiles_), next = next_id_,
                 pending = pending_deletions_, sync_state = sync_state_](db::Database& db) {
    db::Transaction tx(db);
    if (!tx.active()) return;
    bool ok = db.Execute("DELETE FROM profiles; DELETE FROM meta; DELETE FROM pending_deletions;");
    if (auto s = db.Prepare(
            "INSERT INTO profiles (id, name, color, avatar, dir, ord, created_at, last_used, sync_id, "
            "sync_meta, picture) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)")) {
      for (const Profile& p : profiles) {
        s->Reset();
        ok = s->Bind(1, p.id).Bind(2, p.name).Bind(3, p.color).Bind(4, p.avatar)
                 .Bind(5, p.dir).Bind(6, p.order).Bind(7, p.created_at_ms)
                 .Bind(8, p.last_used_ms).Bind(9, p.sync_id).Bind(10, p.sync_meta)
                 .Bind(11, p.picture).Run() && ok;
      }
    } else {
      ok = false;
    }
    if (auto s = db.Prepare("INSERT INTO meta (key, value) VALUES (?, ?)")) {
      const std::pair<const char*, std::string> meta[] = {
          {"picker_at_startup", picker ? "1" : "0"},
          {"keep_running_without_windows", keep_running ? "1" : "0"},
          {"open_profiles", open},
          {"next_id", std::to_string(next)},
          {"sync_state", sync_state}};
      for (const auto& [key, value] : meta) {
        s->Reset();
        ok = s->Bind(1, key).Bind(2, value).Run() && ok;
      }
    } else {
      ok = false;
    }
    if (auto s = db.Prepare("INSERT INTO pending_deletions (dir) VALUES (?)")) {
      for (const std::string& dir : pending) {
        s->Reset();
        ok = s->Bind(1, dir).Run() && ok;
      }
    } else {
      ok = false;
    }
    if (ok) tx.Commit();
  });
}

}  // namespace veyra::profiles
