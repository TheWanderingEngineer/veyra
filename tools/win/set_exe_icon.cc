// Build-time tool: replaces the main icon of a Windows executable with an icon
// group built from PNG files (PNG-compressed icon entries, Windows Vista+).
// Used to brand veyra.exe (CEF's bootstrap.exe, which is unsigned) with the
// Fold mark (THM-012).
//
// With --version-info it also replaces the version resource (LIC-002):
// bootstrap.exe says "CEF Bootstrap Application", which Task Manager,
// Explorer's Details tab and Windows error dialogs show as the app's name.
//
// Usage: veyra_set_icon <exe> [--version-info <a.b.c> <description>
//                              <original file name>] <png> [<png> ...]

#ifndef UNICODE
#define UNICODE  // RT_ICON / RT_GROUP_ICON as wide resource types.
#endif
#include <windows.h>
#include <winver.h>  // VS_FIXEDFILEINFO

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {

#pragma pack(push, 2)
struct GroupIconDir {
  WORD reserved;
  WORD type;
  WORD count;
};
struct GroupIconEntry {
  BYTE width;
  BYTE height;
  BYTE color_count;
  BYTE reserved;
  WORD planes;
  WORD bit_count;
  DWORD bytes_in_res;
  WORD id;
};
#pragma pack(pop)

struct Png {
  std::vector<unsigned char> data;
  uint32_t width = 0;
  uint32_t height = 0;
};

bool ReadPng(const char* path, Png& png) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  png.data.assign(std::istreambuf_iterator<char>(in), {});
  static const unsigned char kSig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  if (png.data.size() < 24 || memcmp(png.data.data(), kSig, 8) != 0) return false;
  auto be32 = [&](size_t o) {
    return (uint32_t(png.data[o]) << 24) | (uint32_t(png.data[o + 1]) << 16) |
           (uint32_t(png.data[o + 2]) << 8) | uint32_t(png.data[o + 3]);
  };
  png.width = be32(16);
  png.height = be32(20);
  return png.width > 0 && png.width <= 256 && png.height > 0 && png.height <= 256;
}

// ------------------------------------------------------------ version info

struct VersionInfo {
  WORD parts[4] = {0, 0, 0, 0};
  std::wstring version;       // "0.1.0.0"
  std::wstring description;   // FileDescription (Task Manager's name)
  std::wstring original;      // OriginalFilename
};

std::wstring Widen(const char* s) {
  const int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
  std::wstring out(n > 0 ? n - 1 : 0, L'\0');
  if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s, -1, &out[0], n);
  return out;
}

bool ParseVersion(const char* text, VersionInfo& info) {
  int count = 0;
  const char* p = text;
  while (*p && count < 4) {
    char* end = nullptr;
    const unsigned long v = std::strtoul(p, &end, 10);
    if (end == p || v > 0xFFFF) return false;
    info.parts[count++] = static_cast<WORD>(v);
    p = end;
    if (*p == '.') ++p;
    else if (*p) return false;
  }
  if (count == 0 || *p) return false;
  info.version.clear();
  for (int i = 0; i < 4; ++i) {
    info.version += (i ? L"." : L"") + std::to_wstring(info.parts[i]);
  }
  return true;
}

void PutWord(std::vector<BYTE>& b, WORD w) {
  b.push_back(static_cast<BYTE>(w & 0xFF));
  b.push_back(static_cast<BYTE>(w >> 8));
}

void Align4(std::vector<BYTE>& b) {
  while (b.size() % 4) b.push_back(0);
}

void SetLength(std::vector<BYTE>& b) {
  b[0] = static_cast<BYTE>(b.size() & 0xFF);
  b[1] = static_cast<BYTE>(b.size() >> 8);
}

// One block of a version resource: wLength, wValueLength, wType, the
// NUL-terminated key, padding and the value; AddChild appends children.
std::vector<BYTE> Block(const wchar_t* key, const BYTE* value, size_t value_bytes,
                        WORD value_length, WORD type) {
  std::vector<BYTE> b;
  PutWord(b, 0);  // wLength, set by SetLength.
  PutWord(b, value_length);
  PutWord(b, type);
  for (const wchar_t* c = key; *c; ++c) PutWord(b, static_cast<WORD>(*c));
  PutWord(b, 0);
  Align4(b);
  for (size_t i = 0; i < value_bytes; ++i) b.push_back(value[i]);
  SetLength(b);
  return b;
}

