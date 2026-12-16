// The window side of the screenshot tool (PG-007, app/features/screenshot): which page a capture is of and where it
// is on screen. Everything else (the capture, the overlay, saving) lives in the feature.

#include "app/core/veyra_window.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {

bool VeyraWindow::ScreenshotTarget(int tab_id, CefRefPtr<CefBrowser>* browser, CefRect* area_screen,
                                   bool* is_private) {
  CEF_REQUIRE_UI_THREAD();
  if (!window_ || closing_ || !tab_area_) return false;
  Tab* tab = tab_id ? FindTabById(tab_id) : ActiveTab();
  if (!tab || !tab->browser || tab->closing || tab->lazy || tab->id != active_tab_id_) return false;
  const CefRect area = tab_area_->GetBoundsInScreen();
  if (area.width < 40 || area.height < 40) return false;
  *browser = tab->browser;
  *area_screen = area;
  *is_private = is_private_;
  return true;
}

}  // namespace veyra
