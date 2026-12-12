// Covers: VPN-001 (locations stored without keys; keys only as a keystore item), VPN-005 (scope)

#include "app/features/vpn/core/engine_protocol.h"
#include "app/features/vpn/core/vpn_store.h"
#include "app/services/update/json.h"

#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::vpn;
namespace json = veyra::update::json;

namespace {

constexpr char kPriv[] = "yAnz5TF+lXXJte14tji3zlMNq+hd2rYUIgJBgB3fBmk=";
constexpr char kPub[] = "xTIBA5rboUvnH4htodjb6e697QjLERt1NAB4mZqp8Dg=";
constexpr char kPsk[] = "HIgo9xNzJMWLKASShiTqIybxZ0U3wGLiUeJ1PKf8ykw=";

WgConfig Sample(bool v6_endpoint = false) {
  std::string text = std::string("[Interface]\nPrivateKey = ") + kPriv +
                     "\nAddress = 10.64.1.2/32\nDNS = 10.64.0.1\nMTU = 1380\n[Peer]\nPublicKey = " + kPub +
                     "\nPresharedKey = " + kPsk + "\nAllowedIPs = 0.0.0.0/0\nEndpoint = " +
                     (v6_endpoint ? "[2a03::5]:51820" : "185.65.134.66:51820") + "\nPersistentKeepalive = 25\n";
  ParseResult r = ParseWgConfig(text);
  EXPECT_TRUE(r.config) << r.error;
  return *r.config;
}

}  // namespace

TEST(VpnStore, RoundTripHasNoKeys) {
  WgConfig cfg = Sample();
  Location l = LocationFromConfig(cfg, "0123456789abcdef", "Stockholm 001", "SE", "Stockholm", 1000);
  l.favorite = true;
  l.last_rtt_ms = 23;
  const std::string text = SerializeLocations({l});
  EXPECT_EQ(text.find(kPriv), std::string::npos);
  EXPECT_EQ(text.find(kPsk), std::string::npos);
  std::vector<Location> back = ParseLocations(text);
  ASSERT_EQ(back.size(), 1u);
  const Location& b = back[0];
  EXPECT_EQ(b.id, "0123456789abcdef");
  EXPECT_EQ(b.name, "Stockholm 001");
  EXPECT_EQ(b.country, "SE");
  EXPECT_EQ(b.city, "Stockholm");
  EXPECT_TRUE(b.favorite);
  EXPECT_EQ(b.created_ms, 1000);
  EXPECT_EQ(b.last_rtt_ms, 23);
  EXPECT_EQ(b.addresses, cfg.addresses);
  EXPECT_EQ(b.dns, cfg.dns);
  EXPECT_EQ(b.mtu, 1380);
  EXPECT_EQ(b.peer_public_key, kPub);
  EXPECT_TRUE(b.has_preshared_key);
  EXPECT_EQ(b.endpoint_host, "185.65.134.66");
  EXPECT_EQ(b.endpoint_port, 51820);
  EXPECT_EQ(b.keepalive, 25);
}

TEST(VpnStore, DamagedEntriesAreSkipped) {
  EXPECT_TRUE(ParseLocations("").empty());
  EXPECT_TRUE(ParseLocations("not json").empty());
  EXPECT_TRUE(ParseLocations("{}").empty());
  Location good = LocationFromConfig(Sample(), "00000000000000aa", "A", "", "", 1);
  Location bad_id = good;
  bad_id.id = "XYZ";
  Location bad_host = good;
  bad_host.id = "00000000000000bb";
  bad_host.endpoint_host = "bad host";
  Location dup = good;
  std::vector<Location> back = ParseLocations(SerializeLocations({good, bad_id, bad_host, dup}));
  ASSERT_EQ(back.size(), 1u);
  EXPECT_EQ(back[0].id, "00000000000000aa");
}