// Each child starts 32-bit aligned; the parent's length includes it.
void AddChild(std::vector<BYTE>& parent, const std::vector<BYTE>& child) {
  Align4(parent);
  for (BYTE c : child) parent.push_back(c);
  SetLength(parent);
}

void AddString(std::vector<BYTE>& table, const wchar_t* key, const std::wstring& text) {
  std::vector<BYTE> value;
  for (wchar_t c : text) PutWord(value, static_cast<WORD>(c));
  PutWord(value, 0);
  AddChild(table, Block(key, value.data(), value.size(), static_cast<WORD>(text.size() + 1), 1));
}

std::vector<BYTE> BuildVersionResource(const VersionInfo& info) {
  VS_FIXEDFILEINFO fixed = {};
  fixed.dwSignature = VS_FFI_SIGNATURE;
  fixed.dwStrucVersion = VS_FFI_STRUCVERSION;
  fixed.dwFileVersionMS = MAKELONG(info.parts[1], info.parts[0]);
  fixed.dwFileVersionLS = MAKELONG(info.parts[3], info.parts[2]);
  fixed.dwProductVersionMS = fixed.dwFileVersionMS;
  fixed.dwProductVersionLS = fixed.dwFileVersionLS;
  fixed.dwFileFlagsMask = VS_FFI_FILEFLAGSMASK;
  fixed.dwFileOS = VOS_NT_WINDOWS32;
  fixed.dwFileType = VFT_APP;
  std::wstring internal = info.original;
  const size_t dot = internal.rfind(L'.');
  if (dot != std::wstring::npos) internal.resize(dot);
  // U.S. English, Unicode (code page 1200).
  std::vector<BYTE> table = Block(L"040904B0", nullptr, 0, 0, 1);
  AddString(table, L"CompanyName", L"Veyra");
  AddString(table, L"FileDescription", info.description);
  AddString(table, L"FileVersion", info.version);
  AddString(table, L"InternalName", internal);
  AddString(table, L"LegalCopyright",
            L"Copyright (C) Veyra contributors. Includes Chromium and CEF "
            L"(see THIRD_PARTY_NOTICES).");
  AddString(table, L"OriginalFilename", info.original);
  AddString(table, L"ProductName", L"Veyra");
  AddString(table, L"ProductVersion", info.version);
  std::vector<BYTE> string_file_info = Block(L"StringFileInfo", nullptr, 0, 0, 1);
  AddChild(string_file_info, table);

  std::vector<BYTE> translation;
  PutWord(translation, 0x0409);
  PutWord(translation, 1200);
  std::vector<BYTE> var_file_info = Block(L"VarFileInfo", nullptr, 0, 0, 1);
  AddChild(var_file_info, Block(L"Translation", translation.data(), translation.size(), 4, 0));

  std::vector<BYTE> root = Block(L"VS_VERSION_INFO", reinterpret_cast<const BYTE*>(&fixed),
                                 sizeof(fixed), static_cast<WORD>(sizeof(fixed)), 0);
  AddChild(root, string_file_info);
  AddChild(root, var_file_info);
  return root;
}

BOOL CALLBACK CollectLanguage(HMODULE, LPCWSTR, LPCWSTR, WORD lang, LONG_PTR param) {
  reinterpret_cast<std::vector<WORD>*>(param)->push_back(lang);
  return TRUE;
}

