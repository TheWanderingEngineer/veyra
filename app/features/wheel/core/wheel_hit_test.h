// Quick Wheel (UI-060): what is under a point of a page when no context menu tells (the Mac trackpad gesture,
// core/finger_hold.h). The browser runs HitTestScript in the page's main frame (DevTools Runtime.evaluate, no event
// reaches the page) and reads its JSON reply with ParseHitTest. CEF-free; unit tested in
// tests/unit/wheel_finger_test.cc.
//
// The reply is page-controlled input: it only picks the ring (link / image / video / text / page) and the address
// an action uses, exactly what the page could put under a right click anyway. Sizes are bounded, wrong types ignored.
// Not seen: the inside of iframes (the frame's element is the page), closed shadow roots.

#pragma once

#include <string>
#include <string_view>

namespace veyra::wheel {

struct HitTest {
  bool editable = false;    // A text field or editable content (no ring there).
  std::string link;         // The link's address ("" when none).
  std::string link_text;
  bool image = false;
  bool video = false;
  std::string src;          // The image's / video's source.
  bool image_pixels = false;  // The image has loaded pixels.
  bool media_error = false;   // The video failed to load.
  std::string selection;    // Selected text under the point ("" when the point is not on the selection).
};

// The script for CSS point (x, y) of the top document (viewport coordinates). It evaluates to a JSON string.
std::string HitTestScript(double x, double y);
// False for anything that is not the script's JSON object.
bool ParseHitTest(std::string_view json, HitTest* out);

}  // namespace veyra::wheel
