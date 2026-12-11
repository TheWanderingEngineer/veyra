#include "app/features/agent/core/policy.h"

namespace veyra::agent {

std::string_view RiskName(Risk risk) {
  switch (risk) {
    case Risk::kRead: return "read";
    case Risk::kAct: return "act";
    case Risk::kSensitive: return "sensitive";
  }
  return "sensitive";
}

std::optional<Risk> ParseRisk(std::string_view name) {
  if (name == "read") return Risk::kRead;
  if (name == "act") return Risk::kAct;
  if (name == "sensitive") return Risk::kSensitive;
  return std::nullopt;
}

std::string_view DecisionName(Decision d) { return d == Decision::kAllow ? "allow" : "ask"; }

std::optional<Decision> ParseDecision(std::string_view name) {
  if (name == "allow") return Decision::kAllow;
  if (name == "ask") return Decision::kAsk;
  return std::nullopt;
}

}  // namespace veyra::agent
