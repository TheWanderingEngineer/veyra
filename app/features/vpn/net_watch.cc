// See net_watch.h. Covers: VPN-003.
#include "app/features/vpn/net_watch.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#pragma comment(lib, "iphlpapi.lib")
#else
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#endif

#include "include/base/cef_callback.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"

namespace veyra::vpn {
namespace {

std::string AddressText(const sockaddr* sa) {
  char buf[INET6_ADDRSTRLEN] = {};
  if (sa->sa_family == AF_INET) {
    inet_ntop(AF_INET, &reinterpret_cast<const sockaddr_in*>(sa)->sin_addr, buf, sizeof(buf));
  } else if (sa->sa_family == AF_INET6) {
    inet_ntop(AF_INET6, &reinterpret_cast<const sockaddr_in6*>(sa)->sin6_addr, buf, sizeof(buf));
  }
  return buf;
}

// The up, non-loopback interface addresses (and on Windows the gateways), sorted: changes when Wi-Fi switches, a
// cable is plugged in or out, or DHCP hands out a new address.
std::string Fingerprint() {
  std::vector<std::string> parts;
#if defined(_WIN32)
  ULONG size = 16 * 1024;
  std::vector<unsigned char> buf;
  ULONG rc = ERROR_BUFFER_OVERFLOW;
  for (int i = 0; i < 3 && rc == ERROR_BUFFER_OVERFLOW; ++i) {
    buf.resize(size);
    rc = GetAdaptersAddresses(AF_UNSPEC,
                              GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER |
                                  GAA_FLAG_INCLUDE_GATEWAYS,
                              nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data()), &size);
  }
  if (rc != NO_ERROR) return {};
  for (auto* a = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data()); a; a = a->Next) {
    if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
    for (auto* u = a->FirstUnicastAddress; u; u = u->Next) parts.push_back(AddressText(u->Address.lpSockaddr));
    for (auto* g = a->FirstGatewayAddress; g; g = g->Next) parts.push_back("gw " + AddressText(g->Address.lpSockaddr));
  }
#else
  ifaddrs* list = nullptr;
  if (getifaddrs(&list) != 0) return {};
  for (ifaddrs* i = list; i; i = i->ifa_next) {
    if (!i->ifa_addr || !(i->ifa_flags & IFF_UP) || (i->ifa_flags & IFF_LOOPBACK)) continue;
    if (i->ifa_addr->sa_family != AF_INET && i->ifa_addr->sa_family != AF_INET6) continue;
    parts.push_back(std::string(i->ifa_name) + " " + AddressText(i->ifa_addr));
  }
  freeifaddrs(list);
#endif
  std::sort(parts.begin(), parts.end());
  std::string out;
  for (const std::string& p : parts) out += p + "\n";
  return out;
}

struct Watch {
  std::mutex mutex;
  std::condition_variable wake;
  bool stop = false;
  std::thread thread;
  std::function<void()> on_change;  // UI thread only
};

Watch* g_watch = nullptr;  // UI thread only
int g_generation = 0;      // UI thread only: which watch a posted task belongs to

void Run(Watch* w, int generation) {
  using namespace std::chrono;
  constexpr auto kInterval = seconds(2);
  std::string last = Fingerprint();
  auto steady = steady_clock::now();
  auto wall = system_clock::now();
  std::unique_lock<std::mutex> lock(w->mutex);
  while (!w->wake.wait_for(lock, kInterval, [w] { return w->stop; })) {
    lock.unlock();
    const std::string now = Fingerprint();
    const auto steady_now = steady_clock::now();
    const auto wall_now = system_clock::now();
    // While the machine sleeps the steady clock (Windows: QPC; macOS: mach_absolute_time) stands still, the wall
    // clock does not.
    const auto gap = duration_cast<seconds>((wall_now - wall) - (steady_now - steady));
    const bool woke = gap > seconds(10);
    const bool changed = !now.empty() && !last.empty() && now != last;
    if (!now.empty()) last = now;
    steady = steady_now;
    wall = wall_now;
    if (woke || changed) {
      CefPostTask(TID_UI, base::BindOnce(
                              [](int gen) {
                                if (g_watch && g_generation == gen && g_watch->on_change) g_watch->on_change();
                              },
                              generation));
    }
    lock.lock();
  }
}

}  // namespace

void StartNetWatch(std::function<void()> on_change) {
  if (g_watch) {
    g_watch->on_change = std::move(on_change);
    return;
  }
  g_watch = new Watch();
  g_watch->on_change = std::move(on_change);
  g_watch->thread = std::thread(Run, g_watch, ++g_generation);
}

void StopNetWatch() {
  if (!g_watch) return;
  Watch* w = g_watch;
  g_watch = nullptr;  // A task already posted finds no watch (or a newer generation) and does nothing.
  {
    std::lock_guard<std::mutex> lock(w->mutex);
    w->stop = true;
  }
  w->wake.notify_all();
  w->thread.join();  // Wakes at once; it only ever blocks in Fingerprint (a few ms).
  delete w;
}

}  // namespace veyra::vpn
