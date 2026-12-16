#include "app/features/taskmanager/core/task_model.h"

#include <algorithm>
#include <cctype>

namespace veyra::taskmanager {

namespace {

bool Contains(std::string_view hay, std::string_view needle) { return hay.find(needle) != std::string_view::npos; }

// Position of "--name" as a whole switch (followed by '=', a space, a quote or the end), or npos.
size_t FindSwitch(std::string_view line, std::string_view name) {
  const std::string key = "--" + std::string(name);
  size_t at = 0;
  while ((at = line.find(key, at)) != std::string_view::npos) {
    const bool starts = at == 0 || line[at - 1] == ' ' || line[at - 1] == '"' || line[at - 1] == '\t';
    const size_t end = at + key.size();
    const bool ends = end == line.size() || line[end] == '=' || line[end] == ' ' || line[end] == '"' ||
                      line[end] == '\t';
    if (starts && ends) return at;
    at = end;
  }
  return std::string_view::npos;
}

int Order(Kind k) {
  switch (k) {
    case Kind::kBrowser: return 0;
    case Kind::kGpu: return 1;
    case Kind::kNetwork: return 2;
    case Kind::kStorage: return 3;
    case Kind::kAudio: return 4;
    case Kind::kUtility: return 5;
    case Kind::kCrashpad: return 6;
    case Kind::kHelper: return 7;
    case Kind::kVeyraUi: return 8;
    default: return 9;  // pages
  }
}

int TaskOrder(const Task& t) { return t.kind == "tab" ? 0 : t.kind == "subframe" ? 1 : 2; }

}  // namespace

std::string_view KindName(Kind kind) {
  switch (kind) {
    case Kind::kBrowser: return "browser";
    case Kind::kGpu: return "gpu";
    case Kind::kNetwork: return "network";
    case Kind::kStorage: return "storage";
    case Kind::kAudio: return "audio";
    case Kind::kUtility: return "utility";
    case Kind::kRenderer: return "renderer";
    case Kind::kTab: return "tab";
    case Kind::kSubframe: return "subframe";
    case Kind::kExtension: return "extension";
    case Kind::kVeyraUi: return "ui";
    case Kind::kCrashpad: return "crashpad";
    case Kind::kHelper: return "helper";
  }
  return "renderer";
}

bool HasSwitch(std::string_view command_line, std::string_view name) {
  return FindSwitch(command_line, name) != std::string_view::npos;
}

std::string SwitchValue(std::string_view line, std::string_view name) {
  const size_t at = FindSwitch(line, name);
  if (at == std::string_view::npos) return {};
  size_t v = at + 2 + name.size();
  if (v >= line.size() || line[v] != '=') return {};
  ++v;
  const bool quoted = v < line.size() && line[v] == '"';
  if (quoted) ++v;
  size_t end = v;
  while (end < line.size() && (quoted ? line[end] != '"' : (line[end] != ' ' && line[end] != '"' && line[end] != '\t'))) {
    ++end;
  }
  return std::string(line.substr(v, end - v));
}

Kind ClassifyProcess(std::string_view command_line, std::string_view exe_name) {
  const std::string type = SwitchValue(command_line, "type");
  if (type == "renderer") return HasSwitch(command_line, "extension-process") ? Kind::kExtension : Kind::kRenderer;
  if (type == "gpu-process") return Kind::kGpu;
  if (type == "crashpad-handler") return Kind::kCrashpad;
  if (type == "utility") {
    const std::string sub = SwitchValue(command_line, "utility-sub-type");
    if (Contains(sub, "network.mojom.NetworkService")) return Kind::kNetwork;
    if (Contains(sub, "storage.mojom.StorageService")) return Kind::kStorage;
    if (Contains(sub, "audio.mojom.AudioService")) return Kind::kAudio;
    return Kind::kUtility;
  }
  if (!type.empty()) return Kind::kUtility;  // zygote, ppapi, ... (not expected)
  // No readable command line: macOS helper bundles say what they are in their name.
  if (Contains(exe_name, "(Renderer)")) return Kind::kRenderer;
  if (Contains(exe_name, "(GPU)")) return Kind::kGpu;
  if (Contains(exe_name, "(Plugin)") || Contains(exe_name, "(Alerts)")) return Kind::kUtility;
  if (Contains(exe_name, "Helper")) return Kind::kUtility;
  if (Contains(exe_name, "crashpad")) return Kind::kCrashpad;
  return Kind::kHelper;
}

std::string DefaultLabel(Kind kind, std::string_view command_line, std::string_view exe_name) {
  switch (kind) {
    case Kind::kBrowser: return "Veyra";
    case Kind::kGpu: return "GPU process";
    case Kind::kNetwork: return "Utility: Network service";
    case Kind::kStorage: return "Utility: Storage service";
    case Kind::kAudio: return "Utility: Audio service";
    case Kind::kUtility: {
      // "data_decoder.mojom.DataDecoderService" -> "Data decoder service"
      std::string sub = SwitchValue(command_line, "utility-sub-type");
      const size_t dot = sub.rfind('.');
      if (dot != std::string::npos) sub = sub.substr(dot + 1);
      if (sub.empty()) return "Utility process";
      std::string words;
      for (size_t i = 0; i < sub.size(); ++i) {
        const char c = sub[i];
        if (i > 0 && std::isupper(static_cast<unsigned char>(c))) {
          words += ' ';
          words += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        } else {
          words += c;
        }
      }
      return "Utility: " + words;
    }
    case Kind::kRenderer: return "Spare renderer";
    case Kind::kTab: return "Tab";
    case Kind::kSubframe: return "Subframe";
    case Kind::kExtension: return "Extension";
    case Kind::kVeyraUi: return "Veyra";
    case Kind::kCrashpad: return "Crash reporter";
    case Kind::kHelper: {
      std::string name(exe_name);
      for (const char* suffix : {".exe", ".EXE"}) {
        const std::string s(suffix);
        if (name.size() > s.size() && name.compare(name.size() - s.size(), s.size(), s) == 0) {
          name.resize(name.size() - s.size());
        }
      }
      if (name == "veyra-vpn") return "VPN engine";
      return name.empty() ? std::string("Helper") : name;
    }
  }
  return "Process";
}

bool CanEnd(Kind kind) {
  switch (kind) {
    case Kind::kTab:
    case Kind::kSubframe:
    case Kind::kExtension:
    case Kind::kRenderer:
    case Kind::kGpu:
    case Kind::kNetwork:
    case Kind::kStorage:
    case Kind::kAudio:
    case Kind::kUtility:
      return true;
    default:
      return false;
  }
}

std::optional<double> CpuTracker::Update(int64_t pid, uint64_t start_id, uint64_t cpu_ns, int64_t now_ms, int cores,
                                         bool of_machine, int64_t max_gap_ms) {
  std::optional<double> out;
  auto it = prev_.find(pid);
  if (it != prev_.end() && it->second.start_id == start_id) {
    const int64_t wall_ms = now_ms - it->second.at_ms;
    if (wall_ms > 0 && wall_ms <= max_gap_ms && cpu_ns >= it->second.cpu_ns) {
      double pct = static_cast<double>(cpu_ns - it->second.cpu_ns) / (static_cast<double>(wall_ms) * 1e6) * 100.0;
      if (of_machine) pct /= std::max(1, cores);
      const double cap = of_machine ? 100.0 : 100.0 * std::max(1, cores);
      out = std::clamp(pct, 0.0, cap);
    }
  }
  prev_[pid] = Prev{start_id, cpu_ns, now_ms};
  return out;
}

void CpuTracker::Retain(const std::set<int64_t>& pids) {
  for (auto it = prev_.begin(); it != prev_.end();) {
    it = pids.count(it->first) ? std::next(it) : prev_.erase(it);
  }
}

std::string SiteOf(std::string_view url) {
  const size_t scheme = url.find("://");
  if (scheme == std::string_view::npos) return std::string(url.substr(0, 80));
  size_t end = url.find_first_of("/?#", scheme + 3);
  if (end == std::string_view::npos) end = url.size();
  return std::string(url.substr(0, end));
}

std::vector<Row> BuildRows(const std::vector<ProcInfo>& procs, const std::vector<Task>& tasks,
                           const std::map<int64_t, double>& cpu) {
  std::vector<Row> rows;
  rows.reserve(procs.size());
  for (const ProcInfo& p : procs) {
    Row r;
    r.pid = p.pid;
    r.kind = p.is_browser ? Kind::kBrowser : ClassifyProcess(p.command_line, p.exe);
    r.mem_bytes = p.mem_bytes;
    if (auto c = cpu.find(p.pid); c != cpu.end()) r.cpu = c->second;
    for (const Task& t : tasks) {
      if (t.pid == p.pid) r.tasks.push_back(t);
    }
    std::stable_sort(r.tasks.begin(), r.tasks.end(),
                     [](const Task& a, const Task& b) { return TaskOrder(a) < TaskOrder(b); });
    // A renderer is named after what runs in it (an extension's renderer stays an extension). One that also runs
    // one of Veyra's own pages (a veyra:// tab can share the sidebar's process) is Veyra's: never ended from here.
    if (r.kind == Kind::kRenderer && !r.tasks.empty()) {
      const bool ui = std::any_of(r.tasks.begin(), r.tasks.end(), [](const Task& t) { return t.kind == "ui"; });
      const std::string& k = r.tasks.front().kind;
      r.kind = ui ? Kind::kVeyraUi : k == "tab" ? Kind::kTab : Kind::kSubframe;
    }
    if (!r.tasks.empty() && r.kind != Kind::kBrowser) {
      r.label = r.tasks.front().title;
      if (r.label.empty()) r.label = r.tasks.front().url;
    }
    if (r.label.empty()) r.label = DefaultLabel(r.kind, p.command_line, p.exe);
    r.can_end = CanEnd(r.kind);
    rows.push_back(std::move(r));
  }
  std::stable_sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
    const int oa = Order(a.kind), ob = Order(b.kind);
    if (oa != ob) return oa < ob;
    if (oa == 9) return a.mem_bytes > b.mem_bytes;
    return a.pid < b.pid;
  });
  return rows;
}

bool MayEnd(int64_t pid, uint64_t start_id, const std::vector<ProcInfo>& procs, const std::vector<Task>& tasks) {
  for (const ProcInfo& p : procs) {
    if (p.pid != pid) continue;
    if (p.is_browser) return false;
    if (start_id != 0 && p.start_id != start_id) return false;  // the pid was reused since the page saw it
    std::vector<Row> rows = BuildRows({p}, tasks, {});
    return !rows.empty() && rows.front().can_end;
  }
  return false;
}

}  // namespace veyra::taskmanager
