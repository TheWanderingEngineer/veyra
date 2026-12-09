// Covers: REL-011

#include "app/features/reliability/core/minidump_info.h"

#include <cstdio>
#include <cstring>

namespace veyra::reliability {

namespace {

constexpr uint32_t kSignature = 0x504d444d;  // "MDMP"
constexpr uint32_t kModuleListStream = 4;
constexpr uint32_t kExceptionStream = 6;
constexpr uint32_t kSystemInfoStream = 7;
constexpr uint32_t kMiscInfoStream = 15;
constexpr uint32_t kCrashpadInfoStream = 0x43500001;
constexpr uint32_t kCodeViewRsds = 0x53445352;  // "RSDS"
constexpr size_t kModuleSize = 108;             // MINIDUMP_MODULE (packed).
constexpr uint32_t kMaxItems = 4096;            // Modules, annotations: plenty.
constexpr uint16_t kAnnotationString = 1;       // crashpad::Annotation::Type::kString

// Bounds-checked little-endian reads from the whole dump.
class Reader {
 public:
  explicit Reader(std::string_view data) : d_(data) {}
  bool Fits(uint64_t offset, uint64_t size) const {
    return offset <= d_.size() && size <= d_.size() - offset;
  }
  uint16_t U16(uint64_t at, bool* ok) const { return static_cast<uint16_t>(Get(at, 2, ok)); }
  uint32_t U32(uint64_t at, bool* ok) const { return static_cast<uint32_t>(Get(at, 4, ok)); }
  uint64_t U64(uint64_t at, bool* ok) const { return Get(at, 8, ok); }
  std::string_view Bytes(uint64_t at, uint64_t size) const {
    return Fits(at, size) ? d_.substr(static_cast<size_t>(at), static_cast<size_t>(size))
                          : std::string_view();
  }
  // MINIDUMP_STRING: byte length, then UTF-16LE.
  std::string Utf16String(uint32_t rva) const {
    bool ok = true;
    const uint32_t bytes = U32(rva, &ok);
    if (!ok || bytes > 64 * 1024 || !Fits(uint64_t{rva} + 4, bytes)) return {};
    std::string out;
    for (uint32_t i = 0; i + 1 < bytes; i += 2) {
      uint32_t c = static_cast<uint8_t>(d_[rva + 4 + i]) |
                   (static_cast<uint32_t>(static_cast<uint8_t>(d_[rva + 4 + i + 1])) << 8);
      if (c >= 0xD800 && c <= 0xDBFF && i + 3 < bytes) {  // Surrogate pair.
        const uint32_t lo = static_cast<uint8_t>(d_[rva + 6 + i]) |
                            (static_cast<uint32_t>(static_cast<uint8_t>(d_[rva + 7 + i])) << 8);
        if (lo >= 0xDC00 && lo <= 0xDFFF) {
          c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00);
          i += 2;
        }
      }
      AppendUtf8(&out, c);
    }
    return out;
  }
  // MinidumpUTF8String / MinidumpByteArray: length, then bytes.
  std::string Utf8String(uint32_t rva) const {
    bool ok = true;
    const uint32_t bytes = U32(rva, &ok);
    if (!ok || bytes > 64 * 1024) return {};
    std::string s(Bytes(uint64_t{rva} + 4, bytes));
    while (!s.empty() && s.back() == '\0') s.pop_back();
    return s;
  }

 private:
  uint64_t Get(uint64_t at, int size, bool* ok) const {
    if (!Fits(at, static_cast<uint64_t>(size))) {
      *ok = false;
      return 0;
    }
    uint64_t v = 0;
    for (int i = size - 1; i >= 0; --i) {
      v = (v << 8) | static_cast<uint8_t>(d_[static_cast<size_t>(at) + i]);
    }
    return v;
  }
  static void AppendUtf8(std::string* out, uint32_t c) {
    if (c < 0x80) {
      out->push_back(static_cast<char>(c));
    } else if (c < 0x800) {
      out->push_back(static_cast<char>(0xC0 | (c >> 6)));
      out->push_back(static_cast<char>(0x80 | (c & 0x3F)));
    } else if (c < 0x10000) {
      out->push_back(static_cast<char>(0xE0 | (c >> 12)));
      out->push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
      out->push_back(static_cast<char>(0x80 | (c & 0x3F)));
    } else {
      out->push_back(static_cast<char>(0xF0 | (c >> 18)));
      out->push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3F)));
      out->push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
      out->push_back(static_cast<char>(0x80 | (c & 0x3F)));
    }
  }

  std::string_view d_;
};

std::string Hex(uint64_t v, int digits) {
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%0*llX", digits, static_cast<unsigned long long>(v));
  return buf;
}

