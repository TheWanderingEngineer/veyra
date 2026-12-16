#include "app/features/sync/collections/core/plain_record.h"

#include <utility>

namespace veyra::sync::pb {
namespace {

enum WireType : int { kVarint = 0, kFixed64 = 1, kLen = 2, kStartGroup = 3, kEndGroup = 4, kFixed32 = 5 };
constexpr uint64_t kMaxField = (1u << 29) - 1;

// ------------------------------------------------------------------ writer

class Writer {
 public:
  void Varint(uint64_t v) {
    while (v >= 0x80) {
      out_.push_back(static_cast<char>((v & 0x7F) | 0x80));
      v >>= 7;
    }
    out_.push_back(static_cast<char>(v));
  }
  void Tag(int field, int wt) { Varint((static_cast<uint64_t>(field) << 3) | static_cast<uint64_t>(wt)); }
  void U64(int f, uint64_t v) {
    if (!v) return;
    Tag(f, kVarint);
    Varint(v);
  }
  void U32(int f, uint32_t v) { U64(f, v); }
  void I64(int f, int64_t v) { U64(f, static_cast<uint64_t>(v)); }
  // int32/enum: negative values are sign-extended to 64 bits (10 bytes), like protobuf.
  void I32(int f, int32_t v) { U64(f, static_cast<uint64_t>(static_cast<int64_t>(v))); }
  void Bool(int f, bool v) { U64(f, v ? 1 : 0); }
  void Str(int f, std::string_view s) {
    if (s.empty()) return;
    Bytes(f, s);
  }
  // Length-delimited, written even when empty (present sub-messages).
  void Bytes(int f, std::string_view s) {
    Tag(f, kLen);
    Varint(s.size());
    out_.append(s.data(), s.size());
  }
  void Raw(std::string_view s) { out_.append(s.data(), s.size()); }
  std::string Take() { return std::move(out_); }

 private:
  std::string out_;
};

// ------------------------------------------------------------------ reader

struct Value {
  uint64_t varint = 0;      // kVarint, kFixed64, kFixed32
  std::string_view bytes;   // kLen
};

class Reader {
 public:
  explicit Reader(std::string_view data) : p_(data.data()), end_(data.data() + data.size()) {}
  bool done() const { return p_ >= end_; }
  const char* pos() const { return p_; }

  bool Varint(uint64_t* out) {
    uint64_t v = 0;
    for (int i = 0; i < 10; ++i) {
      if (p_ >= end_) return false;
      const uint8_t b = static_cast<uint8_t>(*p_++);
      v |= static_cast<uint64_t>(b & 0x7F) << (7 * i);
      if (!(b & 0x80)) {
        *out = v;
        return true;
      }
    }
    return false;  // More than 10 bytes.
  }
  bool Fixed(int n, uint64_t* out) {
    if (end_ - p_ < n) return false;
    uint64_t v = 0;
    for (int i = 0; i < n; ++i) v |= static_cast<uint64_t>(static_cast<uint8_t>(p_[i])) << (8 * i);
    p_ += n;
    *out = v;
    return true;
  }
  bool Len(std::string_view* out) {
    uint64_t n = 0;
    if (!Varint(&n)) return false;
    if (n > static_cast<uint64_t>(end_ - p_)) return false;
    *out = std::string_view(p_, static_cast<size_t>(n));
    p_ += n;
    return true;
  }
  // Reads one value of |wt|; groups are skipped (their content is checked for balance).
  bool ReadValue(uint64_t field, int wt, Value* v, int depth) {
    switch (wt) {
      case kVarint: return Varint(&v->varint);
      case kFixed64: return Fixed(8, &v->varint);
      case kFixed32: return Fixed(4, &v->varint);
      case kLen: return Len(&v->bytes);
      case kStartGroup: return SkipGroup(field, depth + 1);
      default: return false;  // kEndGroup outside a group, 6, 7.
    }
  }

 private:
  bool SkipGroup(uint64_t field, int depth) {
    if (depth > kMaxDepth) return false;
    while (true) {
      uint64_t tag = 0;
      if (!Varint(&tag)) return false;
      const uint64_t f = tag >> 3;
      const int wt = static_cast<int>(tag & 7);
      if (f == 0 || f > kMaxField) return false;
      if (wt == kEndGroup) return f == field;
      Value ignored;
      if (!ReadValue(f, wt, &ignored, depth)) return false;
    }
  }

