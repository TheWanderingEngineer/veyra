#include "app/core/media_commands.h"

#include <cmath>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

#include "app/core/devtools_call.h"
#include "app/features/vault/clipboard.h"
#include "include/base/cef_logging.h"
#include "include/cef_image.h"

namespace veyra::media_commands {
namespace {

std::string ReportOf(CefRefPtr<CefValue> value, const std::string& error) {
  if (value && value->GetType() == VTYPE_STRING) return value->GetString().ToString();
  return error.empty() ? std::string("no value") : "error: " + error;
}

class CopyImageCallback : public CefDownloadImageCallback {
 public:
  explicit CopyImageCallback(std::function<void(bool)> done) : done_(std::move(done)) {}

  void OnDownloadImageFinished(const CefString& image_url, int http_status_code,
                               CefRefPtr<CefImage> image) override {
    bool ok = false;
    int width = 0;
    int height = 0;
    if (image && !image->IsEmpty()) {
      CefRefPtr<CefBinaryValue> png = image->GetAsPNG(1.0f, /*with_transparency=*/true, width, height);
      if (png && png->GetSize() > 0) {
        std::vector<uint8_t> bytes(png->GetSize());
        png->GetData(bytes.data(), bytes.size(), 0);
        ok = vault::clipboard::WriteImage(bytes);
      }
    }
    if (ok) {
      LOG(INFO) << "Copy Image: " << width << "x" << height;
    } else {
      LOG(WARNING) << "Copy Image failed (HTTP " << http_status_code << (image ? "" : ", no image") << ")";
    }
    if (done_) done_(ok);
  }

 private:
  std::function<void(bool)> done_;
  IMPLEMENT_REFCOUNTING(CopyImageCallback);
};

}  // namespace

alloy_menu::MediaState StateOf(int f) {
  alloy_menu::MediaState s;
  s.in_error = (f & CM_MEDIAFLAG_IN_ERROR) != 0;
  s.can_loop = (f & CM_MEDIAFLAG_CAN_LOOP) != 0;
  s.loop = (f & CM_MEDIAFLAG_LOOP) != 0;
  s.can_toggle_controls = (f & CM_MEDIAFLAG_CAN_TOGGLE_CONTROLS) != 0;
  s.controls = (f & CM_MEDIAFLAG_CONTROLS) != 0;
  s.can_picture_in_picture = (f & CM_MEDIAFLAG_CAN_PICTURE_IN_PICTURE) != 0;
  s.picture_in_picture = (f & CM_MEDIAFLAG_PICTURE_IN_PICTURE) != 0;
  return s;
}

void Run(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, CefRefPtr<CefContextMenuParams> params,
         int command, std::function<void(const std::string&)> done) {
  if (!browser || !params) return;
  const alloy_menu::MediaAction action = alloy_menu::MediaActionFor(command, StateOf(params->GetMediaStateFlags()));
  if (action.command == 0) return;
  // The menu's point is in DIPs of the page's view (subframes included);
  // the page's CSS pixels are DIPs divided by the zoom factor.
  const double zoom = std::pow(1.2, browser->GetHost()->GetZoomLevel());
  const double x = params->GetXCoord() / (zoom > 0 ? zoom : 1);
  const double y = params->GetYCoord() / (zoom > 0 ? zoom : 1);
  const std::string source = params->GetSourceUrl().ToString();
  CefRefPtr<CefFrame> subframe = frame && !frame->IsMain() ? frame : nullptr;
  devtools::Evaluate(
      browser, alloy_menu::MediaScript(action, x, y, source), /*user_gesture=*/true,
      [action, source, subframe, done](CefRefPtr<CefValue> value, const std::string& error) {
        std::string report = ReportOf(value, error);
        if ((report == "frame" || report == "none") && subframe && subframe->IsValid()) {
          // A cross-origin frame the top document cannot reach: the script
          // runs in that frame, without the point.
          const double nan = std::numeric_limits<double>::quiet_NaN();
          subframe->ExecuteJavaScript(alloy_menu::MediaScript(action, nan, nan, source), subframe->GetURL(), 0);
          report += " (ran in the subframe)";
        }
        LOG(INFO) << "Media command: " << report;
        if (done) done(report);
      });
}

void CopyImage(CefRefPtr<CefBrowser> browser, const std::string& url, std::function<void(bool)> done) {
  if (!browser || !alloy_menu::IsCopyableImageUrl(url)) {
    if (done) done(false);
    return;
  }
  browser->GetHost()->DownloadImage(url, /*is_favicon=*/false, /*max_image_size=*/0, /*bypass_cache=*/false,
                                    new CopyImageCallback(std::move(done)));
}

}  // namespace veyra::media_commands