std::string BaseName(const std::string& path) {
  const size_t slash = path.find_last_of("/\\");
  return slash == std::string::npos ? path : path.substr(slash + 1);
}

void ReadModules(const Reader& r, uint32_t rva, uint32_t size, MinidumpInfo* out) {
  bool ok = true;
  const uint32_t count = r.U32(rva, &ok);
  if (!ok || count > kMaxItems || !r.Fits(uint64_t{rva} + 4, uint64_t{count} * kModuleSize)) return;
  (void)size;
  for (uint32_t i = 0; i < count; ++i) {
    const uint64_t m = uint64_t{rva} + 4 + uint64_t{i} * kModuleSize;
    MinidumpModule mod;
    mod.base = r.U64(m, &ok);
    mod.size = r.U32(m + 8, &ok);
    mod.path = r.Utf16String(r.U32(m + 20, &ok));
    // VS_FIXEDFILEINFO is 52 bytes at +24; CvRecord location at +76.
    const uint32_t cv_size = r.U32(m + 76, &ok);
    const uint32_t cv_rva = r.U32(m + 80, &ok);
    if (ok && cv_size >= 24 && r.Fits(cv_rva, cv_size) && r.U32(cv_rva, &ok) == kCodeViewRsds) {
      // GUID {Data1 u32, Data2 u16, Data3 u16, Data4[8]}, then Age u32 and the name.
      std::string id = Hex(r.U32(cv_rva + 4, &ok), 8) + Hex(r.U16(cv_rva + 8, &ok), 4) +
                       Hex(r.U16(cv_rva + 10, &ok), 4);
      for (int b = 0; b < 8; ++b) id += Hex(static_cast<uint8_t>(r.Bytes(cv_rva + 12 + b, 1)[0]), 2);
      char age[16];
      std::snprintf(age, sizeof(age), "%X", r.U32(cv_rva + 20, &ok));
      mod.debug_id = id + age;
      std::string name(r.Bytes(uint64_t{cv_rva} + 24, cv_size - 24));
      while (!name.empty() && name.back() == '\0') name.pop_back();
      mod.debug_file = BaseName(name);
    }
    if (!ok) break;
    out->modules.push_back(std::move(mod));
  }
}

// MinidumpSimpleStringDictionary: count, then {key rva, value rva}.
void ReadDictionary(const Reader& r, uint32_t size, uint32_t rva,
                    std::map<std::string, std::string>* out) {
  bool ok = true;
  if (size < 4) return;
  const uint32_t count = r.U32(rva, &ok);
  if (!ok || count > kMaxItems || !r.Fits(uint64_t{rva} + 4, uint64_t{count} * 8)) return;
  for (uint32_t i = 0; i < count; ++i) {
    const uint64_t e = uint64_t{rva} + 4 + uint64_t{i} * 8;
    std::string key = r.Utf8String(r.U32(e, &ok));
    std::string value = r.Utf8String(r.U32(e + 4, &ok));
    if (ok && !key.empty()) out->emplace(std::move(key), std::move(value));
  }
}

// MinidumpAnnotationList: count, then {name rva, type u16, reserved u16, value rva}.
void ReadAnnotationObjects(const Reader& r, uint32_t size, uint32_t rva,
                           std::map<std::string, std::string>* out) {
  bool ok = true;
  if (size < 4) return;
  const uint32_t count = r.U32(rva, &ok);
  if (!ok || count > kMaxItems || !r.Fits(uint64_t{rva} + 4, uint64_t{count} * 12)) return;
  for (uint32_t i = 0; i < count; ++i) {
    const uint64_t e = uint64_t{rva} + 4 + uint64_t{i} * 12;
    if (r.U16(e + 4, &ok) != kAnnotationString) continue;
    std::string key = r.Utf8String(r.U32(e, &ok));
    std::string value = r.Utf8String(r.U32(e + 8, &ok));
    if (ok && !key.empty()) out->emplace(std::move(key), std::move(value));
  }
}