BOOL CALLBACK FirstGroupName(HMODULE, LPCWSTR, LPWSTR name, LONG_PTR param) {
  auto* out = reinterpret_cast<std::wstring*>(param);
  if (IS_INTRESOURCE(name)) {
    *out = L"#" + std::to_wstring(reinterpret_cast<ULONG_PTR>(name));
  } else {
    *out = name;
  }
  return FALSE;  // Stop after the first (main) icon group.
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) {
    std::fprintf(stderr,
                 "usage: %s <exe> [--version-info <a.b.c> <description> <original name>] "
                 "<png> [<png> ...]\n",
                 argv[0]);
    return 2;
  }
  const char* exe = argv[1];
  int first_png = 2;
  bool set_version = false;
  VersionInfo version;
  if (std::string(argv[2]) == "--version-info") {
    if (argc < 7 || !ParseVersion(argv[3], version)) {
      std::fprintf(stderr, "--version-info needs <a.b.c[.d]> <description> <original name>\n");
      return 2;
    }
    version.description = Widen(argv[4]);
    version.original = Widen(argv[5]);
    set_version = true;
    first_png = 6;
  }

  std::vector<Png> pngs;
  for (int i = first_png; i < argc; ++i) {
    Png png;
    if (!ReadPng(argv[i], png)) {
      std::fprintf(stderr, "invalid PNG (max 256x256): %s\n", argv[i]);
      return 1;
    }
    pngs.push_back(std::move(png));
  }

  // Find the existing main icon group so Explorer and the taskbar pick ours.
  std::wstring group_name = L"#1";
  // Languages of the existing version resource (VS_VERSION_INFO is id 1).
  std::vector<WORD> version_langs;
  if (HMODULE mod = LoadLibraryExA(exe, nullptr, LOAD_LIBRARY_AS_DATAFILE)) {
    EnumResourceNamesW(mod, RT_GROUP_ICON, FirstGroupName,
                       reinterpret_cast<LONG_PTR>(&group_name));
    EnumResourceLanguagesW(mod, RT_VERSION, MAKEINTRESOURCEW(1), CollectLanguage,
                           reinterpret_cast<LONG_PTR>(&version_langs));
    FreeLibrary(mod);
  }
  LPCWSTR group_id =
      group_name[0] == L'#'
          ? MAKEINTRESOURCEW(std::stoi(group_name.substr(1)))
          : group_name.c_str();

  HANDLE update = BeginUpdateResourceA(exe, FALSE);
  if (!update) {
    std::fprintf(stderr, "BeginUpdateResource failed: %lu\n", GetLastError());
    return 1;
  }

  constexpr WORD kFirstIconId = 4000;  // Clear of existing icon ids.
  std::vector<unsigned char> group(sizeof(GroupIconDir) +
                                   pngs.size() * sizeof(GroupIconEntry));
  auto* dir = reinterpret_cast<GroupIconDir*>(group.data());
  dir->reserved = 0;
  dir->type = 1;
  dir->count = static_cast<WORD>(pngs.size());
  auto* entries = reinterpret_cast<GroupIconEntry*>(dir + 1);

  for (size_t i = 0; i < pngs.size(); ++i) {
    const WORD id = static_cast<WORD>(kFirstIconId + i);
    if (!UpdateResourceW(update, RT_ICON, MAKEINTRESOURCEW(id),
                         MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL),
                         pngs[i].data.data(),
                         static_cast<DWORD>(pngs[i].data.size()))) {
      std::fprintf(stderr, "UpdateResource(RT_ICON) failed: %lu\n", GetLastError());
      EndUpdateResourceW(update, TRUE);
      return 1;
    }
    GroupIconEntry& e = entries[i];
    e.width = static_cast<BYTE>(pngs[i].width == 256 ? 0 : pngs[i].width);
    e.height = static_cast<BYTE>(pngs[i].height == 256 ? 0 : pngs[i].height);
    e.color_count = 0;
    e.reserved = 0;
    e.planes = 1;
    e.bit_count = 32;
    e.bytes_in_res = static_cast<DWORD>(pngs[i].data.size());
    e.id = id;
  }

  // Replace the group in every language it may exist in: write neutral and
  // US-English variants (bootstrap.exe uses the latter).
  for (WORD lang : {static_cast<WORD>(MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL)),
                    static_cast<WORD>(MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US))}) {
    if (!UpdateResourceW(update, RT_GROUP_ICON, group_id, lang, group.data(),
                         static_cast<DWORD>(group.size()))) {
      std::fprintf(stderr, "UpdateResource(RT_GROUP_ICON) failed: %lu\n",
                   GetLastError());
      EndUpdateResourceW(update, TRUE);
      return 1;
    }
  }
  if (set_version) {
    constexpr WORD kEnglishUs = MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US);
    // One version resource only: other languages' copies are removed.
    for (WORD lang : version_langs) {
      if (lang != kEnglishUs) {
        UpdateResourceW(update, RT_VERSION, MAKEINTRESOURCEW(1), lang, nullptr, 0);
      }
    }
    std::vector<BYTE> resource = BuildVersionResource(version);
    if (!UpdateResourceW(update, RT_VERSION, MAKEINTRESOURCEW(1), kEnglishUs, resource.data(),
                         static_cast<DWORD>(resource.size()))) {
      std::fprintf(stderr, "UpdateResource(RT_VERSION) failed: %lu\n", GetLastError());
      EndUpdateResourceW(update, TRUE);
      return 1;
    }
  }
  if (!EndUpdateResourceW(update, FALSE)) {
    std::fprintf(stderr, "EndUpdateResource failed: %lu\n", GetLastError());
    return 1;
  }
  std::printf("Set %zu icon image(s) on %s\n", pngs.size(), exe);
  return 0;
}
