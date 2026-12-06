// Covers: SHLD-006 (scriptlet rules: split from the lists, trusted only for the
// uBlock Origin lists, packed for renderer processes; $removeparam, $csp,
// procedural and generic class/id cosmetic filtering through the C ABI),
// SHLD-007 (custom rule validation, the content agent and picker scripts).

#include <filesystem>
#include <random>
#include <set>
#include <string>
#include <vector>

#include "app/services/shields/engine.h"
#include "app/services/shields/filter_lists.h"
#include "app/services/shields/scriptlet_payload.h"
#include "app/services/shields/shields_ffi.h"
#include "app/services/shields/shields_service.h"
#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::shields;

namespace {

bool Contains(const std::string& s, std::string_view part) {
  return s.find(part) != std::string::npos;
}

std::string Utf8(const std::filesystem::path& p) {
  const auto s = p.u8string();
  return std::string(s.begin(), s.end());
}

}  // namespace

TEST(ShieldsV2, AbiVersion) {
  EXPECT_EQ(veyra_shields_abi_version(), 2u);
}

TEST(ShieldsV2, ScriptletRuleSplit) {
  EXPECT_TRUE(IsScriptletRule("example.com##+js(set-constant, a, 1)"));
  EXPECT_TRUE(IsScriptletRule("##+js(nobab)"));
  EXPECT_TRUE(IsScriptletRule("example.com#@#+js(nobab)"));
  EXPECT_FALSE(IsScriptletRule("example.com##.ad"));
  EXPECT_FALSE(IsScriptletRule("||ads.example^"));
  EXPECT_FALSE(IsScriptletRule("example.com#+js(x)"));  // Not ## or #@#.
  std::string rest = "kept\n";
  std::string scriptlets;
  SplitScriptletRules("a.com##+js(nobab)\n||x.example^\nb.com#@#+js(nobab)\nc.com##.ad",
                      &rest, &scriptlets);
  EXPECT_EQ(rest, "kept\n||x.example^\nc.com##.ad\n");
  EXPECT_EQ(scriptlets, "a.com##+js(nobab)\nb.com#@#+js(nobab)\n");
  EXPECT_TRUE(IsTrustedList("ubo-filters"));
  EXPECT_FALSE(IsTrustedList("easylist"));
  EXPECT_FALSE(IsTrustedList(""));
}

TEST(ShieldsV2, ScriptletHosts) {
  std::set<std::string, std::less<>> hosts;
  CollectScriptletHosts(
      "youtube.com,~music.youtube.com##+js(json-prune, x)\n"
      "Google.*##+js(nobab)\n"
      "ex.test#@#+js(nobab)\n"
      "a.test, b.test ##+js(nobab)\n"
      "c.test##.ad\n",
      &hosts);
  EXPECT_EQ(hosts, (std::set<std::string, std::less<>>{"youtube.com", "google.*", "a.test", "b.test"}));
  EXPECT_TRUE(ScriptletHostMatch(hosts, "www.youtube.com"));
  EXPECT_TRUE(ScriptletHostMatch(hosts, "youtube.com"));
  EXPECT_TRUE(ScriptletHostMatch(hosts, "www.google.co.uk"));
  EXPECT_TRUE(ScriptletHostMatch(hosts, "google.com"));
  EXPECT_FALSE(ScriptletHostMatch(hosts, "notyoutube.com"));
  EXPECT_FALSE(ScriptletHostMatch(hosts, "ex.test"));
  EXPECT_FALSE(ScriptletHostMatch(hosts, "c.test"));
  EXPECT_FALSE(ScriptletHostMatch(hosts, ""));
  EXPECT_FALSE(ScriptletHostMatch({}, "youtube.com"));
}

