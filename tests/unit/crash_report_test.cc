// Covers: REL-011 (crash reports: minidump reading, zip writing, redacted
// log tail, report text, the seen marker)

#include "app/features/reliability/core/crash_report.h"
#include "app/features/reliability/core/minidump_info.h"

#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::reliability {
namespace {

// A small minidump writer: streams are appended and the directory is
// patched in at the end.
class DumpBuilder {
 public:
  DumpBuilder() {
    U32(0x504d444d);  // MDMP
    U32(0xa793);
    U32(0);  // Stream count (patched).
    U32(32);  // Directory right after the header.
    U32(0);
    U32(1796736000);  // 2026-12-08 00:00:00 UTC
    U32(0);
    U32(0);
  }
  void Stream(uint32_t type, const std::string& body) { streams_.push_back({type, body}); }
  // Data placed after everything else; returns its offset (fixed later).
  std::string Finish() {
    const uint32_t count = static_cast<uint32_t>(streams_.size());
    Patch32(8, count);
    std::string dir;
    uint32_t at = static_cast<uint32_t>(d_.size() + count * 12);
    for (const auto& [type, body] : streams_) {
      Put32(&dir, type);
      Put32(&dir, static_cast<uint32_t>(body.size()));
      Put32(&dir, at);
      at += static_cast<uint32_t>(body.size());
    }
    std::string out = d_ + dir;
    for (const auto& s : streams_) out += s.second;
    return out;
  }
  // Offset where stream |index|'s body will start.
  uint32_t StreamOffset(size_t index, const std::vector<size_t>& sizes) const {
    uint32_t at = static_cast<uint32_t>(d_.size() + sizes.size() * 12);
    for (size_t i = 0; i < index; ++i) at += static_cast<uint32_t>(sizes[i]);
    return at;
  }
  static void Put16(std::string* s, uint32_t v) {
    s->push_back(static_cast<char>(v & 0xFF));
    s->push_back(static_cast<char>((v >> 8) & 0xFF));
  }
  static void Put32(std::string* s, uint32_t v) {
    Put16(s, v & 0xFFFF);
    Put16(s, v >> 16);
  }
  static void Put64(std::string* s, uint64_t v) {
    Put32(s, static_cast<uint32_t>(v));
    Put32(s, static_cast<uint32_t>(v >> 32));
  }