  const char* p_;
  const char* end_;
};

enum class Field { kConsumed, kUnknown, kError };

// Calls |handle|(field, wire type, value) for every field of |data|; fields it does not
// consume are appended to |unknown| as raw bytes.
template <typename Handler>
bool ParseFields(std::string_view data, int depth, UnknownFields* unknown, Handler&& handle) {
  if (depth > kMaxDepth) return false;
  Reader r(data);
  while (!r.done()) {
    const char* start = r.pos();
    uint64_t tag = 0;
    if (!r.Varint(&tag)) return false;
    const uint64_t field = tag >> 3;
    const int wt = static_cast<int>(tag & 7);
    if (field == 0 || field > kMaxField) return false;
    Value v;
    if (!r.ReadValue(field, wt, &v, depth)) return false;
    const Field result = handle(static_cast<int>(field), wt, v);
    if (result == Field::kError) return false;
    if (result == Field::kUnknown) unknown->append(start, static_cast<size_t>(r.pos() - start));
  }
  return true;
}

// Field helpers: consume when the wire type matches, else leave it unknown.
Field SetU64(int wt, const Value& v, uint64_t* out) {
  if (wt != kVarint) return Field::kUnknown;
  *out = v.varint;
  return Field::kConsumed;
}
Field SetU32(int wt, const Value& v, uint32_t* out) {
  if (wt != kVarint) return Field::kUnknown;
  *out = static_cast<uint32_t>(v.varint);
  return Field::kConsumed;
}
Field SetI64(int wt, const Value& v, int64_t* out) {
  if (wt != kVarint) return Field::kUnknown;
  *out = static_cast<int64_t>(v.varint);
  return Field::kConsumed;
}
Field SetI32(int wt, const Value& v, int32_t* out) {
  if (wt != kVarint) return Field::kUnknown;
  *out = static_cast<int32_t>(static_cast<uint32_t>(v.varint));
  return Field::kConsumed;
}
Field SetBool(int wt, const Value& v, bool* out) {
  if (wt != kVarint) return Field::kUnknown;
  *out = v.varint != 0;
  return Field::kConsumed;
}
Field SetStr(int wt, const Value& v, std::string* out) {
  if (wt != kLen) return Field::kUnknown;
  out->assign(v.bytes.data(), v.bytes.size());
  return Field::kConsumed;
}
template <typename T, typename DecodeFn>
Field SetMsg(int wt, const Value& v, std::optional<T>* out, int depth, DecodeFn decode) {
  if (wt != kLen) return Field::kUnknown;
  if (!out->has_value()) out->emplace();
  return decode(v.bytes, &**out, depth + 1) ? Field::kConsumed : Field::kError;
}
template <typename T, typename DecodeFn>
Field AddMsg(int wt, const Value& v, std::vector<T>* out, int depth, DecodeFn decode) {
  if (wt != kLen) return Field::kUnknown;
  out->emplace_back();
  return decode(v.bytes, &out->back(), depth + 1) ? Field::kConsumed : Field::kError;
}

// ------------------------------------------------------------------ messages

std::string Enc(const LwwString& m) {
  Writer w;
  w.Str(1, m.value);
  w.U64(2, m.hlc);
  w.Str(3, m.device_id);
  w.Raw(m.unknown);
  return w.Take();
}
bool Dec(std::string_view d, LwwString* m, int depth) {
  return ParseFields(d, depth, &m->unknown, [&](int f, int wt, const Value& v) {
    switch (f) {
      case 1: return SetStr(wt, v, &m->value);
      case 2: return SetU64(wt, v, &m->hlc);
      case 3: return SetStr(wt, v, &m->device_id);
      default: return Field::kUnknown;
    }
  });
}

std::string Enc(const Placement& m) {
  Writer w;
  w.Str(1, m.parent_guid);
  w.Str(2, m.position);
  w.U64(3, m.hlc);
  w.Str(4, m.device_id);
  w.Raw(m.unknown);
  return w.Take();
}
bool Dec(std::string_view d, Placement* m, int depth) {
  return ParseFields(d, depth, &m->unknown, [&](int f, int wt, const Value& v) {
    switch (f) {
      case 1: return SetStr(wt, v, &m->parent_guid);
      case 2: return SetStr(wt, v, &m->position);
      case 3: return SetU64(wt, v, &m->hlc);
      case 4: return SetStr(wt, v, &m->device_id);
      default: return Field::kUnknown;
    }
  });
}

std::string Enc(const Bookmark& m) {
  Writer w;
  w.Str(1, m.guid);
  w.I32(2, m.kind);
  if (m.title) w.Bytes(3, Enc(*m.title));
  if (m.url) w.Bytes(4, Enc(*m.url));
  if (m.placement) w.Bytes(5, Enc(*m.placement));
  w.I64(6, m.date_added_ms);
  w.Raw(m.unknown);
  return w.Take();
}
bool Dec(std::string_view d, Bookmark* m, int depth) {
  return ParseFields(d, depth, &m->unknown, [&](int f, int wt, const Value& v) {
    switch (f) {
      case 1: return SetStr(wt, v, &m->guid);
      case 2: return SetI32(wt, v, &m->kind);
      case 3: return SetMsg(wt, v, &m->title, depth, [](std::string_view b, LwwString* o, int dd) { return Dec(b, o, dd); });
      case 4: return SetMsg(wt, v, &m->url, depth, [](std::string_view b, LwwString* o, int dd) { return Dec(b, o, dd); });
      case 5: return SetMsg(wt, v, &m->placement, depth, [](std::string_view b, Placement* o, int dd) { return Dec(b, o, dd); });
      case 6: return SetI64(wt, v, &m->date_added_ms);
      default: return Field::kUnknown;
    }
  });
}

std::string Enc(const Visit& m) {
  Writer w;
  w.Str(1, m.visit_id);
  w.I64(2, m.time_us);
  w.U32(3, m.transition);
  w.Str(4, m.device_id);
  w.Raw(m.unknown);
  return w.Take();
}
bool Dec(std::string_view d, Visit* m, int depth) {
  return ParseFields(d, depth, &m->unknown, [&](int f, int wt, const Value& v) {
    switch (f) {
      case 1: return SetStr(wt, v, &m->visit_id);
      case 2: return SetI64(wt, v, &m->time_us);
      case 3: return SetU32(wt, v, &m->transition);
      case 4: return SetStr(wt, v, &m->device_id);
      default: return Field::kUnknown;
    }
  });
}

std::string Enc(const HistoryPage& m) {
  Writer w;
  w.Str(1, m.url);
  if (m.title) w.Bytes(2, Enc(*m.title));
  for (const Visit& v : m.visits) w.Bytes(3, Enc(v));
  w.Raw(m.unknown);
  return w.Take();
}
bool Dec(std::string_view d, HistoryPage* m, int depth) {
  return ParseFields(d, depth, &m->unknown, [&](int f, int wt, const Value& v) {
    switch (f) {
      case 1: return SetStr(wt, v, &m->url);
      case 2: return SetMsg(wt, v, &m->title, depth, [](std::string_view b, LwwString* o, int dd) { return Dec(b, o, dd); });
      case 3: return AddMsg(wt, v, &m->visits, depth, [](std::string_view b, Visit* o, int dd) { return Dec(b, o, dd); });
      default: return Field::kUnknown;
    }
  });
}

std::string Enc(const HistoryDeleteRule& m) {
  Writer w;
  w.I32(1, m.kind);
  w.Str(2, m.url);
  w.Str(3, m.host);
  w.I64(4, m.from_us);
  w.I64(5, m.to_us);
  w.U64(6, m.created_hlc);
  w.Str(7, m.rule_id);
  w.Raw(m.unknown);
  return w.Take();
}
bool Dec(std::string_view d, HistoryDeleteRule* m, int depth) {
  return ParseFields(d, depth, &m->unknown, [&](int f, int wt, const Value& v) {
    switch (f) {
      case 1: return SetI32(wt, v, &m->kind);
      case 2: return SetStr(wt, v, &m->url);
      case 3: return SetStr(wt, v, &m->host);
      case 4: return SetI64(wt, v, &m->from_us);
      case 5: return SetI64(wt, v, &m->to_us);
      case 6: return SetU64(wt, v, &m->created_hlc);
      case 7: return SetStr(wt, v, &m->rule_id);
      default: return Field::kUnknown;
    }
  });
}

std::string Enc(const Tab& m) {
  Writer w;
  w.Str(1, m.url);
  w.Str(2, m.title);
  w.Bool(3, m.pinned);
  w.Str(4, m.group_id);
  w.I64(5, m.last_active_ms);
  w.Str(6, m.custom_title);
  w.Raw(m.unknown);
  return w.Take();
}
bool Dec(std::string_view d, Tab* m, int depth) {
  return ParseFields(d, depth, &m->unknown, [&](int f, int wt, const Value& v) {
    switch (f) {
      case 1: return SetStr(wt, v, &m->url);
      case 2: return SetStr(wt, v, &m->title);
      case 3: return SetBool(wt, v, &m->pinned);
      case 4: return SetStr(wt, v, &m->group_id);
      case 5: return SetI64(wt, v, &m->last_active_ms);
      case 6: return SetStr(wt, v, &m->custom_title);
      default: return Field::kUnknown;
    }
  });
}

std::string Enc(const TabGroup& m) {
  Writer w;
  w.Str(1, m.group_id);
  w.Str(2, m.title);
  w.Str(3, m.color);
  w.Bool(4, m.collapsed);
  w.Raw(m.unknown);
  return w.Take();
}
bool Dec(std::string_view d, TabGroup* m, int depth) {
  return ParseFields(d, depth, &m->unknown, [&](int f, int wt, const Value& v) {
    switch (f) {
      case 1: return SetStr(wt, v, &m->group_id);
      case 2: return SetStr(wt, v, &m->title);
      case 3: return SetStr(wt, v, &m->color);
      case 4: return SetBool(wt, v, &m->collapsed);
      default: return Field::kUnknown;
    }
  });
}

std::string Enc(const TabWindow& m) {
  Writer w;
  for (const Tab& t : m.tabs) w.Bytes(1, Enc(t));
  for (const TabGroup& g : m.groups) w.Bytes(2, Enc(g));
  w.Bool(3, m.focused);
  w.Raw(m.unknown);
  return w.Take();
}
bool Dec(std::string_view d, TabWindow* m, int depth) {
  return ParseFields(d, depth, &m->unknown, [&](int f, int wt, const Value& v) {
    switch (f) {
      case 1: return AddMsg(wt, v, &m->tabs, depth, [](std::string_view b, Tab* o, int dd) { return Dec(b, o, dd); });
      case 2: return AddMsg(wt, v, &m->groups, depth, [](std::string_view b, TabGroup* o, int dd) { return Dec(b, o, dd); });
      case 3: return SetBool(wt, v, &m->focused);
      default: return Field::kUnknown;
    }
  });
}

std::string Enc(const DeviceTabs& m) {
  Writer w;
  w.Str(1, m.device_name);
  for (const TabWindow& win : m.windows) w.Bytes(2, Enc(win));
  w.I64(3, m.updated_ms);
  w.Raw(m.unknown);
  return w.Take();
}
bool Dec(std::string_view d, DeviceTabs* m, int depth) {
  return ParseFields(d, depth, &m->unknown, [&](int f, int wt, const Value& v) {
    switch (f) {
      case 1: return SetStr(wt, v, &m->device_name);
      case 2: return AddMsg(wt, v, &m->windows, depth, [](std::string_view b, TabWindow* o, int dd) { return Dec(b, o, dd); });
      case 3: return SetI64(wt, v, &m->updated_ms);
      default: return Field::kUnknown;
    }
  });
}

std::string Enc(const Setting& m) {
  Writer w;
  w.Str(1, m.key);
  w.Str(2, m.value_json);
  w.Raw(m.unknown);
  return w.Take();
}
bool Dec(std::string_view d, Setting* m, int depth) {
  return ParseFields(d, depth, &m->unknown, [&](int f, int wt, const Value& v) {
    switch (f) {
      case 1: return SetStr(wt, v, &m->key);
      case 2: return SetStr(wt, v, &m->value_json);
      default: return Field::kUnknown;
    }
  });
}

std::string Enc(const SendTab& m) {
  Writer w;
  w.Str(1, m.target_device_id);
  w.Str(2, m.url);
  w.Str(3, m.title);
  w.I64(4, m.sent_ms);
  w.Str(5, m.sender_device_id);
  w.Str(6, m.message_id);
  w.Str(7, m.sender_profile);
  w.Raw(m.unknown);
  return w.Take();
}
bool Dec(std::string_view d, SendTab* m, int depth) {
  return ParseFields(d, depth, &m->unknown, [&](int f, int wt, const Value& v) {
    switch (f) {
      case 1: return SetStr(wt, v, &m->target_device_id);
      case 2: return SetStr(wt, v, &m->url);
      case 3: return SetStr(wt, v, &m->title);
      case 4: return SetI64(wt, v, &m->sent_ms);
      case 5: return SetStr(wt, v, &m->sender_device_id);
      case 6: return SetStr(wt, v, &m->message_id);
      case 7: return SetStr(wt, v, &m->sender_profile);
      default: return Field::kUnknown;
    }
  });
}

std::string Enc(const PasswordHistory& m) {
  Writer w;
  w.Str(1, m.password);
  w.I64(2, m.replaced_ms);
  w.Raw(m.unknown);
  return w.Take();
}
bool Dec(std::string_view d, PasswordHistory* m, int depth) {
  return ParseFields(d, depth, &m->unknown, [&](int f, int wt, const Value& v) {
    switch (f) {
      case 1: return SetStr(wt, v, &m->password);
      case 2: return SetI64(wt, v, &m->replaced_ms);
      default: return Field::kUnknown;
    }
  });
}

std::string Enc(const PasswordEntry& m) {
  Writer w;
  w.Str(1, m.origin);
  w.Str(2, m.username);
  if (m.password) w.Bytes(3, Enc(*m.password));
  if (m.notes) w.Bytes(4, Enc(*m.notes));
  for (const PasswordHistory& h : m.history) w.Bytes(5, Enc(h));
  w.Str(6, m.entry_id);
  w.I64(7, m.created_ms);
  w.Raw(m.unknown);
  return w.Take();
}
bool Dec(std::string_view d, PasswordEntry* m, int depth) {
  return ParseFields(d, depth, &m->unknown, [&](int f, int wt, const Value& v) {
    switch (f) {
      case 1: return SetStr(wt, v, &m->origin);
      case 2: return SetStr(wt, v, &m->username);
      case 3: return SetMsg(wt, v, &m->password, depth, [](std::string_view b, LwwString* o, int dd) { return Dec(b, o, dd); });
      case 4: return SetMsg(wt, v, &m->notes, depth, [](std::string_view b, LwwString* o, int dd) { return Dec(b, o, dd); });
      case 5: return AddMsg(wt, v, &m->history, depth, [](std::string_view b, PasswordHistory* o, int dd) { return Dec(b, o, dd); });
      case 6: return SetStr(wt, v, &m->entry_id);
      case 7: return SetI64(wt, v, &m->created_ms);
      default: return Field::kUnknown;
    }
  });
}

std::string Enc(const SyncProfile& m) {
  Writer w;
  w.Str(1, m.sync_id);
  if (m.name) w.Bytes(2, Enc(*m.name));
  if (m.color) w.Bytes(3, Enc(*m.color));
  if (m.avatar) w.Bytes(4, Enc(*m.avatar));
  if (m.order) w.Bytes(5, Enc(*m.order));
  w.I64(6, m.created_ms);
  if (m.picture) w.Bytes(7, Enc(*m.picture));
  w.Raw(m.unknown);
  return w.Take();
}
bool Dec(std::string_view d, SyncProfile* m, int depth) {
  auto lww = [](std::string_view b, LwwString* o, int dd) { return Dec(b, o, dd); };
  return ParseFields(d, depth, &m->unknown, [&](int f, int wt, const Value& v) {
    switch (f) {
      case 1: return SetStr(wt, v, &m->sync_id);
      case 2: return SetMsg(wt, v, &m->name, depth, lww);
      case 3: return SetMsg(wt, v, &m->color, depth, lww);
      case 4: return SetMsg(wt, v, &m->avatar, depth, lww);
      case 5: return SetMsg(wt, v, &m->order, depth, lww);
      case 6: return SetI64(wt, v, &m->created_ms);
      case 7: return SetMsg(wt, v, &m->picture, depth, lww);
      default: return Field::kUnknown;
    }
  });
}

std::string Enc(const SharedGroupItem& m) {
  Writer w;
  w.Str(1, m.group_id);
  w.Str(2, m.tab_id);
  if (m.title) w.Bytes(3, Enc(*m.title));
  if (m.color) w.Bytes(4, Enc(*m.color));
  if (m.url) w.Bytes(5, Enc(*m.url));
  if (m.placement) w.Bytes(6, Enc(*m.placement));
  if (m.favicon) w.Bytes(7, Enc(*m.favicon));
  w.I64(8, m.created_ms);
  w.Bool(9, m.keep_open);
  w.Raw(m.unknown);
  return w.Take();
}
bool Dec(std::string_view d, SharedGroupItem* m, int depth) {
  auto lww = [](std::string_view b, LwwString* o, int dd) { return Dec(b, o, dd); };
  return ParseFields(d, depth, &m->unknown, [&](int f, int wt, const Value& v) {
    switch (f) {
      case 1: return SetStr(wt, v, &m->group_id);
      case 2: return SetStr(wt, v, &m->tab_id);
      case 3: return SetMsg(wt, v, &m->title, depth, lww);
      case 4: return SetMsg(wt, v, &m->color, depth, lww);
      case 5: return SetMsg(wt, v, &m->url, depth, lww);
      case 6: return SetMsg(wt, v, &m->placement, depth, [](std::string_view b, Placement* o, int dd) { return Dec(b, o, dd); });
      case 7: return SetMsg(wt, v, &m->favicon, depth, lww);
      case 8: return SetI64(wt, v, &m->created_ms);
      case 9: return SetBool(wt, v, &m->keep_open);
      default: return Field::kUnknown;
    }
  });
}

std::string Enc(const ReadingListInfo& m) {
  Writer w;
  w.Str(1, m.title);
  w.Str(2, m.site);
  w.Str(3, m.excerpt);
  w.Str(4, m.lead_image);
  w.U32(5, m.minutes);
  w.Str(6, m.lang);
  w.Str(7, m.dir);
  w.U64(8, m.hlc);
  w.Str(9, m.device_id);
  w.Raw(m.unknown);
  return w.Take();
}
bool Dec(std::string_view d, ReadingListInfo* m, int depth) {
  return ParseFields(d, depth, &m->unknown, [&](int f, int wt, const Value& v) {
    switch (f) {
      case 1: return SetStr(wt, v, &m->title);
      case 2: return SetStr(wt, v, &m->site);
      case 3: return SetStr(wt, v, &m->excerpt);
      case 4: return SetStr(wt, v, &m->lead_image);
      case 5: return SetU32(wt, v, &m->minutes);
      case 6: return SetStr(wt, v, &m->lang);
      case 7: return SetStr(wt, v, &m->dir);
      case 8: return SetU64(wt, v, &m->hlc);
      case 9: return SetStr(wt, v, &m->device_id);
      default: return Field::kUnknown;
    }
  });
}

std::string Enc(const ReadingListState& m) {
  Writer w;
  w.Bool(1, m.read);
  w.U64(2, m.hlc);
  w.Str(3, m.device_id);
  w.Raw(m.unknown);
  return w.Take();
}
bool Dec(std::string_view d, ReadingListState* m, int depth) {
  return ParseFields(d, depth, &m->unknown, [&](int f, int wt, const Value& v) {
    switch (f) {
      case 1: return SetBool(wt, v, &m->read);
      case 2: return SetU64(wt, v, &m->hlc);
      case 3: return SetStr(wt, v, &m->device_id);
      default: return Field::kUnknown;
    }
  });
}

std::string Enc(const ReadingListProgress& m) {
  Writer w;
  w.U32(1, m.permille);
  w.U64(2, m.hlc);
  w.Str(3, m.device_id);
  w.Raw(m.unknown);
  return w.Take();
}
bool Dec(std::string_view d, ReadingListProgress* m, int depth) {
  return ParseFields(d, depth, &m->unknown, [&](int f, int wt, const Value& v) {
    switch (f) {
      case 1: return SetU32(wt, v, &m->permille);
      case 2: return SetU64(wt, v, &m->hlc);
      case 3: return SetStr(wt, v, &m->device_id);
      default: return Field::kUnknown;
    }
  });
}

std::string Enc(const ReadingListItem& m) {
  Writer w;
  w.Str(1, m.item_id);
  if (m.url) w.Bytes(2, Enc(*m.url));
  if (m.info) w.Bytes(3, Enc(*m.info));
  if (m.state) w.Bytes(4, Enc(*m.state));
  if (m.progress) w.Bytes(5, Enc(*m.progress));
  w.U64(6, m.deleted_hlc);
  w.Str(7, m.deleted_device);
  w.Raw(m.unknown);
  return w.Take();
}
bool Dec(std::string_view d, ReadingListItem* m, int depth) {
  return ParseFields(d, depth, &m->unknown, [&](int f, int wt, const Value& v) {
    switch (f) {
      case 1: return SetStr(wt, v, &m->item_id);
      case 2: return SetMsg(wt, v, &m->url, depth, [](std::string_view b, LwwString* o, int dd) { return Dec(b, o, dd); });
      case 3: return SetMsg(wt, v, &m->info, depth, [](std::string_view b, ReadingListInfo* o, int dd) { return Dec(b, o, dd); });
      case 4: return SetMsg(wt, v, &m->state, depth, [](std::string_view b, ReadingListState* o, int dd) { return Dec(b, o, dd); });
      case 5: return SetMsg(wt, v, &m->progress, depth, [](std::string_view b, ReadingListProgress* o, int dd) { return Dec(b, o, dd); });
      case 6: return SetU64(wt, v, &m->deleted_hlc);
      case 7: return SetStr(wt, v, &m->deleted_device);
      default: return Field::kUnknown;
    }
  });
}

std::string Enc(const ClipboardItem& m) {
  Writer w;
  w.Str(1, m.item_id);
  w.U32(2, m.part);
  w.U32(3, m.kind);
  w.Str(4, m.data);
  w.U32(5, m.parts);
  w.U64(6, m.size);
  w.Str(7, m.digest);
  w.Str(8, m.mime);
  w.U32(9, m.width);
  w.U32(10, m.height);
  w.Str(11, m.title);
  w.I64(12, m.created_ms);
  w.Str(13, m.device_name);
  w.Str(14, m.platform);
  w.Raw(m.unknown);
  return w.Take();
}
bool Dec(std::string_view d, ClipboardItem* m, int depth) {
  return ParseFields(d, depth, &m->unknown, [&](int f, int wt, const Value& v) {
    switch (f) {
      case 1: return SetStr(wt, v, &m->item_id);
      case 2: return SetU32(wt, v, &m->part);
      case 3: return SetU32(wt, v, &m->kind);
      case 4: return SetStr(wt, v, &m->data);
      case 5: return SetU32(wt, v, &m->parts);
      case 6: return SetU64(wt, v, &m->size);
      case 7: return SetStr(wt, v, &m->digest);
      case 8: return SetStr(wt, v, &m->mime);
      case 9: return SetU32(wt, v, &m->width);
      case 10: return SetU32(wt, v, &m->height);
      case 11: return SetStr(wt, v, &m->title);
      case 12: return SetI64(wt, v, &m->created_ms);
      case 13: return SetStr(wt, v, &m->device_name);
      case 14: return SetStr(wt, v, &m->platform);
      default: return Field::kUnknown;
    }
  });
}

std::string Enc(const AmbientItem& m) {
  Writer w;
  w.Str(1, m.item_id);
  w.U32(2, m.kind);
  w.Str(3, m.name);
  w.Str(4, m.spec);
  w.Str(5, m.video_id);
  w.Str(6, m.title);
  w.U64(7, m.duration_ms);
  w.Str(8, m.options);
  w.Str(9, m.thumb);
  w.I64(10, m.created_ms);
  w.Str(11, m.value);
  w.Raw(m.unknown);
  return w.Take();
}
bool Dec(std::string_view d, AmbientItem* m, int depth) {
  return ParseFields(d, depth, &m->unknown, [&](int f, int wt, const Value& v) {
    switch (f) {
      case 1: return SetStr(wt, v, &m->item_id);
      case 2: return SetU32(wt, v, &m->kind);
      case 3: return SetStr(wt, v, &m->name);
      case 4: return SetStr(wt, v, &m->spec);
      case 5: return SetStr(wt, v, &m->video_id);
      case 6: return SetStr(wt, v, &m->title);
      case 7: return SetU64(wt, v, &m->duration_ms);
      case 8: return SetStr(wt, v, &m->options);
      case 9: return SetStr(wt, v, &m->thumb);
      case 10: return SetI64(wt, v, &m->created_ms);
      case 11: return SetStr(wt, v, &m->value);
      default: return Field::kUnknown;
    }
  });
}

std::string Enc(const SpaceItem& m) {
  Writer w;
  w.Str(1, m.space_id);
  w.Str(2, m.name);
  w.Str(3, m.icon);
  w.Str(4, m.color);
  w.I64(5, m.order);
  w.Raw(m.unknown);
  return w.Take();
}
bool Dec(std::string_view d, SpaceItem* m, int depth) {
  return ParseFields(d, depth, &m->unknown, [&](int f, int wt, const Value& v) {
    switch (f) {
      case 1: return SetStr(wt, v, &m->space_id);
      case 2: return SetStr(wt, v, &m->name);
      case 3: return SetStr(wt, v, &m->icon);
      case 4: return SetStr(wt, v, &m->color);
      case 5: return SetI64(wt, v, &m->order);
      default: return Field::kUnknown;
    }
  });
}

// A oneof member: a different member set before is cleared first.
template <typename T, typename DecodeFn>
Field SetBody(PlainRecord* r, std::optional<T>* member, int wt, const Value& v, DecodeFn decode) {
  if (wt != kLen) return Field::kUnknown;
  if (!member->has_value()) {
    r->ClearBody();
    member->emplace();
  }
  return decode(v.bytes, &**member, 1) ? Field::kConsumed : Field::kError;
}

}  // namespace

void PlainRecord::ClearBody() {
  bookmark.reset();
  history.reset();
  history_delete.reset();
  tabs.reset();
  setting.reset();
  send_tab.reset();
  password.reset();
  profile.reset();
  shared_group.reset();
  reading_list.reset();
  clipboard.reset();
  ambient.reset();
  space.reset();
}

std::string EncodeToString(const PlainRecord& m) {
  Writer w;
  w.U32(1, m.schema);
  w.Bool(2, m.deleted);
  w.U64(3, m.hlc);
  w.Str(4, m.device_id);
  if (m.bookmark) w.Bytes(10, Enc(*m.bookmark));
  if (m.history) w.Bytes(11, Enc(*m.history));
  if (m.history_delete) w.Bytes(12, Enc(*m.history_delete));
  if (m.tabs) w.Bytes(13, Enc(*m.tabs));
  if (m.setting) w.Bytes(14, Enc(*m.setting));
  if (m.send_tab) w.Bytes(15, Enc(*m.send_tab));
  if (m.password) w.Bytes(16, Enc(*m.password));
  if (m.profile) w.Bytes(17, Enc(*m.profile));
  if (m.shared_group) w.Bytes(18, Enc(*m.shared_group));
  if (m.reading_list) w.Bytes(19, Enc(*m.reading_list));
  if (m.clipboard) w.Bytes(20, Enc(*m.clipboard));
  if (m.ambient) w.Bytes(21, Enc(*m.ambient));
  if (m.space) w.Bytes(22, Enc(*m.space));
  w.Raw(m.unknown);
  return w.Take();
}

Bytes Encode(const PlainRecord& record) {
  const std::string s = EncodeToString(record);
  return Bytes(s.begin(), s.end());
}

bool Decode(std::string_view data, PlainRecord* out) {
  *out = PlainRecord();
  PlainRecord* r = out;
  return ParseFields(data, 0, &r->unknown, [&](int f, int wt, const Value& v) {
    switch (f) {
      case 1: return SetU32(wt, v, &r->schema);
      case 2: return SetBool(wt, v, &r->deleted);
      case 3: return SetU64(wt, v, &r->hlc);
      case 4: return SetStr(wt, v, &r->device_id);
      case 10: return SetBody(r, &r->bookmark, wt, v, [](std::string_view b, Bookmark* o, int d) { return Dec(b, o, d); });
      case 11: return SetBody(r, &r->history, wt, v, [](std::string_view b, HistoryPage* o, int d) { return Dec(b, o, d); });
      case 12: return SetBody(r, &r->history_delete, wt, v, [](std::string_view b, HistoryDeleteRule* o, int d) { return Dec(b, o, d); });
      case 13: return SetBody(r, &r->tabs, wt, v, [](std::string_view b, DeviceTabs* o, int d) { return Dec(b, o, d); });
      case 14: return SetBody(r, &r->setting, wt, v, [](std::string_view b, Setting* o, int d) { return Dec(b, o, d); });
      case 15: return SetBody(r, &r->send_tab, wt, v, [](std::string_view b, SendTab* o, int d) { return Dec(b, o, d); });
      case 16: return SetBody(r, &r->password, wt, v, [](std::string_view b, PasswordEntry* o, int d) { return Dec(b, o, d); });
      case 17: return SetBody(r, &r->profile, wt, v, [](std::string_view b, SyncProfile* o, int d) { return Dec(b, o, d); });
      case 18: return SetBody(r, &r->shared_group, wt, v, [](std::string_view b, SharedGroupItem* o, int d) { return Dec(b, o, d); });
      case 19: return SetBody(r, &r->reading_list, wt, v, [](std::string_view b, ReadingListItem* o, int d) { return Dec(b, o, d); });
      case 20: return SetBody(r, &r->clipboard, wt, v, [](std::string_view b, ClipboardItem* o, int d) { return Dec(b, o, d); });
      case 21: return SetBody(r, &r->ambient, wt, v, [](std::string_view b, AmbientItem* o, int d) { return Dec(b, o, d); });
      case 22: return SetBody(r, &r->space, wt, v, [](std::string_view b, SpaceItem* o, int d) { return Dec(b, o, d); });
      default: return Field::kUnknown;
    }
  });
}

bool Decode(const Bytes& data, PlainRecord* out) {
  return Decode(std::string_view(reinterpret_cast<const char*>(data.data()), data.size()), out);
}

std::string EncodeLww(const LwwString& v) { return Enc(v); }
bool DecodeLww(std::string_view data, LwwString* out) {
  *out = LwwString();
  return Dec(data, out, 0);
}

}  // namespace veyra::sync::pb