TEST(ShieldsV2, PayloadRoundTripAndGarbage) {
  std::vector<ScriptletSection> in = {{1, true, "a.com##+js(nobab)\n"},
                                      {2, false, std::string(100000, 'x')},
                                      {1, false, ""}};
  const std::string packed = EncodeScriptletPayload(in);
  ASSERT_FALSE(packed.empty());
  EXPECT_LT(packed.size(), 2000u);  // zstd
  auto out = DecodeScriptletPayload(packed);
  ASSERT_TRUE(out);
  ASSERT_EQ(out->size(), 2u);  // Empty sections are not stored.
  for (size_t i = 0; i < out->size(); ++i) {
    EXPECT_EQ((*out)[i].level, in[i].level);
    EXPECT_EQ((*out)[i].trusted, in[i].trusted);
    EXPECT_EQ((*out)[i].text, in[i].text);
  }
  EXPECT_FALSE(DecodeScriptletPayload("garbage"));
  EXPECT_FALSE(DecodeScriptletPayload(std::string_view(packed).substr(0, packed.size() / 2)));
  auto empty = DecodeScriptletPayload(EncodeScriptletPayload({}));
  ASSERT_TRUE(empty);
  EXPECT_TRUE(empty->empty());
}

TEST(ShieldsV2, ScriptletsTrustedOnlyForTrustedLists) {
  const std::string rules =
      "site.test##+js(set-constant, adsEnabled, false)\n"
      "site.test##+js(trusted-set-constant, foo, '{\"a\":1}')\n";
  auto untrusted = Engine::FromLists(std::vector<ListInput>{{rules, false}});
  auto trusted = Engine::FromLists(std::vector<ListInput>{{rules, true}});
  ASSERT_TRUE(untrusted);
  ASSERT_TRUE(trusted);
  const std::string a = untrusted->Scriptlets("https://site.test/page");
  const std::string b = trusted->Scriptlets("https://site.test/page");
  EXPECT_TRUE(Contains(a, "adsEnabled"));
  EXPECT_FALSE(Contains(a, "trustedSetConstant(")) << "untrusted list ran a trusted scriptlet";
  EXPECT_TRUE(Contains(b, "adsEnabled"));
  EXPECT_TRUE(Contains(b, "foo"));
  EXPECT_TRUE(untrusted->Scriptlets("https://other.test/").empty());
}

TEST(ShieldsV2, RemoveParamAndCsp) {
  auto engine = Engine::FromLists(std::vector<std::string_view>{
      "||shop.test^$removeparam=ref_src\n"
      "||csp.test^$csp=script-src 'none'\n"});
  ASSERT_TRUE(engine);
  std::string rewritten;
  MatchResult m = engine->CheckWithRewrite("https://shop.test/item?id=1&ref_src=x",
                                           "https://shop.test/", "document", &rewritten);
  EXPECT_FALSE(m.block);
  EXPECT_EQ(rewritten, "https://shop.test/item?id=1");
  rewritten.clear();
  engine->CheckWithRewrite("https://shop.test/item?id=1", "https://shop.test/", "document",
                           &rewritten);
  EXPECT_TRUE(rewritten.empty());
  EXPECT_TRUE(Contains(engine->Csp("https://csp.test/", "https://csp.test/", "document"),
                       "script-src 'none'"));
  EXPECT_TRUE(engine->Csp("https://other.test/", "https://other.test/", "document").empty());
}

TEST(ShieldsV2, CosmeticJsonProceduralAndGeneric) {
  auto engine = Engine::FromLists(std::vector<std::string_view>{
      "site.test##.banner\n"
      "site.test##div:has-text(Sponsored)\n"
      "##.generic-ad\n"
      "###generic-id\n"});
  ASSERT_TRUE(engine);
  const std::string json = engine->CosmeticJson("https://site.test/");
  EXPECT_TRUE(Contains(json, "\"hide\""));
  EXPECT_TRUE(Contains(json, ".banner"));
  EXPECT_TRUE(Contains(json, "has-text"));
  EXPECT_TRUE(Contains(json, "Sponsored"));
  const auto generic = engine->HiddenClassIdSelectors({"generic-ad", "other"}, {"generic-id"}, {});
  ASSERT_EQ(generic.size(), 2u);
  // An exception for one of them removes it.
  const auto excepted =
      engine->HiddenClassIdSelectors({"generic-ad"}, {"generic-id"}, {".generic-ad"});
  ASSERT_EQ(excepted.size(), 1u);
  EXPECT_EQ(excepted[0], "#generic-id");
}

