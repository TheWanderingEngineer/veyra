// Covers: AGT-003 (tool input schemas), AGT-004 (bridge allowlist), AGT-006 (approval state machine), AGT-008
// (activity log, argument summaries without secrets), AGT-009 (rate limit), risk classes and policy.

#include <set>
#include <string>

#include "app/features/agent/core/activity_log.h"
#include "app/features/agent/core/allowlist.h"
#include "app/features/agent/core/approval.h"
#include "app/features/agent/core/json_write.h"
#include "app/features/agent/core/policy.h"
#include "app/features/agent/core/rate_limit.h"
#include "app/features/agent/core/schema.h"
#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::agent {
namespace {

json::Value J(const std::string& text) {
  std::optional<json::Value> v = json::Parse(text);
  EXPECT_TRUE(v.has_value()) << text;
  return v ? *v : json::Value();
}

std::string Check(const char* schema, const std::string& value) {
  std::string error;
  std::unique_ptr<Schema> s = Schema::Compile(schema, &error);
  EXPECT_TRUE(s) << error;
  if (!s) return "no schema";
  return s->Validate(J(value));
}

// ---- Policy

TEST(AgentPolicy, DefaultsAskOnlyForSensitive) {
  Policy p;
  EXPECT_EQ(p.For(Risk::kRead), Decision::kAllow);
  EXPECT_EQ(p.For(Risk::kAct), Decision::kAllow);
  EXPECT_EQ(p.For(Risk::kSensitive), Decision::kAsk);
}

// Security audit S6: reading Vault / Stash content asks by default, and the stricter of the call's class and the
// Vault content setting wins.
TEST(AgentPolicy, VaultContentAsksByDefault) {
  Policy p;
  EXPECT_EQ(p.vault_content, Decision::kAsk);
  EXPECT_EQ(p.Decide(Risk::kRead, true), Decision::kAsk);
  EXPECT_EQ(p.Decide(Risk::kRead, false), Decision::kAllow);  // Lists and metadata stay plain reads.
  EXPECT_EQ(p.Decide(Risk::kAct, false), Decision::kAllow);
  EXPECT_EQ(p.Decide(Risk::kSensitive, false), Decision::kAsk);
}

TEST(AgentPolicy, VaultContentCombinesStricterWins) {
  Policy p;
  // "Sensitive actions: Allow" does not open Vault content.
  p.sensitive = Decision::kAllow;
  EXPECT_EQ(p.Decide(Risk::kRead, true), Decision::kAsk);
  EXPECT_EQ(p.Decide(Risk::kSensitive, true), Decision::kAsk);
  EXPECT_EQ(p.Decide(Risk::kSensitive, false), Decision::kAllow);
  // "Vault content: Allow" lets content reads through without a card...
  p.vault_content = Decision::kAllow;
  EXPECT_EQ(p.Decide(Risk::kRead, true), Decision::kAllow);
  // ...but opens nothing else, and a class that asks still asks.
  p.sensitive = Decision::kAsk;
  EXPECT_EQ(p.Decide(Risk::kSensitive, true), Decision::kAsk);
  EXPECT_EQ(p.Decide(Risk::kSensitive, false), Decision::kAsk);
  p.read = Decision::kAsk;
  EXPECT_EQ(p.Decide(Risk::kRead, true), Decision::kAsk);
  EXPECT_EQ(p.Decide(Risk::kRead, false), Decision::kAsk);
}

TEST(AgentPolicy, VaultContentPrefIsTheConnectorsOwn) {
  // Every agent.* pref is refused to generic settings commands (agent_bridge.cc) and missing from the settings
  // catalog the agent sees (agent_tools_test.cc), so Claude cannot widen this one itself.
  EXPECT_EQ(std::string(kPrefPolicyVaultContent).rfind("agent.", 0), 0u);
  EXPECT_EQ(std::string(kPrefPolicyVaultContent), "agent.policy.vaultContent");
  EXPECT_FALSE(IsBridgeCommandAllowed("agent.set"));
}

TEST(AgentPolicy, NamesRoundTrip) {
  for (Risk r : {Risk::kRead, Risk::kAct, Risk::kSensitive}) EXPECT_EQ(ParseRisk(RiskName(r)), r);
  for (Decision d : {Decision::kAllow, Decision::kAsk}) EXPECT_EQ(ParseDecision(DecisionName(d)), d);
  EXPECT_FALSE(ParseRisk("Read"));
  EXPECT_FALSE(ParseDecision("deny"));
}

// ---- Schema

constexpr char kTabSchema[] =
    R"({"type":"object","properties":{"tab_id":{"type":"integer","minimum":1},"url":{"type":"string","maxLength":10},)"
    R"("mode":{"type":"string","enum":["a","b"]},"ids":{"type":"array","items":{"type":"integer"},"maxItems":2},)"
    R"("flag":{"type":"boolean"},"x":{"type":"number","minimum":0,"maximum":1.5}},"required":["url"]})";

TEST(AgentSchema, AcceptsValidArguments) {
  EXPECT_EQ(Check(kTabSchema, R"({"url":"a"})"), "");
  EXPECT_EQ(Check(kTabSchema, R"({"url":"a","tab_id":3,"mode":"b","ids":[1,2],"flag":true,"x":1.25})"), "");
  EXPECT_EQ(Check(kTabSchema, R"({"url":"a","tab_id":3.0})"), "");  // An integral number is an integer.
}

TEST(AgentSchema, RefusesBadArguments) {
  EXPECT_EQ(Check(kTabSchema, R"({})"), "url: required");
  EXPECT_EQ(Check(kTabSchema, R"({"url":"a","other":1})"), "other: unknown argument");
  EXPECT_EQ(Check(kTabSchema, R"({"url":5})"), "url: expected string");
  EXPECT_EQ(Check(kTabSchema, R"({"url":"01234567890"})"), "url: must be at most 10 bytes");
  EXPECT_EQ(Check(kTabSchema, R"({"url":"a","tab_id":0})"), "tab_id: must be at least 1");
  EXPECT_EQ(Check(kTabSchema, R"({"url":"a","tab_id":1.5})"), "tab_id: expected integer");
  EXPECT_EQ(Check(kTabSchema, R"({"url":"a","mode":"c"})"), "mode: must be one of \"a\", \"b\"");
  EXPECT_EQ(Check(kTabSchema, R"({"url":"a","ids":[1,2,3]})"), "ids: takes at most 2 items");
  EXPECT_EQ(Check(kTabSchema, R"({"url":"a","ids":[1,"2"]})"), "ids[1]: expected integer");
  EXPECT_EQ(Check(kTabSchema, R"({"url":"a","x":2})"), "x: must be at most 1.5");
  EXPECT_EQ(Check(kTabSchema, R"([])"), "arguments: expected object");
}

TEST(AgentSchema, AdditionalPropertiesCanBeAllowed) {
  EXPECT_EQ(Check(R"({"type":"object","properties":{},"additionalProperties":true})", R"({"z":1})"), "");
}

TEST(AgentSchema, NestedObjectsAndNullableTypes) {
  constexpr char s[] =
      R"({"type":"object","properties":{"card":{"type":"object","properties":{"title":{"type":"string"},)"
      R"("due":{"type":["string","null"]}},"required":["title"]}}})";
  EXPECT_EQ(Check(s, R"({"card":{"title":"x","due":null}})"), "");
  EXPECT_EQ(Check(s, R"({"card":{"due":"x"}})"), "card.title: required");
  EXPECT_EQ(Check(s, R"({"card":{"title":"x","y":1}})"), "card.y: unknown argument");
}

TEST(AgentSchema, CompileRefusesUncheckedKeywords) {
  std::string error;
  EXPECT_FALSE(Schema::Compile(R"({"type":"object","properties":{"a":{"type":"string","pattern":"x"}}})", &error));
  EXPECT_NE(error.find("unsupported keyword pattern"), std::string::npos) << error;
  EXPECT_FALSE(Schema::Compile(R"({"type":"string"})", &error));  // The root must be an object.
  EXPECT_FALSE(Schema::Compile(R"({"type":"object","required":["a"]})", &error));
  EXPECT_FALSE(Schema::Compile(R"({"type":"object","properties":{"a":{}}})", &error));  // Missing type.
  EXPECT_FALSE(Schema::Compile(R"({"type":"wat"})", &error));
  EXPECT_FALSE(Schema::Compile("{", &error));
  EXPECT_TRUE(Schema::Compile(R"({"type":"object","description":"d","properties":{"a":{"type":"string",)"
                              R"("description":"x","default":"y","format":"uri"}}})",
                              &error))
      << error;
}

// ---- Allowlist

TEST(AgentAllowlist, ListHasNoDuplicatesAndNothingForbidden) {
  std::set<std::string_view> seen;
  for (std::string_view cmd : AllowedCommands()) {
    EXPECT_TRUE(seen.insert(cmd).second) << "duplicate " << cmd;
    EXPECT_FALSE(IsForbiddenCommand(cmd)) << cmd;
    EXPECT_TRUE(IsBridgeCommandAllowed(cmd)) << cmd;
  }
}

TEST(AgentAllowlist, ForbiddenAreasStayClosed) {
  for (const char* cmd : {"passwords.list", "passwords.reveal", "profiles.create", "agent.answer", "agent.set",
                          "extensions.remove", "app.quit", "events.subscribe", "ui.ready", "sync.recoveryKit",
                          "sync.exportSecret", "vault.testReset", "wheel.testHold", "bookmarks.export",
                          "settings.import", "sync.pairingCode", "privacy.clearCookies", "sync.deviceToken", "vpn.set",
                          "vpn.status", "vpn.list", "vpn.import"}) {
    EXPECT_TRUE(IsForbiddenCommand(cmd)) << cmd;
    EXPECT_FALSE(IsBridgeCommandAllowed(cmd)) << cmd;
  }
  EXPECT_FALSE(IsBridgeCommandAllowed(""));
  EXPECT_FALSE(IsBridgeCommandAllowed("tabs.close"));  // Not listed: tools use tabs.closeMany.
  EXPECT_TRUE(IsBridgeCommandAllowed("tabs.pin"));
}

TEST(AgentAllowlist, WindowCommands) {
  EXPECT_TRUE(IsWindowCommand("tabs.pin"));
  EXPECT_TRUE(IsWindowCommand("groups.create"));
  EXPECT_TRUE(IsWindowCommand("nav.back"));
  EXPECT_FALSE(IsWindowCommand("session.reopen"));
  EXPECT_FALSE(IsWindowCommand("tabsx.pin"));
}

// ---- Approvals

TEST(AgentApproval, AnswersRunOnceAndSessionAllowanceSticks) {
  ApprovalQueue q(1000);
  std::vector<Answer> got;
  PendingApproval card;
  card.tool = "delete_bookmark";
  const int64_t a = q.Add(card, 0, [&](Answer x) { got.push_back(x); });
  const int64_t b = q.Add(card, 0, [&](Answer x) { got.push_back(x); });
  EXPECT_NE(a, b);
  EXPECT_EQ(q.size(), 2u);
  EXPECT_FALSE(q.AllowedForSession("delete_bookmark"));
  EXPECT_TRUE(q.Resolve(a, Answer::kAllowSession));
  EXPECT_FALSE(q.Resolve(a, Answer::kDeny));  // Already answered.
  EXPECT_TRUE(q.AllowedForSession("delete_bookmark"));
  EXPECT_TRUE(q.Resolve(b, Answer::kDeny));
  ASSERT_EQ(got.size(), 2u);
  EXPECT_EQ(got[0], Answer::kAllowSession);
  EXPECT_EQ(got[1], Answer::kDeny);
  EXPECT_FALSE(q.Resolve(999, Answer::kAllowOnce));
  q.ResetSession();
  EXPECT_FALSE(q.AllowedForSession("delete_bookmark"));
}

TEST(AgentApproval, TimeoutDeniesAndCancelAllClears) {
  ApprovalQueue q(1000);
  std::vector<Answer> got;
  PendingApproval card;
  card.tool = "t";
  q.Add(card, 0, [&](Answer x) { got.push_back(x); });
  q.Add(card, 500, [&](Answer x) { got.push_back(x); });
  EXPECT_EQ(q.NextDeadline(), 1000);
  EXPECT_EQ(q.Expire(999), 0);
  EXPECT_EQ(q.Expire(1000), 1);
  ASSERT_EQ(got.size(), 1u);
  EXPECT_EQ(got[0], Answer::kTimeout);
  EXPECT_FALSE(IsAllowed(Answer::kTimeout));
  q.Add(card, 600, [&](Answer x) { got.push_back(x); });
  q.Resolve(q.Pending().front().id, Answer::kAllowSession);
  EXPECT_TRUE(q.AllowedForSession("t"));
  q.CancelAll();
  EXPECT_EQ(q.size(), 0u);
  EXPECT_FALSE(q.AllowedForSession("t"));  // Stop forgets "Allow for this session".
  EXPECT_EQ(got.back(), Answer::kCancelled);
  EXPECT_EQ(q.NextDeadline(), 0);
}

TEST(AgentApproval, TooManyPendingAreDenied) {
  ApprovalQueue q;
  int denied = 0;
  for (size_t i = 0; i < ApprovalQueue::kMaxPending + 2; ++i) {
    q.Add({}, 0, [&](Answer x) { denied += x == Answer::kDeny; });
  }
  EXPECT_EQ(q.size(), ApprovalQueue::kMaxPending);
  EXPECT_EQ(denied, 2);
}

TEST(AgentApproval, ParseAnswer) {
  EXPECT_EQ(ParseAnswer("once"), Answer::kAllowOnce);
  EXPECT_EQ(ParseAnswer("session"), Answer::kAllowSession);
  EXPECT_EQ(ParseAnswer("deny"), Answer::kDeny);
  EXPECT_FALSE(ParseAnswer("timeout"));
  EXPECT_FALSE(ParseAnswer("allow"));
}

// ---- Activity log

TEST(AgentActivity, KeepsTheLast500NewestFirst) {
  ActivityLog log;
  for (int i = 0; i < 510; ++i) {
    ActivityEntry e;
    e.tool = "t" + std::to_string(i);
    log.Add(e);
  }
  EXPECT_EQ(log.size(), ActivityLog::kMaxEntries);
  std::vector<ActivityEntry> recent = log.Recent(3);
  ASSERT_EQ(recent.size(), 3u);
  EXPECT_EQ(recent[0].tool, "t509");
  EXPECT_EQ(recent[2].tool, "t507");
  log.Clear();
  EXPECT_EQ(log.size(), 0u);
}

TEST(AgentActivity, ArgsSummaryHidesTypedTextAndSecrets) {
  const std::string s =
      ArgsSummary(J(R"({"tab_id":3,"text":"hunter2","url":"https://a.example/","api_key":"k","ids":[1,2]})"));
  EXPECT_EQ(s.find("hunter2"), std::string::npos) << s;
  EXPECT_EQ(s.find("\"k\""), std::string::npos) << s;
  EXPECT_NE(s.find("tab_id=3"), std::string::npos) << s;
  EXPECT_NE(s.find("url=\"https://a.example/\""), std::string::npos) << s;
  EXPECT_NE(s.find("ids=[2 items]"), std::string::npos) << s;
  EXPECT_EQ(ArgsSummary(J("{}")), "");
  std::string long_value(1000, 'x');
  EXPECT_LE(ArgsSummary(J("{\"a\":\"" + long_value + "\",\"b\":\"" + long_value + "\"}")).size(), 260u);
}

// ---- Rate limit

TEST(AgentRateLimit, BurstThenSteadyRate) {
  RateLimiter r(20, 40);
  int ok = 0;
  for (int i = 0; i < 100; ++i) ok += r.Take(1000);
  EXPECT_EQ(ok, 40);
  EXPECT_FALSE(r.Take(1000));
  EXPECT_TRUE(r.Take(1050));  // 50 ms = one more call at 20/s.
  EXPECT_FALSE(r.Take(1050));
  ok = 0;
  for (int i = 0; i < 100; ++i) ok += r.Take(3050);  // Refilled to the burst size, not beyond.
  EXPECT_EQ(ok, 40);
}

// ---- JSON output

TEST(AgentJson, WriteRoundTripsAndTruncatesUtf8Safely) {
  const std::string text = R"({"a":[1,2.5,true,null,"x\"y"],"b":{"c":-3}})";
  EXPECT_EQ(json::Write(J(text)), text);
  std::string s = "ab\xC3\xA9";  // "abé"
  EXPECT_TRUE(json::TruncateUtf8(&s, 3));
  EXPECT_EQ(s, "ab");
  std::string t = "abc";
  EXPECT_FALSE(json::TruncateUtf8(&t, 3));
}

}  // namespace
}  // namespace veyra::agent
