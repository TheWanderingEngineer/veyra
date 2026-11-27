#include "app/features/vault/vault_scheme.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <mutex>
#include <set>
#include <string>

#include "app/core/internal_pages.h"
#include "app/features/feature.h"
#include "app/features/vault/core/chunk_layout.h"
#include "app/features/vault/vault_service.h"
#include "include/cef_parser.h"
#include "include/cef_resource_handler.h"
#include "include/cef_scheme.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra::vault {

namespace {

constexpr char kCsp[] =
    "default-src 'none'; img-src veyra://vault-file data:; media-src veyra://vault-file; style-src 'unsafe-inline'; "
    "sandbox";
// Chromium's PDF viewer runs in an extension frame of the document: no sandbox there (D-8).
constexpr char kPdfCsp[] = "default-src 'none'; img-src veyra://vault-file data:; style-src 'unsafe-inline'";

// What one response needs, filled on the UI thread (the engine lives there).
struct State {
  std::mutex lock;
  bool resolved = false, found = false, cancelled = false;
  ContentRef content;
  std::string type, name;
  int status = 200;
  uint64_t first = 0, last = 0;  // plaintext range served (inclusive), when size > 0
  uint64_t pos = 0;              // next plaintext byte to hand out
  std::shared_ptr<const Bytes> chunk;  // the chunk |chunk_index| (plaintext)
  uint32_t chunk_index = 0;
  bool failed = false;
};

std::string EncodeFilename(const std::string& name) {
  static const char* hex = "0123456789ABCDEF";
  std::string out;
  for (unsigned char c : name) {
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_') {
      out += static_cast<char>(c);
    } else {
      out += '%';
      out += hex[c >> 4];
      out += hex[c & 15];
    }
  }
  return out;
}

class VaultFileHandler : public CefResourceHandler {
 public:
  VaultFileHandler(std::string path, std::string range, std::string origin)
      : path_(std::move(path)), range_(std::move(range)), origin_(std::move(origin)), st_(std::make_shared<State>()) {}

  bool Open(CefRefPtr<CefRequest> request, bool& handle_request, CefRefPtr<CefCallback> callback) override {
    handle_request = false;
    auto st = st_;
    const std::string path = path_, range = range_;
    PostToUi([st, path, range, callback] {
      VaultEngine* engine = VaultService::Get().engine();
      {
        std::lock_guard<std::mutex> hold(st->lock);
        st->resolved = true;
        if (engine && engine->ResolveViewerPath(path, &st->content, &st->type, &st->name)) {
          st->found = true;
          const uint64_t size = st->content.plain_size;
          bool unsatisfiable = false;
          auto r = range.empty() ? std::nullopt : ParseRangeHeader(range, size, &unsatisfiable);
          if (unsatisfiable) {
            st->status = 416;
          } else if (r) {
            st->status = 206;
            st->first = r->first;
            st->last = r->last;
          } else {
            st->status = 200;
            st->first = 0;
            st->last = size ? size - 1 : 0;
          }
          st->pos = st->first;
        } else {
          st->status = 404;
        }
      }
      callback->Continue();
    });
    return true;
  }

  void GetResponseHeaders(CefRefPtr<CefResponse> response, int64_t& response_length, CefString&) override {
    std::lock_guard<std::mutex> hold(st_->lock);
    CefResponse::HeaderMap h;
    h.insert({"X-Content-Type-Options", "nosniff"});
    h.insert({"Cache-Control", "no-store"});
    h.insert({"Cross-Origin-Resource-Policy", "same-site"});
    h.insert({"Referrer-Policy", "no-referrer"});
    if (origin_ == "veyra://vault" || origin_ == "veyra://ui") h.insert({"Access-Control-Allow-Origin", origin_});
    if (!st_->found) {
      response->SetStatus(404);
      response->SetStatusText("Not Found");
      response->SetMimeType("text/plain");
      h.insert({"Content-Security-Policy", kCsp});
      response->SetHeaderMap(h);
      response_length = 0;
      return;
    }
    const uint64_t size = st_->content.plain_size;
    const bool pdf = st_->type == "application/pdf";
    h.insert({"Content-Security-Policy", pdf ? kPdfCsp : kCsp});
    h.insert({"Accept-Ranges", "bytes"});
    h.insert({"Content-Disposition", "inline; filename*=UTF-8''" + EncodeFilename(st_->name)});
    // CefResponse wants the bare MIME type and the charset apart.
    std::string mime = st_->type, charset;
    if (const size_t semi = mime.find(';'); semi != std::string::npos) {
      const size_t eq = mime.find('=', semi);
      if (eq != std::string::npos) charset = mime.substr(eq + 1);
      mime = mime.substr(0, semi);
    }
    response->SetMimeType(mime);
    if (!charset.empty()) response->SetCharset(charset);
    if (st_->status == 416) {
      response->SetStatus(416);
      response->SetStatusText("Range Not Satisfiable");
      h.insert({"Content-Range", "bytes */" + std::to_string(size)});
      response->SetHeaderMap(h);
      response_length = 0;
      return;
    }
    if (st_->status == 206) {
      response->SetStatus(206);
      response->SetStatusText("Partial Content");
      h.insert({"Content-Range", "bytes " + std::to_string(st_->first) + "-" + std::to_string(st_->last) + "/" +
                                     std::to_string(size)});
    } else {
      response->SetStatus(200);
      response->SetStatusText("OK");
    }
    response->SetHeaderMap(h);
    response_length = size == 0 ? 0 : static_cast<int64_t>(st_->last - st_->first + 1);
  }

