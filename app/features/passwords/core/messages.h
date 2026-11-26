// Process message names between the renderer-side login form watch (password_renderer.cc) and the
// passwords feature (passwords_feature.cc). Arguments: docs/bridge/passwords.md, "Renderer
// messages". Everything a renderer sends is untrusted; the browser takes the origin from the frame.

#pragma once

#include <cstddef>

namespace veyra::passwords {

inline constexpr char kFormsMessage[] = "veyra.pwd.forms";        // renderer -> browser
inline constexpr char kFocusMessage[] = "veyra.pwd.focus";        // renderer -> browser
inline constexpr char kCaptureMessage[] = "veyra.pwd.capture";    // renderer -> browser
inline constexpr char kFillMessage[] = "veyra.pwd.fill";          // browser -> renderer
inline constexpr char kGeneratedMessage[] = "veyra.pwd.generated";  // browser -> renderer
inline constexpr char kScanMessage[] = "veyra.pwd.scan";            // browser -> renderer

// Longest username / password a message may carry (longer ones are dropped).
inline constexpr size_t kMaxFieldBytes = 1024;

}  // namespace veyra::passwords
