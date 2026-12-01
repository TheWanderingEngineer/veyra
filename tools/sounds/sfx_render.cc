// veyra_sfx_render: renders every event of every UI sound pack to 16-bit mono
// WAV files at 48 kHz through the real synthesizer and prints one line of
// measurements per sound (tools/sounds/README.md). Not part of the app.
//
//   veyra_sfx_render <output folder> [--pack <id>] [--defaults]
//
// --defaults: render at the default volumes (master 70, each event's own)
// instead of 100 / 100.

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "app/features/sounds/core/sfx_model.h"
#include "tools/sounds/sfx_measure.h"

using namespace veyra::sounds;

namespace {

void Put16(std::ofstream& f, uint16_t v) {
  const char b[2] = {static_cast<char>(v & 0xff), static_cast<char>(v >> 8)};
  f.write(b, 2);
}

void Put32(std::ofstream& f, uint32_t v) {
  const char b[4] = {static_cast<char>(v & 0xff), static_cast<char>((v >> 8) & 0xff),
                     static_cast<char>((v >> 16) & 0xff), static_cast<char>(v >> 24)};
  f.write(b, 4);
}

bool WriteWav(const std::filesystem::path& path, const std::vector<float>& x, int rate) {
  std::ofstream f(path, std::ios::binary);
  if (!f) return false;
  // 20 ms of silence before and after, so players do not clip the onset.
  const int pad = rate / 50;
  const uint32_t frames = static_cast<uint32_t>(x.size() + 2 * static_cast<size_t>(pad));
  const uint32_t data = frames * 2;
  f.write("RIFF", 4);
  Put32(f, 36 + data);
  f.write("WAVEfmt ", 8);
  Put32(f, 16);
  Put16(f, 1);  // PCM.
  Put16(f, 1);  // Mono.
  Put32(f, static_cast<uint32_t>(rate));
  Put32(f, static_cast<uint32_t>(rate) * 2);
  Put16(f, 2);
  Put16(f, 16);
  f.write("data", 4);
  Put32(f, data);
  for (int i = 0; i < pad; ++i) Put16(f, 0);
  for (float v : x) {
    const float c = v > 1.0f ? 1.0f : v < -1.0f ? -1.0f : v;
    const long s = std::lround(c * 32767.0f);
    Put16(f, static_cast<uint16_t>(static_cast<int16_t>(s)));
  }
  for (int i = 0; i < pad; ++i) Put16(f, 0);
  return static_cast<bool>(f);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2 || argv[1][0] == '-') {
    std::fprintf(stderr, "usage: veyra_sfx_render <output folder> [--pack <id>] [--defaults]\n");
    return 2;
  }
  const std::filesystem::path out = argv[1];
  std::string only;
  bool defaults = false;
  for (int i = 2; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--pack") && i + 1 < argc) {
      only = argv[++i];
    } else if (!std::strcmp(argv[i], "--defaults")) {
      defaults = true;
    } else {
      std::fprintf(stderr, "unknown argument: %s\n", argv[i]);
      return 2;
    }
  }
  if (!only.empty() && !ParsePack(only)) {
    std::fprintf(stderr, "unknown pack: %s\n", only.c_str());
    return 2;
  }
  std::error_code ec;
  std::filesystem::create_directories(out, ec);
  if (ec) {
    std::fprintf(stderr, "cannot create %s\n", out.string().c_str());
    return 1;
  }

  const Settings def = DefaultSettings();
  std::printf(
      "%s volumes, 48 kHz. length: until -60 dB of the peak; >3k: share of energy above 3 kHz;\n"
      "onset: loudest sample of the first 1 ms under the peak; rms50: loudest 50 ms;\n"
      "loud: K-weighted (BS.1770) RMS of the loudest 100 ms; start: first sample above -60 "
      "dBFS.\n\n",
      defaults ? "Default" : "100 / 100");
  std::printf("%-6s %-10s %9s %9s %7s %9s %8s %9s %8s %8s\n", "pack", "event", "peak dBFS",
              "length ms", ">3k %", "centroid", "onset dB", "rms50 dB", "loud dB", "start ms");
  int failures = 0;
  for (int pi = 0; pi < kPackCount; ++pi) {
    const Pack pack = ListedPack(pi);
    if (!only.empty() && only != PackId(pack)) continue;
    for (int ei = 0; ei < kEventCount; ++ei) {
      const Event e = static_cast<Event>(ei);
      const float gain = defaults ? EventGain(def, e) : 1.0f;
      // A fixed seed per event, the same in every pack (the same small random
      // detune and level): the same numbers on every run, packs comparable.
      const std::vector<float> x =
          measure::RenderEvent(e, pack, gain, 0x5eed0000u + static_cast<uint64_t>(ei));
      const measure::Measurement m = measure::Analyze(x);
      std::printf("%-6s %-10s %9.1f %9.0f %7.2f %9.0f %8.1f %9.1f %8.1f %8.2f\n", PackId(pack),
                  EventId(e), m.peak_dbfs, m.length_ms, 100.0 * m.hf_share, m.centroid_hz,
                  m.onset_db, m.rms50_dbfs, m.loudness_db, m.audible_ms);
      const std::filesystem::path file = out / (std::string(PackId(pack)) + "_" + EventId(e) +
                                                (defaults ? "_default" : "") + ".wav");
      if (!WriteWav(file, x, static_cast<int>(measure::kRate))) {
        std::fprintf(stderr, "cannot write %s\n", file.string().c_str());
        ++failures;
      }
    }
  }
  return failures ? 1 : 0;
}