  bool Read(void* data_out, int bytes_to_read, int& bytes_read, CefRefPtr<CefResourceReadCallback> callback) override {
    bytes_read = 0;
    std::unique_lock<std::mutex> hold(st_->lock);
    if (!st_->found || st_->status == 416 || st_->failed || st_->cancelled) return false;
    if (st_->content.plain_size == 0 || st_->pos > st_->last) return false;  // done
    const uint32_t want = static_cast<uint32_t>(st_->pos / kChunkSize);
    if (st_->chunk && st_->chunk_index == want) {
      bytes_read = Copy(*st_, data_out, bytes_to_read);
      return true;
    }
    // Fetch (cache or server), verify, decrypt on the UI thread; answer when it is there.
    auto st = st_;
    const ContentRef content = st_->content;
    hold.unlock();
    PostToUi([st, content, want, data_out, bytes_to_read, callback] {
      VaultEngine* engine = VaultService::Get().engine();
      if (!engine) {
        std::lock_guard<std::mutex> g(st->lock);
        st->failed = true;
        callback->Continue(-2);  // ERR_FAILED: the player shows an error
        return;
      }
      engine->ReadChunk(content, want, [st, content, want, data_out, bytes_to_read, callback](
                                           const TransferError& error, std::shared_ptr<const Bytes> plain) {
        std::lock_guard<std::mutex> g(st->lock);
        if (st->cancelled) return;
        if (!error.empty() || !plain) {
          // An AEAD or checksum failure ends the response: nothing wrong is ever served.
          st->failed = true;
          callback->Continue(-2);
          return;
        }
        st->chunk = plain;
        st->chunk_index = want;
        const int n = Copy(*st, data_out, bytes_to_read);
        callback->Continue(n);
        // Media read ahead: the next chunk is fetched now (it lands in the caches).
        if (static_cast<uint64_t>(want + 1) * kChunkSize <= st->last) {
          if (VaultEngine* e = VaultService::Get().engine()) {
            e->ReadChunk(content, want + 1, [](const TransferError&, std::shared_ptr<const Bytes>) {});
          }
        }
      });
    });
    return true;
  }

  void Cancel() override {
    std::lock_guard<std::mutex> hold(st_->lock);
    st_->cancelled = true;
  }

 private:
  // Copies from the current chunk at st.pos (lock held).
  static int Copy(State& st, void* out, int max) {
    const uint64_t chunk_start = static_cast<uint64_t>(st.chunk_index) * kChunkSize;
    const uint64_t in_chunk = st.pos - chunk_start;
    if (in_chunk >= st.chunk->size()) return 0;
    uint64_t n = std::min<uint64_t>(st.chunk->size() - in_chunk, static_cast<uint64_t>(max));
    n = std::min<uint64_t>(n, st.last - st.pos + 1);
    std::memcpy(out, st.chunk->data() + in_chunk, static_cast<size_t>(n));
    st.pos += n;
    return static_cast<int>(n);
  }

  const std::string path_, range_, origin_;
  std::shared_ptr<State> st_;
  IMPLEMENT_REFCOUNTING(VaultFileHandler);
};

class ForbiddenHandler : public CefResourceHandler {
 public:
  bool Open(CefRefPtr<CefRequest>, bool& handle_request, CefRefPtr<CefCallback>) override {
    handle_request = true;
    return true;
  }
  void GetResponseHeaders(CefRefPtr<CefResponse> response, int64_t& response_length, CefString&) override {
    response->SetStatus(403);
    response->SetStatusText("Forbidden");
    response->SetMimeType("text/plain");
    response_length = 0;
  }
  bool Read(void*, int, int& bytes_read, CefRefPtr<CefResourceReadCallback>) override {
    bytes_read = 0;
    return false;
  }
  void Cancel() override {}

 private:
  IMPLEMENT_REFCOUNTING(ForbiddenHandler);
};

// The document that asked: veyra://vault/, veyra://ui/ or a vault-file tab itself.
bool AllowedInitiator(const std::string& url) {
  return url.rfind("veyra://vault/", 0) == 0 || url.rfind("veyra://ui/", 0) == 0 || IsVaultFileUrl(url);
}

class VaultFileFactory : public CefSchemeHandlerFactory {
 public:
  CefRefPtr<CefResourceHandler> Create(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                                       const CefString& scheme_name, CefRefPtr<CefRequest> request) override {
    const cef_resource_type_t type = request->GetResourceType();
    const bool document = type == RT_MAIN_FRAME;
    if (!document) {
      // Subresources (images, media, the PDF viewer's fetches) only for Veyra's own pages.
      const std::string doc = frame ? frame->GetURL().ToString() : std::string();
      if (!AllowedInitiator(doc)) return new ForbiddenHandler();
    }
    CefURLParts parts;
    if (!CefParseURL(request->GetURL(), parts)) return new ForbiddenHandler();
    std::string path = CefString(&parts.path).ToString();
    std::string origin = request->GetHeaderByName("Origin").ToString();
    return new VaultFileHandler(path, request->GetHeaderByName("Range").ToString(), origin);
  }

 private:
  IMPLEMENT_REFCOUNTING(VaultFileFactory);
};

}  // namespace

void RegisterVaultFileScheme(CefRefPtr<CefRequestContext> context) {
  CEF_REQUIRE_UI_THREAD();
  if (!context) context = CefRequestContext::GetGlobalContext();
  if (!context) return;
  static std::set<std::string>* done = new std::set<std::string>();
  const std::string key = context->GetCachePath().ToString();
  if (!done->insert(key).second) return;
  context->RegisterSchemeHandlerFactory("veyra", kVaultFileHost, new VaultFileFactory());
}

}  // namespace veyra::vault
