// The Shields CefResourceRequestHandler (IO thread): network blocking
// (SHLD-001), redirect resources, tracking-parameter stripping on main-frame
// navigations (PRIV-012), Sec-GPC (PRIV-013) and per-tab counters (SHLD-004).
// One instance per Shields feature (= per profile), shared by every window of
// that profile. Never blocks a tab's main-frame document (v1).

#pragma once

#include <memory>
#include <string>

#include "app/features/shields/shields_state.h"
#include "include/cef_resource_handler.h"
#include "include/cef_resource_request_handler.h"

namespace veyra {

// Serves a fixed in-memory response (redirect resources, the offline
// Shields test pages).
class StaticResourceHandler : public CefResourceHandler {
 public:
  StaticResourceHandler(std::string mime, std::string body, int status = 200,
                        CefResponse::HeaderMap extra_headers = {});

  bool Open(CefRefPtr<CefRequest> request, bool& handle_request,
            CefRefPtr<CefCallback> callback) override;
  void GetResponseHeaders(CefRefPtr<CefResponse> response, int64_t& response_length,
                          CefString& redirect_url) override;
  bool Read(void* data_out, int bytes_to_read, int& bytes_read,
            CefRefPtr<CefResourceReadCallback> callback) override;
  void Cancel() override {}

 private:
  std::string mime_;
  std::string body_;
  int status_;
  CefResponse::HeaderMap headers_;
  size_t offset_ = 0;
  IMPLEMENT_REFCOUNTING(StaticResourceHandler);
};

class ShieldsRequestHandler : public CefResourceRequestHandler {
 public:
  explicit ShieldsRequestHandler(std::shared_ptr<ShieldsState> state, bool test_mode);

  ReturnValue OnBeforeResourceLoad(CefRefPtr<CefBrowser> browser,
                                   CefRefPtr<CefFrame> frame,
                                   CefRefPtr<CefRequest> request,
                                   CefRefPtr<CefCallback> callback) override;
  CefRefPtr<CefResourceHandler> GetResourceHandler(CefRefPtr<CefBrowser> browser,
                                                   CefRefPtr<CefFrame> frame,
                                                   CefRefPtr<CefRequest> request) override;
  void OnResourceRedirect(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                          CefRefPtr<CefRequest> request, CefRefPtr<CefResponse> response,
                          CefString& new_url) override;

 private:
  bool IsPrivate(CefRefPtr<CefBrowser> browser);

  std::shared_ptr<ShieldsState> state_;
  const bool test_mode_;
  IMPLEMENT_REFCOUNTING(ShieldsRequestHandler);
};

// adblock-rust request type name for a CEF resource type.
const char* ShieldsRequestType(cef_resource_type_t type);

// Offline test site for --veyra-shields-test (served by GetResourceHandler).
inline constexpr char kShieldsTestOrigin[] = "http://site.shields.test";
CefRefPtr<CefResourceHandler> ShieldsTestResource(CefRefPtr<CefRequest> request);

}  // namespace veyra
