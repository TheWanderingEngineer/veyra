#include "app/core/tab_browser.h"

#include <utility>

#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_task.h"
#include "include/views/cef_browser_view.h"
#include "include/wrapper/cef_closure_task.h"

namespace veyra {
namespace {

class TabViewDelegate : public CefBrowserViewDelegate {
 public:
  cef_runtime_style_t GetBrowserRuntimeStyle() override { return CEF_RUNTIME_STYLE_CHROME; }
  // Web popups never get here (VeyraWindow::OnBeforePopup opens them as
  // tabs); DevTools gets CEF's own top-level window (false).
  bool OnPopupBrowserViewCreated(CefRefPtr<CefBrowserView>, CefRefPtr<CefBrowserView>, bool) override {
    return false;
  }

 private:
  IMPLEMENT_REFCOUNTING(TabViewDelegate);
};

// One tab's own window (macOS, see tab_browser.h). Kept alive by CEF while
// the window exists.
class TabWindowDelegate : public CefWindowDelegate {
 public:
  TabWindowDelegate(CefRefPtr<CefWindow> parent,
                    CefWindowHandle container,
                    CefRefPtr<CefBrowserView> view,
                    std::function<void(bool)> on_activation)
      : parent_(std::move(parent)),
        container_(container),
        view_(std::move(view)),
        on_activation_(std::move(on_activation)) {}

  void OnWindowCreated(CefRefPtr<CefWindow> window) override {
    window_ = window;
    platform::AdoptTabWindow(container_, window);
    // The browser is created when its view joins the window: in the next
    // task, so OnAfterCreated comes after this window's creation has
    // unwound, as for a browser made with CefBrowserHost::CreateBrowser.
    CefPostTask(TID_UI, base::BindOnce(&TabWindowDelegate::AddView, CefRefPtr<TabWindowDelegate>(this)));
  }

  void OnWindowDestroyed(CefRefPtr<CefWindow> window) override {
    platform::ForgetTabWindow(window);
    view_ = nullptr;
    window_ = nullptr;
    parent_ = nullptr;
  }

  CefRefPtr<CefWindow> GetParentWindow(CefRefPtr<CefWindow>, bool* is_menu, bool* can_activate_menu) override {
    *is_menu = false;  // Clipped to nothing, moved with the parent, never a menu.
    *can_activate_menu = true;
    return parent_;
  }

  bool IsFrameless(CefRefPtr<CefWindow>) override { return true; }
  // The click that moves the keys from the sidebar into the page must reach
  // the page: to the user the window is active already. Chromium drops such
  // an activation click otherwise (RenderWidgetHostViewCocoa
  // -acceptsFirstMouse:; spike: the first click into the page was lost).
  cef_state_t AcceptsFirstMouse(CefRefPtr<CefWindow>) override { return STATE_ENABLED; }
  bool CanResize(CefRefPtr<CefWindow>) override { return false; }
  bool CanMaximize(CefRefPtr<CefWindow>) override { return false; }
  bool CanMinimize(CefRefPtr<CefWindow>) override { return false; }
  // Veyra closes it (platform::DestroyTabWindow) once the browser may go.
  bool CanClose(CefRefPtr<CefWindow>) override { return true; }
  CefRect GetInitialBounds(CefRefPtr<CefWindow>) override {
    const CefRect r = platform::TabContainerScreenRect(container_);
    return r.IsEmpty() ? CefRect(0, 0, 800, 600) : r;
  }
  cef_show_state_t GetInitialShowState(CefRefPtr<CefWindow>) override { return CEF_SHOW_STATE_HIDDEN; }
  cef_runtime_style_t GetWindowRuntimeStyle() override { return CEF_RUNTIME_STYLE_CHROME; }
  void OnWindowActivationChanged(CefRefPtr<CefWindow>, bool active) override {
    if (on_activation_) on_activation_(active);
  }

 private:
  void AddView() {
    if (!window_ || window_->IsClosed() || !view_) return;
    window_->AddChildView(view_);  // Creates the browser (OnAfterCreated).
  }

  CefRefPtr<CefWindow> parent_;
  const CefWindowHandle container_;
  CefRefPtr<CefBrowserView> view_;
  std::function<void(bool)> on_activation_;
  CefRefPtr<CefWindow> window_;

  IMPLEMENT_REFCOUNTING(TabWindowDelegate);
};

}  // namespace

bool CreateTabBrowser(TabBrowserParams p) {
  if (!p.container) return false;
  if (p.style == CEF_RUNTIME_STYLE_CHROME && platform::TabsAreOwnWindows()) {
    if (!p.window) return false;
    CefRefPtr<CefBrowserView> view = CefBrowserView::CreateBrowserView(
        p.client, p.url, p.settings, p.extra_info, p.context, new TabViewDelegate());
    if (!view) return false;
    CefWindow::CreateTopLevelWindow(
        new TabWindowDelegate(p.window, p.container->handle(), view, std::move(p.on_activation)));
    return true;
  }
  CefWindowInfo info;
  platform::ConfigureTabWindow(info, *p.container, p.visible);
  info.runtime_style = p.style;
  return CefBrowserHost::CreateBrowser(info, p.client, p.url, p.settings, p.extra_info, p.context);
}

}  // namespace veyra