void ReadCrashpadInfo(const Reader& r, uint32_t rva, uint32_t size, MinidumpInfo* out) {
  bool ok = true;
  // version u32, report_id[16], client_id[16], simple_annotations {size, rva},
  // module_list {size, rva}.
  if (size < 52 || !r.Fits(rva, 52)) return;
  ReadDictionary(r, r.U32(rva + 36, &ok), r.U32(rva + 40, &ok), &out->annotations);
  const uint32_t list_size = r.U32(rva + 44, &ok);
  const uint32_t list_rva = r.U32(rva + 48, &ok);
  if (!ok || list_size < 4) return;
  const uint32_t count = r.U32(list_rva, &ok);
  if (!ok || count > kMaxItems || !r.Fits(uint64_t{list_rva} + 4, uint64_t{count} * 12)) return;
  for (uint32_t i = 0; i < count; ++i) {
    // {minidump_module_list_index, location {size, rva}}.
    const uint64_t link = uint64_t{list_rva} + 4 + uint64_t{i} * 12;
    const uint32_t info_size = r.U32(link + 4, &ok);
    const uint32_t info = r.U32(link + 8, &ok);
    // MinidumpModuleCrashpadInfo: version, list_annotations {size, rva},
    // simple_annotations {size, rva}, annotation_objects {size, rva}.
    if (!ok || info_size < 20 || !r.Fits(info, info_size)) continue;
    ReadDictionary(r, r.U32(info + 12, &ok), r.U32(info + 16, &ok), &out->annotations);
    if (info_size >= 28) {
      ReadAnnotationObjects(r, r.U32(info + 20, &ok), r.U32(info + 24, &ok), &out->annotations);
    }
  }
}

void ReadSystemInfo(const Reader& r, uint32_t rva, uint32_t size, MinidumpInfo* out) {
  bool ok = true;
  if (size < 32 || !r.Fits(rva, 32)) return;
  const uint16_t arch = r.U16(rva, &ok);
  const uint32_t major = r.U32(rva + 8, &ok);
  const uint32_t minor = r.U32(rva + 12, &ok);
  const uint32_t build = r.U32(rva + 16, &ok);
  const uint32_t platform = r.U32(rva + 20, &ok);
  const std::string csd = r.Utf16String(r.U32(rva + 24, &ok));
  if (!ok) return;
  switch (arch) {
    case 0: out->cpu = "x86"; break;
    case 5: out->cpu = "arm"; break;
    case 9: out->cpu = "x86-64"; break;
    case 12: case 0x8003: out->cpu = "arm64"; break;
    default: out->cpu = "cpu " + std::to_string(arch); break;
  }
  const std::string version =
      std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(build);
  switch (platform) {
    case 2: out->os = "Windows " + version; break;
    case 0x8101: out->os = "macOS " + version; break;
    case 0x8201: out->os = "Linux " + version; break;
    default: out->os = "OS " + std::to_string(platform) + " " + version; break;
  }
  if (!csd.empty()) out->os += " (" + csd + ")";
}

}  // namespace

bool ParseMinidump(std::string_view data, MinidumpInfo* out) {
  *out = MinidumpInfo();
  Reader r(data);
  bool ok = true;
  if (r.U32(0, &ok) != kSignature || !ok || !r.Fits(0, 32)) return false;
  const uint32_t streams = r.U32(8, &ok);
  const uint32_t dir = r.U32(12, &ok);
  out->time_ms = int64_t{r.U32(20, &ok)} * 1000;
  if (!ok || streams > kMaxItems || !r.Fits(dir, uint64_t{streams} * 12)) return false;
  for (uint32_t i = 0; i < streams; ++i) {
    const uint64_t e = uint64_t{dir} + uint64_t{i} * 12;
    const uint32_t type = r.U32(e, &ok);
    const uint32_t size = r.U32(e + 4, &ok);
    const uint32_t rva = r.U32(e + 8, &ok);
    if (!ok || !r.Fits(rva, size)) continue;
    switch (type) {
      case kModuleListStream:
        ReadModules(r, rva, size, out);
        break;
      case kExceptionStream:
        // ThreadId, alignment, MINIDUMP_EXCEPTION {code, flags, record u64, address u64, ...}.
        if (size >= 32) {
          out->has_exception = true;
          out->exception_code = r.U32(rva + 8, &ok);
          out->exception_address = r.U64(rva + 24, &ok);
        }
        break;
      case kSystemInfoStream:
        ReadSystemInfo(r, rva, size, out);
        break;
      case kMiscInfoStream:
        if (size >= 12 && (r.U32(rva + 4, &ok) & 1)) out->pid = r.U32(rva + 8, &ok);
        break;
      case kCrashpadInfoStream:
        ReadCrashpadInfo(r, rva, size, out);
        break;
      default:
        break;
    }
  }
  if (auto it = out->annotations.find("ptype"); it != out->annotations.end()) {
    out->process_type = it->second;
  }
  return true;
}

std::string ProcessTypeLabel(std::string_view ptype) {
  if (ptype == "browser") return "Veyra itself";
  if (ptype == "renderer") return "A page";
  if (ptype == "gpu-process") return "Graphics (GPU)";
  if (ptype == "utility") return "A helper process";
  if (ptype == "crashpad-handler") return "The crash reporter";
  if (ptype.empty()) return "A Veyra process";
  return "A helper process (" + std::string(ptype) + ")";
}

bool IsBrowserProcessType(std::string_view ptype) { return ptype == "browser"; }

}  // namespace veyra::reliability
