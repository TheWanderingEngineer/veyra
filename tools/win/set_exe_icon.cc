// Build-time tool: replaces the main icon of a Windows executable with an icon
// group built from PNG files (PNG-compressed icon entries, Windows Vista+).
// Used to brand veyra.exe (CEF's bootstrap.exe, which is unsigned) with the
// Fold mark (THM-012).
//
// Usage: veyra_set_icon <exe> <png> [<png> ...]

#ifndef UNICODE
#define UNICODE  // RT_ICON / RT_GROUP_ICON as wide resource types.
#endif
#include <windows.h>

#include <cstdint>
#include <cstdio>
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
    std::fprintf(stderr, "usage: %s <exe> <png> [<png> ...]\n", argv[0]);
    return 2;
  }
  const char* exe = argv[1];

  std::vector<Png> pngs;
  for (int i = 2; i < argc; ++i) {
    Png png;
    if (!ReadPng(argv[i], png)) {
      std::fprintf(stderr, "invalid PNG (max 256x256): %s\n", argv[i]);
      return 1;
    }
    pngs.push_back(std::move(png));
  }

  // Find the existing main icon group so Explorer and the taskbar pick ours.
  std::wstring group_name = L"#1";
  if (HMODULE mod = LoadLibraryExA(exe, nullptr, LOAD_LIBRARY_AS_DATAFILE)) {
    EnumResourceNamesW(mod, RT_GROUP_ICON, FirstGroupName,
                       reinterpret_cast<LONG_PTR>(&group_name));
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
  if (!EndUpdateResourceW(update, FALSE)) {
    std::fprintf(stderr, "EndUpdateResource failed: %lu\n", GetLastError());
    return 1;
  }
  std::printf("Set %zu icon image(s) on %s\n", pngs.size(), exe);
  return 0;
}