// The custom-allow engine (shields_feature.cc RebuildCustom): the user's @@
// rules plus rules matching every URL report the exception.
TEST(ShieldsV2, CustomAllowProbe) {
  auto engine = Engine::FromLists(std::vector<std::string_view>{"@@||ok.test^\n|http\n|ws\n"});
  ASSERT_TRUE(engine);
  MatchResult m = engine->Check("https://ok.test/a.js", "https://site.test/", "script", false);
  EXPECT_TRUE(m.exception);
  EXPECT_FALSE(m.block);
  m = engine->Check("https://other.test/a.js", "https://site.test/", "script", false);
  EXPECT_FALSE(m.exception);
  EXPECT_TRUE(m.block);
  EXPECT_FALSE(engine->Check("wss://other.test/s", "https://site.test/", "websocket", false).exception);
}

TEST(ShieldsV2, ValidateRule) {
  EXPECT_EQ(ValidateRule("").kind, RuleKind::kSkip);
  EXPECT_EQ(ValidateRule("! comment").kind, RuleKind::kSkip);
  EXPECT_EQ(ValidateRule("||ads.example^").kind, RuleKind::kNetwork);
  EXPECT_EQ(ValidateRule("example.com##.ad").kind, RuleKind::kCosmeticSite);
  EXPECT_EQ(ValidateRule("##.ad").kind, RuleKind::kCosmeticGeneric);
  EXPECT_EQ(ValidateRule("example.com##+js(nobab)").kind, RuleKind::kScriptlet);
  EXPECT_EQ(ValidateRule("example.com##div:has-text(Ad)").kind, RuleKind::kProcedural);
  EXPECT_EQ(ValidateRule("example.com#@#.ad").kind, RuleKind::kException);
  const RuleCheck bad = ValidateRule("example.com##[");
  EXPECT_EQ(bad.kind, RuleKind::kInvalid);
  EXPECT_FALSE(bad.error.empty());
  EXPECT_EQ(ValidateRule("||x^$unknownoption").kind, RuleKind::kInvalid);
  EXPECT_EQ(ValidateRule(std::string("a.com##.x\xff")).kind, RuleKind::kInvalid);
}

TEST(ShieldsV2, StaticScripts) {
  EXPECT_TRUE(Contains(std::string(AgentScript()), "veyraShieldsAgent"));
  EXPECT_TRUE(Contains(std::string(PickerScript()), "veyraPicker"));
}

// The service splits the bundled lists' +js rules into the renderer payload.
TEST(ShieldsV2, ServicePayload) {
  std::random_device rd;
  const auto data = std::filesystem::temp_directory_path() /
                    ("veyra-shields-v2-" + std::to_string(rd()));
  std::filesystem::create_directories(data);
  {
    ShieldsService service;
    service.SetExtraRulesForTesting("unit.test##+js(set-constant, unitTestFlag, true)\n");
    service.Init(VEYRA_SHIELDS_RESOURCES, Utf8(data), 0);
    service.FlushForTesting();
    ASSERT_TRUE(service.standard_ready());
    const ScriptletPayloadInfo p = service.scriptlet_payload();
    EXPECT_GT(p.generation, 0u);
    ASSERT_TRUE(p.data);
    auto sections = DecodeScriptletPayload(*p.data);
    ASSERT_TRUE(sections);
    bool trusted = false;
    bool extra = false;
    for (const ScriptletSection& s : *sections) {
      trusted |= s.trusted && !s.text.empty();
      extra |= Contains(s.text, "unitTestFlag");
      // Network engines have no +js rules: everything here is a scriptlet rule.
      EXPECT_FALSE(Contains(s.text, "\n||")) << "network rule in the payload";
    }
    EXPECT_TRUE(trusted) << "uBlock Origin lists' scriptlets missing";
    EXPECT_TRUE(extra);
    service.Shutdown();
  }
  std::error_code ec;
  std::filesystem::remove_all(data, ec);
}