TEST(VpnStore, NamesIdsScopes) {
  EXPECT_EQ(CleanLocationName("  Tokyo\x01 3 "), "Tokyo 3");
  EXPECT_FALSE(CleanLocationName(" \t "));
  const std::string long_name = std::string(59, 'a') + "\xC3\xA9xyz";  // é straddles the limit
  EXPECT_EQ(CleanLocationName(long_name)->size(), 59u);
  EXPECT_TRUE(IsValidLocationId("0123456789abcdef"));
  EXPECT_FALSE(IsValidLocationId("0123456789ABCDEF"));
  EXPECT_FALSE(IsValidLocationId("0123"));
  EXPECT_EQ(KeyItemName("Default", "0123456789abcdef"), "vpn.Default.0123456789abcdef");
  EXPECT_EQ(KeyItemName("Profile 2", "0123456789abcdef"), "vpn.Profile_2.0123456789abcdef");
  EXPECT_EQ(ParseScope("all"), Scope::kAll);
  EXPECT_EQ(ParseScope("private"), Scope::kPrivate);
  EXPECT_EQ(ParseScope("bogus"), Scope::kNormal);
  EXPECT_TRUE(CoversNormal(Scope::kAll));
  EXPECT_FALSE(CoversNormal(Scope::kPrivate));
  EXPECT_FALSE(CoversPrivate(Scope::kNormal));
  EXPECT_EQ(ScopeName(Scope::kAll), "all");
}

TEST(VpnStore, Secrets) {
  WgConfig cfg = Sample();
  std::optional<KeySecret> s = SecretFromConfig(cfg);
  ASSERT_TRUE(s);
  EXPECT_EQ(s->private_key.size(), 32u);
  EXPECT_EQ(s->preshared_key.size(), 32u);
  std::vector<uint8_t> blob = PackSecret(*s);
  EXPECT_EQ(blob.size(), 64u);
  std::optional<KeySecret> back = UnpackSecret(blob);
  ASSERT_TRUE(back);
  EXPECT_EQ(back->private_key, s->private_key);
  EXPECT_EQ(back->preshared_key, s->preshared_key);
  blob.resize(32);
  ASSERT_TRUE(UnpackSecret(blob));
  EXPECT_TRUE(UnpackSecret(blob)->preshared_key.empty());
  blob.resize(40);
  EXPECT_FALSE(UnpackSecret(blob));
}

TEST(VpnEngineProtocol, UpCommand) {
  WgConfig cfg = Sample(/*v6_endpoint=*/true);
  Location l = LocationFromConfig(cfg, "0123456789abcdef", "X", "", "", 1);
  std::string line = UpCommand(7, l, *SecretFromConfig(cfg));
  ASSERT_FALSE(line.empty());
  EXPECT_EQ(line.back(), '\n');
  EXPECT_EQ(line.find('\n'), line.size() - 1);  // One line.
  std::optional<json::Value> v = json::Parse(line);
  ASSERT_TRUE(v);
  EXPECT_EQ(v->Find("cmd")->string, "up");
  EXPECT_EQ(*v->Find("id")->integer, 7);
  const json::Value* c = v->Find("config");
  ASSERT_TRUE(c);
  EXPECT_EQ(c->Find("private_key")->string, kPriv);
  EXPECT_EQ(c->Find("address")->array[0].string, "10.64.1.2/32");
  EXPECT_EQ(c->Find("dns")->array[0].string, "10.64.0.1");
  EXPECT_EQ(*c->Find("mtu")->integer, 1380);
  const json::Value* p = c->Find("peer");
  ASSERT_TRUE(p);
  EXPECT_EQ(p->Find("public_key")->string, kPub);
  EXPECT_EQ(p->Find("preshared_key")->string, kPsk);
  EXPECT_EQ(p->Find("endpoint")->string, "[2a03::5]:51820");
  EXPECT_EQ(p->Find("allowed_ips")->array[0].string, "0.0.0.0/0");
  EXPECT_EQ(*p->Find("keepalive")->integer, 25);
  // MTU outside the engine's 1280..1500 is brought into range.
  Location big = l;
  big.mtu = 9000;
  EXPECT_NE(UpCommand(1, big, *SecretFromConfig(cfg)).find("\"mtu\":1500"), std::string::npos);
  big.mtu = 600;
  EXPECT_NE(UpCommand(1, big, *SecretFromConfig(cfg)).find("\"mtu\":1280"), std::string::npos);
  EXPECT_EQ(DownCommand(), "{\"cmd\":\"down\"}\n");
  EXPECT_EQ(NetworkChangedCommand(), "{\"cmd\":\"network_changed\"}\n");
  EXPECT_EQ(StatsCommand(true), "{\"cmd\":\"stats\",\"on\":true}\n");
}