 private:
  void U32(uint32_t v) { Put32(&d_, v); }
  void Patch32(size_t at, uint32_t v) {
    std::string tmp;
    Put32(&tmp, v);
    d_.replace(at, 4, tmp);
  }
  std::string d_;
  std::vector<std::pair<uint32_t, std::string>> streams_;
};

// One stream holding everything (modules, strings, crashpad info), with
// offsets relative to |base| (where the stream lands in the file).
std::string Utf16(const std::string& ascii) {
  std::string s;
  DumpBuilder::Put32(&s, static_cast<uint32_t>(ascii.size() * 2));
  for (char c : ascii) DumpBuilder::Put16(&s, static_cast<uint8_t>(c));
  return s;
}
std::string Utf8(const std::string& text) {
  std::string s;
  DumpBuilder::Put32(&s, static_cast<uint32_t>(text.size()));
  return s + text;
}

std::string BuildDump(const std::string& ptype, bool as_annotation_object) {
  // Layout: [header 32][dir 5*12][sysinfo 56][misc 24][exception 168][modules][crashpad][data]
  const uint32_t header = 32 + 5 * 12;
  const uint32_t sys_at = header, misc_at = sys_at + 56, exc_at = misc_at + 24,
                 mods_at = exc_at + 168;
  const uint32_t mods_size = 4 + 108;
  const uint32_t cp_at = mods_at + mods_size;
  const uint32_t cp_size = 52;
  uint32_t data_at = cp_at + cp_size;
  std::string data;
  auto add = [&](const std::string& blob) {
    const uint32_t at = data_at + static_cast<uint32_t>(data.size());
    data += blob;
    return at;
  };
  const uint32_t name_rva = add(Utf16("C:\\Users\\someone\\AppData\\Local\\Veyra\\veyra.dll"));
  std::string cv;
  DumpBuilder::Put32(&cv, 0x53445352);
  DumpBuilder::Put32(&cv, 0x1234ABCD);
  DumpBuilder::Put16(&cv, 0x0102);
  DumpBuilder::Put16(&cv, 0x0304);
  for (int i = 0; i < 8; ++i) cv.push_back(static_cast<char>(0xA0 + i));
  DumpBuilder::Put32(&cv, 2);
  cv += "veyra.dll.pdb";
  cv.push_back('\0');
  const uint32_t cv_rva = add(cv);
  const uint32_t csd_rva = add(Utf16(""));
  const uint32_t k1 = add(Utf8("prod")), v1 = add(Utf8("Veyra"));
  const uint32_t k2 = add(Utf8("ptype")), v2 = add(Utf8(ptype));
  const uint32_t k3 = add(Utf8("url-chunk")), v3 = add(Utf8("https://secret.example/path?q=1"));
  // Process dictionary: prod (+ ptype unless it goes in an annotation object).
  std::string dict;
  DumpBuilder::Put32(&dict, as_annotation_object ? 1 : 2);
  DumpBuilder::Put32(&dict, k1);
  DumpBuilder::Put32(&dict, v1);
  if (!as_annotation_object) {
    DumpBuilder::Put32(&dict, k2);
    DumpBuilder::Put32(&dict, v2);
  }
  const uint32_t dict_rva = add(dict);
  // Module annotation objects: ptype (string) + url-chunk (string) + one non-string.
  std::string objs;
  const int n_objs = as_annotation_object ? 3 : 2;
  DumpBuilder::Put32(&objs, n_objs);
  if (as_annotation_object) {
    DumpBuilder::Put32(&objs, k2);
    DumpBuilder::Put16(&objs, 1);
    DumpBuilder::Put16(&objs, 0);
    DumpBuilder::Put32(&objs, v2);
  }
  DumpBuilder::Put32(&objs, k3);
  DumpBuilder::Put16(&objs, 1);
  DumpBuilder::Put16(&objs, 0);
  DumpBuilder::Put32(&objs, v3);
  DumpBuilder::Put32(&objs, k1);
  DumpBuilder::Put16(&objs, 0x8001);  // User type: skipped.
  DumpBuilder::Put16(&objs, 0);
  DumpBuilder::Put32(&objs, v1);
  const uint32_t objs_rva = add(objs);
  std::string minfo;  // MinidumpModuleCrashpadInfo
  DumpBuilder::Put32(&minfo, 1);
  DumpBuilder::Put64(&minfo, 0);  // list_annotations
  DumpBuilder::Put64(&minfo, 0);  // simple_annotations
  DumpBuilder::Put32(&minfo, static_cast<uint32_t>(objs.size()));
  DumpBuilder::Put32(&minfo, objs_rva);
  const uint32_t minfo_rva = add(minfo);
  std::string mlist;
  DumpBuilder::Put32(&mlist, 1);
  DumpBuilder::Put32(&mlist, 0);
  DumpBuilder::Put32(&mlist, static_cast<uint32_t>(minfo.size()));
  DumpBuilder::Put32(&mlist, minfo_rva);
  const uint32_t mlist_rva = add(mlist);

  DumpBuilder b;
  std::string sys;
  DumpBuilder::Put16(&sys, 9);  // AMD64
  DumpBuilder::Put16(&sys, 6);
  DumpBuilder::Put16(&sys, 0);
  sys.push_back(8);
  sys.push_back(1);
  DumpBuilder::Put32(&sys, 10);
  DumpBuilder::Put32(&sys, 0);
  DumpBuilder::Put32(&sys, 26200);
  DumpBuilder::Put32(&sys, 2);
  DumpBuilder::Put32(&sys, csd_rva);
  sys.resize(56, '\0');
  b.Stream(7, sys);
  std::string misc;
  DumpBuilder::Put32(&misc, 24);
  DumpBuilder::Put32(&misc, 1);
  DumpBuilder::Put32(&misc, 4242);
  misc.resize(24, '\0');
  b.Stream(15, misc);
  std::string exc;
  DumpBuilder::Put32(&exc, 77);
  DumpBuilder::Put32(&exc, 0);
  DumpBuilder::Put32(&exc, 0xC0000005);
  DumpBuilder::Put32(&exc, 0);
  DumpBuilder::Put64(&exc, 0);
  DumpBuilder::Put64(&exc, 0x7FF612345678ull);
  exc.resize(168, '\0');
  b.Stream(6, exc);
  std::string mods;
  DumpBuilder::Put32(&mods, 1);
  DumpBuilder::Put64(&mods, 0x7FF600000000ull);
  DumpBuilder::Put32(&mods, 0x200000);
  DumpBuilder::Put32(&mods, 0);
  DumpBuilder::Put32(&mods, 0);
  DumpBuilder::Put32(&mods, name_rva);
  mods.resize(4 + 76, '\0');  // VS_FIXEDFILEINFO
  DumpBuilder::Put32(&mods, static_cast<uint32_t>(cv.size()));
  DumpBuilder::Put32(&mods, cv_rva);
  mods.resize(mods_size, '\0');
  b.Stream(4, mods);
  std::string cp;
  DumpBuilder::Put32(&cp, 1);
  cp.resize(36, '\0');
  DumpBuilder::Put32(&cp, static_cast<uint32_t>(dict.size()));
  DumpBuilder::Put32(&cp, dict_rva);
  DumpBuilder::Put32(&cp, static_cast<uint32_t>(mlist.size()));
  DumpBuilder::Put32(&cp, mlist_rva);
  cp.resize(cp_size, '\0');
  b.Stream(0x43500001, cp + data);  // The data rides along in the last stream.
  std::string out = b.Finish();
  EXPECT_EQ(out.size(), data_at + data.size());
  (void)exc_at;
  return out;
}

TEST(CrashReport, ReadsAMinidump) {
  for (bool as_object : {false, true}) {
    MinidumpInfo info;
    ASSERT_TRUE(ParseMinidump(BuildDump("browser", as_object), &info));
    EXPECT_EQ(info.time_ms, 1796736000000);
    EXPECT_EQ(info.process_type, "browser") << as_object;
    EXPECT_EQ(info.pid, 4242u);
    EXPECT_TRUE(info.has_exception);
    EXPECT_EQ(info.exception_code, 0xC0000005u);
    EXPECT_EQ(info.exception_address, 0x7FF612345678ull);
    EXPECT_EQ(info.os, "Windows 10.0.26200");
    EXPECT_EQ(info.cpu, "x86-64");
    EXPECT_EQ(info.annotations["prod"], "Veyra");
    EXPECT_EQ(info.annotations["url-chunk"], "https://secret.example/path?q=1");
    ASSERT_EQ(info.modules.size(), 1u);
    EXPECT_EQ(info.modules[0].path, "C:\\Users\\someone\\AppData\\Local\\Veyra\\veyra.dll");
    EXPECT_EQ(info.modules[0].debug_file, "veyra.dll.pdb");
    EXPECT_EQ(info.modules[0].debug_id, "1234ABCD01020304A0A1A2A3A4A5A6A72");
    EXPECT_EQ(info.modules[0].base, 0x7FF600000000ull);
    EXPECT_TRUE(IsBrowserProcessType(info.process_type));
  }
}

TEST(CrashReport, RejectsOrSurvivesBadDumps) {
  MinidumpInfo info;
  EXPECT_FALSE(ParseMinidump("", &info));
  EXPECT_FALSE(ParseMinidump("MDMX not a dump at all, but long enough.....", &info));
  const std::string dump = BuildDump("renderer", false);
  // Every truncation either fails or returns a partial result; never reads out of bounds.
  for (size_t n = 0; n < dump.size(); n += 7) {
    MinidumpInfo partial;
    ParseMinidump(std::string_view(dump).substr(0, n), &partial);
  }
  // Garbage offsets everywhere.
  std::string bad = dump;
  for (size_t i = 32; i + 4 <= bad.size(); i += 13) bad[i] = static_cast<char>(0xFF);
  ParseMinidump(bad, &info);
  ASSERT_TRUE(ParseMinidump(dump, &info));
  EXPECT_EQ(info.process_type, "renderer");
  EXPECT_FALSE(IsBrowserProcessType(info.process_type));
  EXPECT_EQ(ProcessTypeLabel("renderer"), "A page");
  EXPECT_EQ(ProcessTypeLabel("gpu-process"), "Graphics (GPU)");
  EXPECT_EQ(ProcessTypeLabel(""), "A Veyra process");
}

TEST(CrashReport, Crc32MatchesTheStandard) {
  EXPECT_EQ(Crc32(""), 0u);
  EXPECT_EQ(Crc32("123456789"), 0xCBF43926u);
  EXPECT_EQ(Crc32("56789", Crc32("1234")), 0xCBF43926u);  // Running CRC.
}

TEST(CrashReport, ZipRoundTrips) {
  std::string binary;
  for (int i = 0; i < 70000; ++i) binary.push_back(static_cast<char>(i * 31));
  const std::vector<ZipEntry> in = {
      {"report.txt", "hello\n", 1796736000000}, {"log.txt", "", 0}, {"dump/x.dmp", binary, 0}};
  const std::string zip = BuildZip(in);
  EXPECT_EQ(zip.compare(0, 4, "PK\x03\x04"), 0);
  std::vector<ZipEntry> out;
  ASSERT_TRUE(ReadZip(zip, &out));
  ASSERT_EQ(out.size(), 3u);
  for (size_t i = 0; i < 3; ++i) {
    EXPECT_EQ(out[i].name, in[i].name);
    EXPECT_EQ(out[i].data, in[i].data);
  }
  std::string damaged = zip;
  damaged[40] ^= 0x55;  // Inside report.txt's data: the CRC check catches it.
  EXPECT_FALSE(ReadZip(damaged, &out));
  EXPECT_FALSE(ReadZip("PK", &out));
}

TEST(CrashReport, RedactsUrlsAndTheHomeFolder) {
  EXPECT_EQ(RedactLogLine("load https://example.com/a?b=c failed", ""),
            "load https://\xE2\x80\xA6 failed");
  EXPECT_EQ(RedactLogLine("\"veyra://settings/#x\", file:///C:/x.html)", ""),
            "\"veyra://\xE2\x80\xA6\", file://\xE2\x80\xA6)");
  EXPECT_EQ(RedactLogLine("no url :// here", ""), "no url :// here");
  EXPECT_EQ(RedactLogLine("C:\\Users\\Ann\\AppData\\x and C:/Users/Ann/y", "C:\\Users\\Ann"),
            "~\\AppData\\x and ~/y");
  EXPECT_EQ(RedactLogLine("/Users/ann/Library/x", "/Users/ann"), "~/Library/x");
}

TEST(CrashReport, KeepsTheLastLinesOfTheLog) {
  std::string log;
  for (int i = 1; i <= 500; ++i) log += "line " + std::to_string(i) + " http://x/" + std::to_string(i) + "\r\n";
  const std::string tail = RedactedLogTail(log, "", 300);
  EXPECT_EQ(tail.find("line 200 "), std::string::npos);
  EXPECT_EQ(tail.rfind("line 201 ", 0), 0u);
  EXPECT_NE(tail.find("line 500 http://\xE2\x80\xA6\n"), std::string::npos);
  EXPECT_EQ(tail.find("x/500"), std::string::npos);
  EXPECT_EQ(tail.find('\r'), std::string::npos);
  EXPECT_EQ(RedactedLogTail("a\nb", "", 300), "a\nb\n");
  EXPECT_EQ(RedactedLogTail("a\nb\nc\n", "", 2), "b\nc\n");
  EXPECT_EQ(RedactedLogTail("", "", 2), "");
  EXPECT_EQ(RedactedLogTail("a\nb", "", 0), "");
}

TEST(CrashReport, ReportTextHasWhatASymbolizerNeeds) {
  CrashReportInput in;
  in.veyra_version = "0.2.10";
  in.host_os = "Windows 10.0.26200";
  in.dump_name = "abc.dmp";
  in.dump_bytes = 1234;
  in.dump_parsed = ParseMinidump(BuildDump("gpu-process", true), &in.dump);
  in.notes = {"Hardware acceleration: on"};
  const std::string text = CrashReportText(in);
  EXPECT_NE(text.find("Veyra version: 0.2.10"), std::string::npos);
  EXPECT_NE(text.find("Graphics (GPU) [gpu-process], pid 4242"), std::string::npos);
  EXPECT_NE(text.find("code 0xC0000005 at 0x7FF612345678"), std::string::npos);
  EXPECT_NE(text.find("veyra.dll.pdb 1234ABCD01020304A0A1A2A3A4A5A6A72 veyra.dll"), std::string::npos);
  EXPECT_NE(text.find("Hardware acceleration: on"), std::string::npos);
  EXPECT_EQ(text.find("someone"), std::string::npos);  // No user folder from module paths.
  EXPECT_EQ(text.find("secret.example"), std::string::npos);  // Crash key URLs cut.
  EXPECT_NE(text.find("abc.dmp (1234 bytes)"), std::string::npos);
}

TEST(CrashReport, FileNameAndSeenMarker) {
  const std::string name = CrashReportFileName(1796736000000);
  EXPECT_EQ(name.rfind("Veyra crash report 2026-12-0", 0), 0u) << name;
  EXPECT_EQ(name.substr(name.size() - 4), ".zip");
  EXPECT_EQ(name.find(':'), std::string::npos);
  EXPECT_EQ(CrashReportFileName(0), "Veyra crash report.zip");
  EXPECT_EQ(ParseSeenMarker(SerializeSeenMarker(1796736000123)), 1796736000123);
  EXPECT_EQ(ParseSeenMarker(""), 0);
  EXPECT_EQ(ParseSeenMarker("garbage"), 0);
  EXPECT_EQ(ParseSeenMarker("seen 99999999999999999999999"), 0);
}

TEST(CrashReport, PicksTheLogOfTheRunThatCrashed) {
  // Runs: R1 until 1000, R2 from 2000 until 30000, R3 from 40000 until
  // 90000; this run started at 100000. Logs: current, .1 = R3, .2 = R2.
  const std::vector<int64_t> logs = {120000, 90000, 30000};
  // Veyra itself crashed (the run ended): its log's last line is at or just
  // before the dump, maybe long before (a quiet run), a child's line just after.
  EXPECT_EQ(PickCrashLog(30300, true, 100000, logs), 2);
  EXPECT_EQ(PickCrashLog(29000, true, 100000, logs), 2);  // 1 s of child lines after the dump.
  EXPECT_EQ(PickCrashLog(39000, true, 100000, logs), 2);  // Quiet for 9 s before the crash.
  EXPECT_EQ(PickCrashLog(90500, true, 100000, logs), 1);
  EXPECT_EQ(PickCrashLog(500, true, 100000, logs), -1);   // R1's log is gone.
  // A page or the GPU crashed (the run went on).
  EXPECT_EQ(PickCrashLog(5000, false, 100000, logs), 2);
  EXPECT_EQ(PickCrashLog(50000, false, 100000, logs), 1);
  EXPECT_EQ(PickCrashLog(500, false, 100000, logs), 2);   // Wrong but harmless: R1's log is gone.
  // During this run.
  EXPECT_EQ(PickCrashLog(110000, false, 100000, logs), 0);
  EXPECT_EQ(PickCrashLog(110000, false, 100000, {0}), -1);  // No log at all.
  EXPECT_EQ(PickCrashLog(90500, true, 100000, {120000, 0, 30000}), 2);  // A missing file is skipped.
}

}  // namespace
}  // namespace veyra::reliability
