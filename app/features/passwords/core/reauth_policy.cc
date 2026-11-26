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

}  // namespace veyra::passwords
