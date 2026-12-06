// macOS: no page thumbnails (app/platform/thumbnail.h explains why). The
// hover cards show the site's icon instead.
//
// Covers: TAB-008

#include "app/platform/thumbnail.h"

namespace veyra::platform {

bool CanCaptureThumbnails() { return false; }

bool CaptureWindowRegion(CefWindowHandle, const CefRect&, CapturedPixels*) { return false; }

std::string EncodeThumbnailJpeg(const CapturedPixels&, int, int, int) { return {}; }

}  // namespace veyra::platform
