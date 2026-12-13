// Veyra Agent Connector (AGT-*, docs/bridge/agent.md): risk classes of tools and the user's per-class policy.
// CEF-free (unit tested in tests/unit/agent_core_test.cc).

#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace veyra::agent {

// How much a tool can change. Every tool declares one (ToolSpec::risk); a tool may raise it for one call
// (ToolSpec::risk_of, e.g. closing several tabs, anything on a checkout page).
//   kRead       reads state, changes nothing the user would notice (list tabs, read a page, a screenshot)
//   kAct        changes something small and easy to undo (open/activate/pin a tab, scroll, click, type)
//   kSensitive  hard to undo, reaches other devices or people, or weakens protection (delete anything, change a
//               setting, close several tabs, Shields off for a site, send a tab, submit a form, downloads,
//               anything on a payment page)
enum class Risk { kRead = 0, kAct = 1, kSensitive = 2 };

// What happens when a tool of a class is called: kAllow runs it, kAsk shows an approval card first
// (Allow once / Allow for this session / Deny; no answer within the timeout = Deny).
enum class Decision { kAllow = 0, kAsk = 1 };

// "read" / "act" / "sensitive".
std::string_view RiskName(Risk risk);
std::optional<Risk> ParseRisk(std::string_view name);
std::string_view DecisionName(Decision d);  // "allow" / "ask"
std::optional<Decision> ParseDecision(std::string_view name);

// The user's policy (Settings -> Claude & agents -> Permissions). Defaults: read = Allow, act = Allow,
// sensitive = Ask, Vault and Stash content = Ask.
struct Policy {
  Decision read = Decision::kAllow;
  Decision act = Decision::kAllow;
  Decision sensitive = Decision::kAsk;
  // Reading the content of the user's Vault notes and Stash items (note text, Stash text, note previews,
  // searching note text; security audit S6): a page Claude reads could otherwise talk it into reading a private
  // note and carrying it off in a URL. Names, lists and other metadata stay plain reads.
  Decision vault_content = Decision::kAsk;

  Decision For(Risk risk) const {
    switch (risk) {
      case Risk::kRead: return read;
      case Risk::kAct: return act;
      case Risk::kSensitive: return sensitive;
    }
    return Decision::kAsk;
  }

  // The decision for one call. A call that reads Vault/Stash content asks if either its class or the Vault
  // content setting asks (the stricter wins): "Sensitive actions: Allow" never opens Vault notes, and "Vault
  // content: Allow" opens nothing else.
  Decision Decide(Risk risk, bool reads_vault_content) const {
    const Decision d = For(risk);
    if (!reads_vault_content) return d;
    return d == Decision::kAsk || vault_content == Decision::kAsk ? Decision::kAsk : Decision::kAllow;
  }
};

// Pref keys (app/services/prefs; not synced: device-local, see agent_feature.cc).
inline constexpr char kPrefEnabled[] = "agent.enabled";            // bool, default false
inline constexpr char kPrefPort[] = "agent.port";                  // int, default kDefaultPort
inline constexpr char kPrefPolicyRead[] = "agent.policy.read";     // "allow" | "ask"
inline constexpr char kPrefPolicyAct[] = "agent.policy.act";
inline constexpr char kPrefPolicySensitive[] = "agent.policy.sensitive";
// "ask" (default) | "allow": Policy::vault_content. Like every agent.* pref, never changeable by the agent
// (agent_bridge.cc refuses any generic settings command whose key starts with "agent.").
inline constexpr char kPrefPolicyVaultContent[] = "agent.policy.vaultContent";
// Where Claude browses: "own" (its own window, default) or "current" (background tabs in the user's window).
inline constexpr char kPrefBrowsing[] = "agent.browsing";
inline bool IsValidBrowsingMode(std::string_view mode) { return mode == "own" || mode == "current"; }

// 127.0.0.1:47615 by default (unassigned by IANA, outside the Windows/macOS ephemeral ranges).
inline constexpr int kDefaultPort = 47615;
inline constexpr int kMinPort = 1024;
inline constexpr int kMaxPort = 65535;

}  // namespace veyra::agent