TEST(VpnEngineProtocol, Events) {
  auto ready = ParseEngineEvent("{\"ev\":\"ready\",\"socks\":\"127.0.0.1:40123\"}\r\n");
  ASSERT_TRUE(ready);
  EXPECT_EQ(ready->type, EngineEvent::Type::kReady);
  EXPECT_EQ(ready->socks_port, 40123);
  EXPECT_FALSE(ParseEngineEvent("{\"ev\":\"ready\",\"socks\":\"0.0.0.0:40123\"}"));
  EXPECT_FALSE(ParseEngineEvent("{\"ev\":\"ready\"}"));
  auto hs = ParseEngineEvent("{\"ev\":\"handshake\",\"rtt_ms\":31}");
  ASSERT_TRUE(hs);
  EXPECT_EQ(hs->type, EngineEvent::Type::kHandshake);
  EXPECT_EQ(hs->rtt_ms, 31);
  auto st = ParseEngineEvent("{\"ev\":\"stats\",\"rx\":123456789012,\"tx\":5}");
  ASSERT_TRUE(st);
  EXPECT_EQ(st->rx, 123456789012);
  EXPECT_EQ(st->tx, 5);
  auto down = ParseEngineEvent("{\"ev\":\"down\",\"reason\":\"handshake\\ntimeout\"}");
  ASSERT_TRUE(down);
  EXPECT_EQ(down->type, EngineEvent::Type::kDown);
  EXPECT_EQ(down->text, "handshaketimeout");
  auto err = ParseEngineEvent("{\"ev\":\"error\",\"id\":1,\"code\":\"bad_config\",\"message\":\"bad key\"}");
  ASSERT_TRUE(err);
  EXPECT_EQ(err->type, EngineEvent::Type::kError);
  EXPECT_EQ(err->text, "bad key");
  EXPECT_EQ(err->code, "bad_config");
  // The real engine's extras (docs/bridge/vpn_engine.md): hello first, null rtt, pong, client_rejected.
  auto hello = ParseEngineEvent("{\"ev\":\"hello\",\"version\":\"0.1.0\",\"protocol\":1}");
  ASSERT_TRUE(hello);
  EXPECT_EQ(hello->type, EngineEvent::Type::kUnknown);
  auto nullrtt = ParseEngineEvent("{\"ev\":\"handshake\",\"rtt_ms\":null,\"first\":true}");
  ASSERT_TRUE(nullrtt);
  EXPECT_EQ(nullrtt->type, EngineEvent::Type::kHandshake);
  EXPECT_EQ(nullrtt->rtt_ms, 0);
  auto ready_id = ParseEngineEvent("{\"ev\":\"ready\",\"id\":3,\"socks\":\"127.0.0.1:53211\"}");
  ASSERT_TRUE(ready_id);
  EXPECT_EQ(ready_id->socks_port, 53211);
  auto rejected = ParseEngineEvent("{\"ev\":\"client_rejected\",\"reason\":\"not this Veyra\",\"count\":3}");
  ASSERT_TRUE(rejected);
  EXPECT_EQ(rejected->type, EngineEvent::Type::kClientRejected);
  EXPECT_EQ(rejected->count, 3);
  auto pong = ParseEngineEvent("{\"ev\":\"pong\",\"id\":4}");
  ASSERT_TRUE(pong);
  EXPECT_EQ(pong->type, EngineEvent::Type::kUnknown);
  auto other = ParseEngineEvent("{\"ev\":\"log\",\"x\":1}");
  ASSERT_TRUE(other);
  EXPECT_EQ(other->type, EngineEvent::Type::kUnknown);
  EXPECT_FALSE(ParseEngineEvent("garbage"));
  EXPECT_FALSE(ParseEngineEvent("[1,2]"));
  EXPECT_FALSE(ParseEngineEvent(""));
}

TEST(VpnEngineProtocol, Backoff) {
  EXPECT_EQ(RestartDelayMs(0), 500);
  EXPECT_EQ(RestartDelayMs(1), 1000);
  EXPECT_EQ(RestartDelayMs(4), 8000);
  EXPECT_EQ(RestartDelayMs(5), 15000);
  EXPECT_EQ(RestartDelayMs(500), 15000);
  EXPECT_EQ(RestartDelayMs(-3), 500);
}
