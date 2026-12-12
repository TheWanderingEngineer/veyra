#include "app/features/vpn/refuser.h"

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <cstring>
#include <mutex>
#include <thread>

#include "include/base/cef_logging.h"

namespace veyra::vpn {

namespace {

#if defined(_WIN32)
using Socket = SOCKET;
constexpr Socket kBad = INVALID_SOCKET;
void CloseSocket(Socket s) { closesocket(s); }
#else
using Socket = int;
constexpr Socket kBad = -1;
void CloseSocket(Socket s) { close(s); }
#endif

int Open() {
#if defined(_WIN32)
  WSADATA wsa;
  if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return 0;
#endif
  Socket s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (s == kBad) return 0;
#if defined(_WIN32)
  BOOL exclusive = TRUE;
  setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof(exclusive));
#else
  // Not inherited by the engine (posix_spawn closes everything else anyway).
  fcntl(s, F_SETFD, FD_CLOEXEC);
#endif
  sockaddr_in addr;
  std::memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = 0;
  if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 || listen(s, 64) != 0) {
    CloseSocket(s);
    return 0;
  }
  socklen_t len = sizeof(addr);
  if (getsockname(s, reinterpret_cast<sockaddr*>(&addr), &len) != 0) {
    CloseSocket(s);
    return 0;
  }
  const int port = ntohs(addr.sin_port);
  std::thread([s] {
    while (true) {
      Socket c = accept(s, nullptr, nullptr);
      if (c == kBad) {
#if defined(_WIN32)
        Sleep(50);
#else
        usleep(50 * 1000);
#endif
        continue;
      }
      CloseSocket(c);  // Refused: the SOCKS handshake fails at once.
    }
  }).detach();
  return port;
}

}  // namespace

int RefuserPort() {
  static std::once_flag once;
  static int port = 0;
  std::call_once(once, [] {
    port = Open();
    if (!port) LOG(ERROR) << "vpn: cannot open the kill-switch port; using port 9";
  });
  return port ? port : 9;
}

}  // namespace veyra::vpn
