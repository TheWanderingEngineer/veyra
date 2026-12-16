#include "app/features/passwords/core/reauth_policy.h"

namespace veyra::passwords {

ReauthStep FirstStep(HelloAvailability availability) {
  return availability == HelloAvailability::kAvailable ? ReauthStep::kUseHello
                                                       : ReauthStep::kUsePasswordPrompt;
}

ReauthStep AfterHello(HelloResult result) {
  switch (result) {
    case HelloResult::kVerified:
      return ReauthStep::kSucceeded;
    case HelloResult::kCanceled:
      return ReauthStep::kCancelled;  // The user's answer: no second prompt.
    case HelloResult::kRetriesExhausted:
      return ReauthStep::kFailed;  // Too many wrong tries: not another way in.
    case HelloResult::kDeviceNotPresent:
    case HelloResult::kNotConfiguredForUser:
    case HelloResult::kDisabledByPolicy:
    case HelloResult::kDeviceBusy:
    case HelloResult::kError:
      // Hello could not ask (the reader went away, policy changed, the call failed): the account
      // password still can.
      return ReauthStep::kUsePasswordPrompt;
  }
  return ReauthStep::kFailed;
}

std::string ReauthReason(ReauthAction action, bool mac) {
  if (mac) {
    switch (action) {
      case ReauthAction::kShow: return "show a saved password";
      case ReauthAction::kCopy: return "copy a saved password";
      case ReauthAction::kEdit: return "change a saved password";
      case ReauthAction::kExport: return "export your saved passwords";
    }
    return "show a saved password";
  }
  switch (action) {
    case ReauthAction::kShow: return "Veyra needs to confirm it's you to show a saved password.";
    case ReauthAction::kCopy: return "Veyra needs to confirm it's you to copy a saved password.";
    case ReauthAction::kEdit: return "Veyra needs to confirm it's you to change a saved password.";
    case ReauthAction::kExport: return "Veyra needs to confirm it's you to export your saved passwords.";
  }
  return "Veyra needs to confirm it's you to show or change saved passwords.";
}

bool IsGraceChoice(int64_t minutes) {
  for (int m : kGraceChoicesMinutes) {
    if (m == minutes) return true;
  }
  return false;
}

int NormalizeGraceMinutes(int64_t minutes) {
  return IsGraceChoice(minutes) ? static_cast<int>(minutes) : kDefaultGraceMinutes;
}

bool GraceCovers(int64_t now_ms, int64_t until_ms, uint64_t granted_epoch, uint64_t current_epoch) {
  return until_ms > 0 && now_ms < until_ms && granted_epoch == current_epoch;
}

int64_t GraceEnds(int64_t now_ms, int grace_minutes) {
  return now_ms + static_cast<int64_t>(NormalizeGraceMinutes(grace_minutes)) * 60 * 1000;
}

}  // namespace veyra::passwords
