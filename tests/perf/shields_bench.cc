// Shields engine benchmark (SHLD-008, PERF-022; ADR-0005 validation #2-#4).
//
//   veyra_shields_bench [<resources/shields dir>] [requests]
//
// Compiles the bundled default (standard) lists, serializes and reloads the
// engine, measures the engine's memory (process private bytes delta) and the
// per-request decision latency through ShieldsService::Check (the IO-thread
// path: shared_ptr copy + engine match) over a synthetic request set, plus
// the cosmetic lookup per page. Prints a summary for docs/adr/0005.
//
// Synthetic request set: hosts taken from the lists' own "||host^" rules
// (likely blocked), a fixed set of common first/third-party hosts with
// varied paths and query strings (mostly allowed), generic ad/analytics
// paths on benign hosts, across 60 source pages and 8 resource types.

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#include <psapi.h>
#endif

#include "app/services/shields/engine.h"
#include "app/services/shields/filter_lists.h"
#include "app/services/shields/shields_service.h"

using namespace veyra::shields;
using Clock = std::chrono::steady_clock;

namespace {

size_t PrivateBytes() {
#if defined(_WIN32)
  PROCESS_MEMORY_COUNTERS_EX pmc{};
  if (GetProcessMemoryInfo(GetCurrentProcess(),
                           reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
    return pmc.PrivateUsage;
  }
#endif
  return 0;
}

std::string ReadFile(const std::filesystem::path& p) {
  std::ifstream in(p, std::ios::binary);
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

double Ms(Clock::duration d) {
  return std::chrono::duration<double, std::milli>(d).count();
}

struct Req {
  std::string url;
  std::string source;
  const char* type;
};

}  // namespace

int main(int argc, char** argv) {
  const std::filesystem::path res = argc > 1 ? argv[1] : VEYRA_SHIELDS_RESOURCES;
  const size_t n_requests = argc > 2 ? std::stoul(argv[2]) : 100000;

  // ---- compile from text vs. load from serialized ----
  std::vector<std::string> texts;
  size_t text_bytes = 0;
  std::vector<std::string> list_hosts;
  for (const ListSpec& spec : BuiltinLists()) {
    if (spec.level != Level::kStandard) continue;
    std::string raw = ReadFile(res / "lists" / (std::string(spec.id) + ".txt"));
    text_bytes += raw.size();
    // Collect "||host^" rule hosts for the request set.
    std::istringstream lines(raw);
    std::string line;
    while (std::getline(lines, line)) {
      if (line.rfind("||", 0) == 0) {
        const size_t end = line.find_first_of("^/$*", 2);
        if (end != std::string::npos && line[end] == '^' && end > 2) {
          const std::string host = line.substr(2, end - 2);
          if (host.find('.') != std::string::npos) list_hosts.push_back(host);
        }
      }
    }
    texts.push_back(PreprocessFilterList(raw));
  }
  std::vector<std::string_view> views(texts.begin(), texts.end());
  const size_t mem0 = PrivateBytes();
  auto t0 = Clock::now();
  std::unique_ptr<Engine> compiled = Engine::FromLists(views);
  const double compile_ms = Ms(Clock::now() - t0);
  const size_t mem_compiled = PrivateBytes();
  t0 = Clock::now();
  const std::string bytes = compiled->Serialize();
  const double serialize_ms = Ms(Clock::now() - t0);
  compiled.reset();
  texts.clear();
  texts.shrink_to_fit();
  views.clear();

  const size_t mem1 = PrivateBytes();
  t0 = Clock::now();
  std::unique_ptr<Engine> loaded = Engine::Deserialize(bytes);
  const double load_ms = Ms(Clock::now() - t0);
  const size_t mem2 = PrivateBytes();
  loaded.reset();

  // ---- the service path (what the IO thread calls) ----
  const std::filesystem::path data =
      std::filesystem::temp_directory_path() / ("veyra-shields-bench-" + std::to_string(std::random_device{}()));
  std::filesystem::create_directories(data);
  const size_t mem3 = PrivateBytes();
  ShieldsService service;
  {
    const auto u8 = data.u8string();
    const auto ru8 = res.u8string();
    service.Init(std::string(ru8.begin(), ru8.end()), std::string(u8.begin(), u8.end()), 0);
  }
  service.FlushForTesting();  // compiles + writes the cache
  service.Shutdown();
  const size_t mem4 = PrivateBytes();
  // Second instance: load from the cache (the normal startup path).
  ShieldsService service2;
  const size_t mem5 = PrivateBytes();
  {
    const auto u8 = data.u8string();
    const auto ru8 = res.u8string();
    service2.Init(std::string(ru8.begin(), ru8.end()), std::string(u8.begin(), u8.end()), 0);
  }
  service2.FlushForTesting();
  const size_t mem6 = PrivateBytes();
  double cached_load_ms = 0;
  for (const EngineLoadStats& s : service2.load_stats()) cached_load_ms = static_cast<double>(s.millis);

  // ---- synthetic request set ----
  std::mt19937 rng(42);
  std::shuffle(list_hosts.begin(), list_hosts.end(), rng);
  if (list_hosts.size() > 20000) list_hosts.resize(20000);
  const std::vector<std::string> benign = {
      "cdn.jsdelivr.net", "fonts.gstatic.com", "fonts.googleapis.com", "ajax.googleapis.com",
      "code.jquery.com", "cdnjs.cloudflare.com", "unpkg.com", "static.cloudflareinsights.com",
      "upload.wikimedia.org", "i.imgur.com", "pbs.twimg.com", "abs.twimg.com",
      "i.ytimg.com", "yt3.ggpht.com", "assets.github.com", "avatars.githubusercontent.com",
      "cdn.shopify.com", "images.unsplash.com", "media.example-news.com", "api.example-shop.com",
      "static.xx.fbcdn.net", "s.yimg.com", "cdn.sstatic.net", "maps.googleapis.com",
      "www.gstatic.com", "player.vimeo.com", "js.stripe.com", "cdn.ampproject.org"};
  std::vector<std::string> pages;
  for (int i = 0; i < 60; ++i) {
    pages.push_back("https://www.site" + std::to_string(i) + (i % 3 ? ".com" : ".co.uk") +
                    "/article/" + std::to_string(i * 7919) + "?ref=home");
  }
  const char* types[] = {"script", "image", "xhr", "stylesheet", "sub_frame", "font", "media", "other"};
  const char* paths[] = {"/static/js/app.", "/assets/img/hero-", "/api/v2/items?id=",
                         "/wp-content/uploads/2026/11/photo-", "/css/main.", "/media/video-",
                         "/ads/banner_", "/analytics.js?v=", "/pixel.gif?uid=", "/track/event?e=",
                         "/adserver/serve?zone=", "/js/prebid-", "/gtag/js?id=G-", "/beacon?t="};
  std::vector<Req> reqs;
  reqs.reserve(n_requests);
  std::uniform_int_distribution<int> pick(0, 99);
  for (size_t i = 0; i < n_requests; ++i) {
    const std::string& page = pages[rng() % pages.size()];
    std::string host;
    const int r = pick(rng);
    if (r < 30 && !list_hosts.empty()) {
      host = list_hosts[rng() % list_hosts.size()];
    } else if (r < 45) {
      host = page.substr(8, page.find('/', 8) - 8);  // first-party
    } else {
      host = benign[rng() % benign.size()];
    }
    std::string url = "https://" + host + paths[rng() % std::size(paths)] +
                      std::to_string(rng() % 100000) + (rng() % 2 ? ".js" : "&cb=" + std::to_string(rng()));
    reqs.push_back({std::move(url), page, types[rng() % std::size(types)]});
  }

  // Warm-up (regex compilation is lazy).
  for (size_t i = 0; i < std::min<size_t>(reqs.size(), 5000); ++i) {
    service2.Check(reqs[i].url, reqs[i].source, reqs[i].type, Level::kStandard);
  }
  std::vector<double> us;
  us.reserve(reqs.size());
  size_t blocked = 0;
  for (const Req& q : reqs) {
    const auto a = Clock::now();
    const Decision d = service2.Check(q.url, q.source, q.type, Level::kStandard);
    us.push_back(std::chrono::duration<double, std::micro>(Clock::now() - a).count());
    blocked += d.block ? 1 : 0;
  }
  std::vector<double> sorted = us;
  std::sort(sorted.begin(), sorted.end());
  auto pct = [&](double p) { return sorted[static_cast<size_t>(p * (sorted.size() - 1))]; };
  double sum = 0;
  for (double v : us) sum += v;

  // ---- cosmetic lookups ----
  std::vector<double> cos_us;
  size_t selectors = 0;
  for (const std::string& page : pages) {
    const auto a = Clock::now();
    const CosmeticResult c = service2.Cosmetic(page, Level::kStandard);
    cos_us.push_back(std::chrono::duration<double, std::micro>(Clock::now() - a).count());
    selectors += c.selectors.size();
  }
  std::sort(cos_us.begin(), cos_us.end());
  const CosmeticResult yt = service2.Cosmetic("https://www.youtube.com/watch?v=x", Level::kStandard);

  // Aggressive engine (annoyance list), loaded on first use.
  const size_t mem7 = PrivateBytes();
  service2.Check("https://a.test/x.js", "https://a.test/", "script", Level::kAggressive);
  service2.FlushForTesting();
  const size_t mem8 = PrivateBytes();
  std::printf("aggressive engine (compile+cache on first use): %.1f MB delta\n",
              (static_cast<double>(mem8) - mem7) / (1024.0 * 1024.0));
  for (const EngineLoadStats& s : service2.load_stats()) {
    std::printf("  load %s: %s %lld ms, %zu serialized bytes\n", s.kind.c_str(),
                s.from_cache ? "cache" : "compile", static_cast<long long>(s.millis),
                s.serialized_bytes);
  }

  const double mb = 1024.0 * 1024.0;
  std::printf("lists (standard): %zu bytes of text\n", text_bytes);
  std::printf("compile from text: %.0f ms (private bytes +%.1f MB during/after compile)\n",
              compile_ms, (static_cast<double>(mem_compiled) - mem0) / mb);
  std::printf("serialize: %.0f ms, %zu bytes\n", serialize_ms, bytes.size());
  std::printf("deserialize: %.1f ms; engine private bytes after load: %.1f MB\n", load_ms,
              (static_cast<double>(mem2) - mem1) / mb);
  std::printf("service: compile+cache %.1f MB delta; cached startup load %.0f ms, %.1f MB delta\n",
              (static_cast<double>(mem4) - mem3) / mb, cached_load_ms,
              (static_cast<double>(mem6) - mem5) / mb);
  std::printf("requests: %zu (%zu blocked = %.1f%%)\n", reqs.size(), blocked,
              100.0 * blocked / reqs.size());
  std::printf("match latency us: p50 %.2f  p95 %.2f  p99 %.2f  p99.9 %.2f  max %.1f  mean %.2f\n",
              pct(0.50), pct(0.95), pct(0.99), pct(0.999), sorted.back(), sum / us.size());
  std::printf("cosmetic lookup us: p50 %.0f  max %.0f; avg selectors per page %.0f; youtube.com %zu\n",
              cos_us[cos_us.size() / 2], cos_us.back(),
              static_cast<double>(selectors) / pages.size(), yt.selectors.size());
  service2.Shutdown();
  std::error_code ec;
  std::filesystem::remove_all(data, ec);
  return 0;
}
