#include "app/features/ambient/youtube_host.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <utility>

#include "app/core/veyra_app.h"
#include "app/features/ambient/core/youtube_url.h"
#include "app/features/ambient/youtube_host_window.h"
#include "app/features/taskmanager/process_report.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_parser.h"
#include "include/cef_request_context_handler.h"
#include "include/cef_resource_handler.h"
#include "include/cef_task.h"
#include "include/cef_urlrequest.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {

namespace {

constexpr char kPagePath[] = "/ambient/player";
constexpr char kEventPath[] = "/ambient/e?";
// The same switch the privacy feature's autoplay rules write per profile
// (app/features/privacy/core/privacy_policy.h): here for this context only.
constexpr char kAutoplayAllowedPref[] = "media.autoplay_allowed";
constexpr size_t kMaxEventBytes = 4096;
constexpr size_t kMaxThumbnailBytes = 30 * 1024;
constexpr int kThumbnailTimeoutMs = 8000;
// How long the page gets to drop its players before the browser is closed
// anyway, and the pause after it said so (the frames' detach messages).
constexpr int kByeTimeoutMs = 1500;
constexpr int kByeSettleMs = 40;

std::string PageUrl() { return std::string(YoutubeHost::kOrigin) + kPagePath; }

bool StartsWith(const std::string& s, const std::string& prefix) {
  return s.compare(0, prefix.size(), prefix) == 0;
}

// The page: one <iframe> per player and the IFrame Player API's wire
// protocol (the JSON messages YouTube's own iframe_api script exchanges with
// the embedded player), so no third-party script runs in this page.
// Commands arrive through window.veyra (ExecuteJavaScript); what the players
// report leaves through fetch("/ambient/e?<json>").
constexpr char kPage[] = R"HTML(<!doctype html>
<meta charset="utf-8">
<title>Veyra ambient sounds</title>
<body>
<script>
(() => {
'use strict';
const O = 'https://www.youtube-nocookie.com';
const players = new Map();
let verbose = false;
let quiet = null;
const report = (o) => {
  fetch('/ambient/e?' + encodeURIComponent(JSON.stringify(o)), {cache: 'no-store'}).catch(() => {});
};
const post = (p, m) => {
  m.id = p.id;
  m.channel = 'widget';
  try { p.frame.contentWindow.postMessage(JSON.stringify(m), O); } catch (e) {}
};
const command = (p, func, args) => post(p, {event: 'command', func, args: args || []});

function unload(slot) {
  const p = players.get(slot);
  if (!p) return;
  clearInterval(p.hello);
  clearTimeout(p.volTimer);
  p.frame.remove();
  players.delete(slot);
}

function load(slot, src) {
  unload(slot);
  if (typeof src !== 'string' || !src.startsWith(O + '/embed/')) return;
  const frame = document.createElement('iframe');
  frame.allow = 'autoplay; encrypted-media';
  // Small: YouTube picks the video quality by the player's size, and only
  // the sound matters here (its guidelines ask for at least 200 x 200).
  frame.width = 320;
  frame.height = 200;
  const p = {slot, frame, id: 'veyra-' + slot, ready: false, hello: 0, state: -2, title: '',
             duration: 0, rate: 1, time: 0, timeAt: 0, fault: '', vol: -1, muted: null, volTimer: 0};
  frame.addEventListener('load', () => {
    // The API's handshake: "listening" until the player answers.
    const hello = () => {
      if (p.ready || players.get(slot) !== p) clearInterval(p.hello);
      else post(p, {event: 'listening'});
    };
    p.hello = setInterval(hello, 250);
    hello();
  });
  frame.src = src;
  players.set(slot, p);
  document.body.appendChild(frame);
}

function ready(p) {
  if (p.ready) return;
  p.ready = true;
  clearInterval(p.hello);
  command(p, 'addEventListener', ['onStateChange']);
  command(p, 'addEventListener', ['onError']);
  command(p, 'unMute');
  report({s: p.slot, t: 'ready'});
}

function state(p, v) {
  if (typeof v !== 'number' || v === p.state) return;
  p.state = v;
  p.timeAt = 0;  // The next position is reported at once.
  report({s: p.slot, t: 'state', v});
}

function time(p, c) {
  const now = performance.now();
  // Only when the position is not where the last report predicts (a seek,
  // buffering), and every 5 s: the browser side extrapolates in between.
  const expected = p.time + (p.state === 1 ? (now - p.timeAt) / 1000 * p.rate : 0);
  if (p.timeAt && Math.abs(c - expected) < 0.5 && now - p.timeAt < 5000) return;
  p.time = c;
  p.timeAt = now;
  report({s: p.slot, t: 'time', c, d: p.duration});
}

function info(p, i) {
  const d = i.videoData;
  let changed = false;
  if (d && typeof d === 'object') {
    if (typeof d.title === 'string' && d.title && d.title !== p.title) {
      p.title = d.title.slice(0, 300);
      changed = true;
    }
    // A video the player cannot play here says why (e.g. embedding disabled)
    // before any play command.
    const fault = d.isPlayable === false ? String(d.errorCode || 'unplayable').slice(0, 80) : '';
    if (fault !== p.fault) {
      p.fault = fault;
      if (fault) report({s: p.slot, t: 'fault', v: fault});
    }
  }
  if (typeof i.duration === 'number' && i.duration > 0 && Math.abs(i.duration - p.duration) > 0.5) {
    p.duration = i.duration;
    changed = true;
  }
  if (changed) report({s: p.slot, t: 'info', title: p.title, d: p.duration});
  if (typeof i.playbackRate === 'number' && i.playbackRate > 0) p.rate = i.playbackRate;
  // What the player itself says its volume is: the browser side compares it
  // with what it sent, and a player that lost its volume gets it again.
  // Reported once it settles (a fade changes it 25 times a second).
  const vol = typeof i.volume === 'number' ? i.volume : p.vol;
  const muted = typeof i.muted === 'boolean' ? i.muted : p.muted;
  if (vol !== p.vol || muted !== p.muted) {
    p.vol = vol;
    p.muted = muted;
    clearTimeout(p.volTimer);
    p.volTimer = setTimeout(() => {
      if (players.get(p.slot) === p) report({s: p.slot, t: 'vol', v: p.vol, m: p.muted === true});
    }, 250);
  }
  if (typeof i.playerState === 'number') state(p, i.playerState);
  if (typeof i.currentTime === 'number') time(p, i.currentTime);
}

addEventListener('message', (e) => {
  if (e.origin !== O || typeof e.data !== 'string') return;
  let p = null;
  for (const x of players.values()) if (x.frame.contentWindow === e.source) p = x;
  if (!p) return;
  let m;
  try { m = JSON.parse(e.data); } catch (_) { return; }
  if (!m || typeof m !== 'object') return;
  if (verbose) report({s: p.slot, t: 'raw', d: e.data.slice(0, 700)});
  const i = m.info && typeof m.info === 'object' ? m.info : null;
  switch (m.event) {
    case 'readyToListen':
      // The player is up: answer at once instead of at the next "hello".
      if (!p.ready) post(p, {event: 'listening'});
      break;
    case 'initialDelivery':
      if (i) info(p, i);
      ready(p);
      break;
    case 'infoDelivery':
      if (i) info(p, i);
      break;
    case 'onReady':
      ready(p);
      break;
    case 'onStateChange':
      state(p, m.info);
      break;
    case 'onError':
      report({s: p.slot, t: 'error', v: Number(m.info) || 0});
      break;
  }
});

window.veyra = {
  load,
  unload,
  cmd(slot, func, args) {
    const p = players.get(slot);
    if (p) command(p, func, args);
  },
  // Before the browser closes: without players no frame of this page has an
  // unload handler, so closing waits for no renderer.
  bye() {
    for (const slot of [...players.keys()]) unload(slot);
    this.busy(false);
    report({t: 'bye'});
  },
  // While players are in use this page holds a silent audio stream: Chromium
  // then does not put its process (the one relaying every command and event)
  // into background priority, where it barely runs on a busy machine.
  busy(on) {
    if (on && !quiet) {
      try {
        quiet = new AudioContext();
        const gain = quiet.createGain();
        gain.gain.value = 0;
        const source = quiet.createOscillator();
        source.connect(gain).connect(quiet.destination);
        source.start();
      } catch (e) {
        quiet = null;
      }
    } else if (!on && quiet) {
      quiet.close().catch(() => {});
      quiet = null;
    }
  },
  verbose() {
    verbose = true;
    const vis = () => report({t: 'vis', v: document.visibilityState});
    // (Not installed otherwise: a visibilitychange listener counts as an
    // unload handler.)
    addEventListener('visibilitychange', vis);
    vis();
  },
};
report({t: 'boot'});
})();
</script>
)HTML";

// Only the players may be framed, only this page's own script runs, and the
// page talks to nothing but its own origin (the event channel).
constexpr char kPageCsp[] =
    "default-src 'none'; script-src 'unsafe-inline'; connect-src 'self'; "
    "frame-src https://www.youtube-nocookie.com; base-uri 'none'; form-action 'none'";

// A fixed response from memory.
class MemoryResource : public CefResourceHandler {
 public:
  MemoryResource(int status, std::string mime, std::string body, bool page)
      : status_(status), mime_(std::move(mime)), body_(std::move(body)), page_(page) {}

  bool Open(CefRefPtr<CefRequest> request, bool& handle_request,
            CefRefPtr<CefCallback> callback) override {
    handle_request = true;
    return true;
  }
  void GetResponseHeaders(CefRefPtr<CefResponse> response, int64_t& response_length,
                          CefString& redirect_url) override {
    response->SetStatus(status_);
    response->SetStatusText(status_ == 200 ? "OK" : status_ == 204 ? "No Content" : "Not Found");
    response->SetMimeType(mime_);
    CefResponse::HeaderMap headers;
    headers.emplace("Cache-Control", "no-store");
    if (page_) {
      headers.emplace("Content-Security-Policy", kPageCsp);
      // YouTube gets this page's origin as referrer, never more.
      headers.emplace("Referrer-Policy", "strict-origin-when-cross-origin");
      headers.emplace("X-Content-Type-Options", "nosniff");
    }
    response->SetHeaderMap(headers);
    response_length = static_cast<int64_t>(body_.size());
  }
  bool Read(void* data_out, int bytes_to_read, int& bytes_read,
            CefRefPtr<CefResourceReadCallback> callback) override {
    bytes_read = 0;
    if (offset_ >= body_.size()) return false;
    const size_t n = std::min(static_cast<size_t>(bytes_to_read), body_.size() - offset_);
    std::memcpy(data_out, body_.data() + offset_, n);
    offset_ += n;
    bytes_read = static_cast<int>(n);
    return true;
  }
  void Cancel() override {}

 private:
  const int status_;
  const std::string mime_;
  const std::string body_;
  const bool page_;
  size_t offset_ = 0;
  IMPLEMENT_REFCOUNTING(MemoryResource);
};

// "%7B%22a%22..." -> bytes (every %XX, nothing else).
std::string PercentDecode(const std::string& in) {
  auto hex = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  };
  std::string out;
  out.reserve(in.size());
  for (size_t i = 0; i < in.size(); ++i) {
    if (in[i] == '%' && i + 2 < in.size() && hex(in[i + 1]) >= 0 && hex(in[i + 2]) >= 0) {
      out += static_cast<char>(hex(in[i + 1]) * 16 + hex(in[i + 2]));
      i += 2;
    } else {
      out += in[i];
    }
  }
  return out;
}

// Requests to the page's own origin (IO thread): the page itself and what it
// reports. Nothing of this origin ever reaches the network.
class PageHandler : public CefResourceRequestHandler {
 public:
  explicit PageHandler(YoutubeHost* host) : host_(host) {}

  // UI thread: the host is going away.
  void Detach() {
    std::lock_guard<std::mutex> lock(mutex_);
    host_ = nullptr;
  }

  CefRefPtr<CefResourceHandler> GetResourceHandler(CefRefPtr<CefBrowser> browser,
                                                   CefRefPtr<CefFrame> frame,
                                                   CefRefPtr<CefRequest> request) override {
    const std::string url = request->GetURL().ToString();
    if (url == PageUrl()) return new MemoryResource(200, "text/html", kPage, /*page=*/true);
    const std::string events = std::string(YoutubeHost::kOrigin) + kEventPath;
    // Only the page itself reports: a player frame asking for this URL is
    // answered like any unknown path.
    if (StartsWith(url, events) && frame && frame->IsMain() && url.size() <= kMaxEventBytes * 3) {
      CefRefPtr<YoutubeHost> host;
      {
        std::lock_guard<std::mutex> lock(mutex_);
        host = host_;
      }
      std::string json = PercentDecode(url.substr(events.size()));
      if (host && json.size() <= kMaxEventBytes) {
        CefPostTask(TID_UI, base::BindOnce(&YoutubeHost::OnPageMessage, host, std::move(json)));
      }
      return new MemoryResource(204, "text/plain", std::string(), false);
    }
    return new MemoryResource(404, "text/plain", std::string(), false);
  }
  void OnProtocolExecution(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                           CefRefPtr<CefRequest> request, bool& allow_os_execution) override {
    allow_os_execution = false;
  }

 private:
  std::mutex mutex_;
  CefRefPtr<YoutubeHost> host_;
  IMPLEMENT_REFCOUNTING(PageHandler);
};

// The features' handlers for the players' requests, except that nothing in
// this browser ever starts another app.
class GuardedHandler : public CefResourceRequestHandler {
 public:
  GuardedHandler(CefRefPtr<CefResourceRequestHandler> inner, bool verbose)
      : inner_(std::move(inner)), verbose_(verbose) {}

  CefRefPtr<CefCookieAccessFilter> GetCookieAccessFilter(CefRefPtr<CefBrowser> browser,
                                                         CefRefPtr<CefFrame> frame,
                                                         CefRefPtr<CefRequest> request) override {
    return inner_->GetCookieAccessFilter(browser, frame, request);
  }
  ReturnValue OnBeforeResourceLoad(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                                   CefRefPtr<CefRequest> request,
                                   CefRefPtr<CefCallback> callback) override {
    const ReturnValue rv = inner_->OnBeforeResourceLoad(browser, frame, request, callback);
    // Tests: which requests start and end (a player that does not load).
    if (verbose_) {
      LOG(WARNING) << "AMBYT net > " << request->GetIdentifier() << " rv=" << rv << " "
                   << request->GetURL().ToString().substr(0, 90);
    }
    return rv;
  }
  CefRefPtr<CefResourceHandler> GetResourceHandler(CefRefPtr<CefBrowser> browser,
                                                   CefRefPtr<CefFrame> frame,
                                                   CefRefPtr<CefRequest> request) override {
    return inner_->GetResourceHandler(browser, frame, request);
  }
  void OnResourceRedirect(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                          CefRefPtr<CefRequest> request, CefRefPtr<CefResponse> response,
                          CefString& new_url) override {
    inner_->OnResourceRedirect(browser, frame, request, response, new_url);
  }
  bool OnResourceResponse(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                          CefRefPtr<CefRequest> request, CefRefPtr<CefResponse> response) override {
    return inner_->OnResourceResponse(browser, frame, request, response);
  }
  CefRefPtr<CefResponseFilter> GetResourceResponseFilter(CefRefPtr<CefBrowser> browser,
                                                         CefRefPtr<CefFrame> frame,
                                                         CefRefPtr<CefRequest> request,
                                                         CefRefPtr<CefResponse> response) override {
    return inner_->GetResourceResponseFilter(browser, frame, request, response);
  }
  void OnResourceLoadComplete(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                              CefRefPtr<CefRequest> request, CefRefPtr<CefResponse> response,
                              URLRequestStatus status, int64_t received_content_length) override {
    if (verbose_) {
      LOG(WARNING) << "AMBYT net < " << request->GetIdentifier() << " status=" << status << " http="
                   << (response ? response->GetStatus() : 0) << " bytes=" << received_content_length;
    }
    inner_->OnResourceLoadComplete(browser, frame, request, response, status,
                                   received_content_length);
  }
  void OnProtocolExecution(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                           CefRefPtr<CefRequest> request, bool& allow_os_execution) override {
    allow_os_execution = false;
  }

 private:
  const CefRefPtr<CefResourceRequestHandler> inner_;
  const bool verbose_;
  IMPLEMENT_REFCOUNTING(GuardedHandler);
};

class ContextHandler : public CefRequestContextHandler {
 public:
  explicit ContextHandler(CefRefPtr<YoutubeHost> host) : host_(std::move(host)) {}
  void OnRequestContextInitialized(CefRefPtr<CefRequestContext> context) override {
    // Once: afterwards this object must not keep the host alive.
    if (CefRefPtr<YoutubeHost> host = std::move(host_)) host->OnContextReady();
  }

 private:
  CefRefPtr<YoutubeHost> host_;
  IMPLEMENT_REFCOUNTING(ContextHandler);
};

// One thumbnail download.
class ThumbnailFetch : public CefURLRequestClient {
 public:
  using Done = std::function<void(std::string)>;
  explicit ThumbnailFetch(Done done) : done_(std::move(done)) {}

  void Start(const std::string& url, CefRefPtr<CefRequestContext> context) {
    CefRefPtr<CefRequest> request = CefRequest::Create();
    request->SetURL(url);
    request->SetMethod("GET");
    // No cookies or stored credentials, no cache, no redirects elsewhere.
    request->SetFlags(UR_FLAG_DISABLE_CACHE | UR_FLAG_NO_RETRY_ON_5XX | UR_FLAG_STOP_ON_REDIRECT);
    request_ = CefURLRequest::Create(request, this, context);
    if (!request_) return Finish(std::string());
    CefPostDelayedTask(TID_UI, base::BindOnce(&ThumbnailFetch::Timeout, CefRefPtr<ThumbnailFetch>(this)),
                       kThumbnailTimeoutMs);
  }

  void OnRequestComplete(CefRefPtr<CefURLRequest> request) override {
    CefRefPtr<CefResponse> response = request->GetResponse();
    const bool ok = !too_large_ && request->GetRequestStatus() == UR_SUCCESS && response &&
                    response->GetStatus() == 200 &&
                    response->GetMimeType().ToString() == "image/jpeg" && !body_.empty();
    Finish(ok ? "data:image/jpeg;base64," + CefBase64Encode(body_.data(), body_.size()).ToString()
              : std::string());
  }
  void OnUploadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {}
  void OnDownloadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {}
  void OnDownloadData(CefRefPtr<CefURLRequest> request, const void* data, size_t size) override {
    if (too_large_) return;
    if (body_.size() + size > kMaxThumbnailBytes) {
      too_large_ = true;
      request->Cancel();
      return;
    }
    body_.append(static_cast<const char*>(data), size);
  }
  bool GetAuthCredentials(bool, const CefString&, int, const CefString&, const CefString&,
                          CefRefPtr<CefAuthCallback>) override {
    return false;
  }

 private:
  void Timeout() {
    if (!done_) return;
    if (request_) request_->Cancel();
    Finish(std::string());
  }
  void Finish(std::string data_url) {
    request_ = nullptr;
    Done done = std::move(done_);
    done_ = nullptr;
    if (done) done(std::move(data_url));
  }

  Done done_;
  CefRefPtr<CefURLRequest> request_;
  std::string body_;
  bool too_large_ = false;
  IMPLEMENT_REFCOUNTING(ThumbnailFetch);
};

std::string Number(double v) {
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%.3f", v);
  return buf;
}

std::string JsString(const std::string& s) {
  CefRefPtr<CefValue> v = CefValue::Create();
  v->SetString(s);
  return CefWriteJSON(v, JSON_WRITER_DEFAULT).ToString();
}

double NumberAt(CefRefPtr<CefDictionaryValue> d, const char* key) {
  switch (d->GetType(key)) {
    case VTYPE_INT:
      return d->GetInt(key);
    case VTYPE_DOUBLE:
      return d->GetDouble(key);
    default:
      return 0;
  }
}

}  // namespace

// static
CefRefPtr<YoutubeHost> YoutubeHost::Create(Delegate* delegate,
                                           CefRefPtr<CefResourceRequestHandler> shared,
                                           bool verbose) {
  CEF_REQUIRE_UI_THREAD();
  CefRefPtr<YoutubeHost> host = new YoutubeHost(delegate, std::move(shared), verbose);
  // Empty cache_path: an in-memory (off-the-record) profile of its own.
  CefRequestContextSettings settings;
  settings.persist_session_cookies = false;
  host->context_ = CefRequestContext::CreateContext(settings, new ContextHandler(host));
  if (!host->context_) {
    LOG(ERROR) << "ambient: cannot create the YouTube player's request context";
    host->detach_own_();  // Nothing else will: no browser, no OnBeforeClose.
    return nullptr;
  }
  return host;
}

YoutubeHost::YoutubeHost(Delegate* delegate, CefRefPtr<CefResourceRequestHandler> shared,
                         bool verbose)
    : delegate_(delegate), shared_(std::move(shared)), verbose_(verbose) {
  CefRefPtr<PageHandler> page = new PageHandler(this);
  own_ = page;
  detach_own_ = [page] { page->Detach(); };
  if (shared_) guarded_ = new GuardedHandler(shared_, verbose_);
}

YoutubeHost::~YoutubeHost() = default;

void YoutubeHost::OnContextReady() {
  CEF_REQUIRE_UI_THREAD();
  if (closing_ || !context_) {
    context_ = nullptr;
    if (detach_own_) detach_own_();
    return;
  }
  // Players start without a click (there is nobody to click). This context
  // holds nothing but this browser, so no web page gains autoplay from it.
  CefRefPtr<CefValue> allow = CefValue::Create();
  allow->SetBool(true);
  CefString error;
  if (!context_->CanSetPreference(kAutoplayAllowedPref) ||
      !context_->SetPreference(kAutoplayAllowedPref, allow, error)) {
    LOG(ERROR) << "ambient: cannot allow autoplay for the YouTube player: " << error.ToString();
  }
  CreateBrowser();
}

void YoutubeHost::CreateBrowser() {
  window_ = ambient_host::CreateHostWindow();
  if (!window_) {
    LOG(ERROR) << "ambient: no host window for the YouTube player";
    return Lost();
  }
  CefWindowInfo info;
  ambient_host::ConfigureBrowserWindow(info, window_);
  info.runtime_style = CEF_RUNTIME_STYLE_ALLOY;  // No browser UI of its own.
  creating_ = true;
  counted_ = true;
  BackgroundBrowserOpened();
  if (!CefBrowserHost::CreateBrowser(info, this, PageUrl(), CefBrowserSettings(), nullptr, context_)) {
    LOG(ERROR) << "ambient: cannot create the YouTube player's browser";
    creating_ = false;
    counted_ = false;
    BackgroundBrowserClosed();
    return Lost();
  }
}

void YoutubeHost::OnAfterCreated(CefRefPtr<CefBrowser> browser) {
  CEF_REQUIRE_UI_THREAD();
  browser_ = browser;
  creating_ = false;
  process_report::RegisterUiBrowser(browser, "Ambient sound player");  // MEM-007
  browser->GetHost()->SetAudioMuted(muted_);
  if (verbose_) LOG(WARNING) << "AMBYT browser created";
  if (closing_) {
    FinishClose();
    return;
  }
  ApplyAwake();
}

bool YoutubeHost::DoClose(CefRefPtr<CefBrowser> browser) {
  if (verbose_) LOG(WARNING) << "AMBYT DoClose";
  // The browser is a child of the host window: destroying that window
  // destroys it (CEF then calls OnBeforeClose).
  CefPostTask(TID_UI, base::BindOnce(&ambient_host::DestroyHostWindow, window_));
  return true;
}

bool YoutubeHost::OnProcessMessageReceived(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                                           CefProcessId source_process, CefRefPtr<CefProcessMessage> message) {
  return source_process == PID_RENDERER && process_report::HandleReply(browser, frame, message);
}

void YoutubeHost::OnBeforeClose(CefRefPtr<CefBrowser> browser) {
  CEF_REQUIRE_UI_THREAD();
  process_report::UnregisterUiBrowser(browser);
  if (verbose_) LOG(WARNING) << "AMBYT OnBeforeClose";
  const bool unexpected = !closing_;
  browser_ = nullptr;
  page_ready_ = false;
  ambient_host::DestroyHostWindow(window_);
  window_ = {};
  // Releasing the context lets CEF discard the in-memory profile: cookies,
  // cache and storage of the players are gone.
  context_ = nullptr;
  if (detach_own_) detach_own_();
  if (counted_) {
    counted_ = false;
    BackgroundBrowserClosed();
  }
  if (unexpected) Lost();
}

void YoutubeHost::Close() {
  CEF_REQUIRE_UI_THREAD();
  delegate_ = nullptr;
  if (closing_) return;
  closing_ = true;
  queued_.clear();
  if (verbose_) LOG(WARNING) << "AMBYT Close browser=" << (browser_ ? 1 : 0) << " creating=" << creating_;
  if (browser_) {
    browser_->GetHost()->SetAudioMuted(true);
    // First the page drops its players. A browser whose frames have unload
    // handlers (the players do) is closed by asking its renderers first, and
    // Chromium waits for their answer without a time limit while a DevTools
    // session is attached (ApplyAwake attaches one): a busy or starved
    // renderer would keep the browser, and with it the app's exit, waiting.
    CefRefPtr<CefFrame> frame = page_ready_ ? browser_->GetMainFrame() : nullptr;
    if (frame) {
      frame->ExecuteJavaScript("veyra.bye()", PageUrl(), 0);
      CefPostDelayedTask(TID_UI, base::BindOnce(&YoutubeHost::FinishClose, CefRefPtr<YoutubeHost>(this)),
                         kByeTimeoutMs);
    } else {
      FinishClose();
    }
  } else if (!creating_) {
    // No browser yet (or never): nothing else holds on to these.
    ambient_host::DestroyHostWindow(window_);
    window_ = {};
    context_ = nullptr;
    if (detach_own_) detach_own_();
  }
}

void YoutubeHost::FinishClose() {
  if (close_sent_ || !browser_) return;
  close_sent_ = true;
  if (verbose_) LOG(WARNING) << "AMBYT CloseBrowser";
  browser_->GetHost()->CloseBrowser(true);
}

void YoutubeHost::Lost() {
  if (Delegate* d = delegate_) d->OnYoutubeHostLost();
}

void YoutubeHost::NoteHost(const std::string& url) {
  // IO thread, tests only: which hosts the players talk to.
  const size_t start = url.find("://");
  if (start == std::string::npos) return;
  const std::string host = url.substr(start + 3, url.find_first_of("/:?", start + 3) - start - 3);
  std::lock_guard<std::mutex> lock(hosts_mutex_);
  if (hosts_.size() < 200) hosts_.insert(host);
}

std::vector<std::string> YoutubeHost::contacted_hosts() const {
  std::lock_guard<std::mutex> lock(hosts_mutex_);
  return std::vector<std::string>(hosts_.begin(), hosts_.end());
}

bool YoutubeHost::window_hidden() const { return ambient_host::IsHostWindowHidden(window_); }

void YoutubeHost::SetAwake(bool awake) {
  want_awake_ = awake;
  ApplyAwake();
}

void YoutubeHost::ApplyAwake() {
  if (!browser_ || closing_ || awake_ == want_awake_) return;
  awake_ = want_awake_;
  // DevTools' "emulate a focused page": Chromium treats the page as visible
  // although no window shows it (the protocol call runs in the browser
  // process; no DevTools front-end, nothing the page can see).
  CefRefPtr<CefDictionaryValue> params = CefDictionaryValue::Create();
  params->SetBool("enabled", awake_);
  const int id = browser_->GetHost()->ExecuteDevToolsMethod(0, "Emulation.setFocusEmulationEnabled", params);
  if (!id) LOG(ERROR) << "ambient: cannot wake the YouTube player's page";
  if (verbose_) LOG(WARNING) << "AMBYT awake=" << awake_ << " (call " << id << ")";
}

void YoutubeHost::SetBusy(bool busy) {
  if (busy == busy_) return;
  busy_ = busy;
  Run(busy ? "veyra.busy(true)" : "veyra.busy(false)");
}

void YoutubeHost::SetMuted(bool muted) {
  muted_ = muted;
  if (browser_) browser_->GetHost()->SetAudioMuted(muted);
}

void YoutubeHost::Run(const std::string& script) {
  if (closing_) return;
  if (!page_ready_ || !browser_) {
    if (queued_.size() < 64 * 1024) queued_ += script + ";";
    return;
  }
  if (CefRefPtr<CefFrame> frame = browser_->GetMainFrame()) {
    frame->ExecuteJavaScript(script, PageUrl(), 0);
  }
}

void YoutubeHost::Send(int slot, const ambient::YtCommand& command) {
  using Type = ambient::YtCommand::Type;
  if (slot <= 0) return;
  const std::string s = std::to_string(slot);
  switch (command.type) {
    case Type::kLoad: {
      const std::string url = ambient::YoutubeEmbedUrl(command.video_id, kOrigin, slot, command.value);
      if (url.empty()) return;
      Run("veyra.load(" + s + "," + JsString(url) + ")");
      return;
    }
    case Type::kUnload:
      Run("veyra.unload(" + s + ")");
      return;
    case Type::kPlay:
      Run("veyra.cmd(" + s + ",'playVideo')");
      return;
    case Type::kPause:
      Run("veyra.cmd(" + s + ",'pauseVideo')");
      return;
    case Type::kSeek:
      Run("veyra.cmd(" + s + ",'seekTo',[" + Number(std::max(0.0, command.value)) + ",true])");
      return;
    case Type::kVolume:
      Run("veyra.cmd(" + s + ",'setVolume',[" + Number(std::clamp(command.value, 0.0, 100.0)) + "])");
      return;
    case Type::kUnmute:
      Run("veyra.cmd(" + s + ",'unMute')");
      return;
    case Type::kRate:
      Run("veyra.cmd(" + s + ",'setPlaybackRate',[" + Number(std::clamp(command.value, 0.25, 2.0)) + "])");
      return;
  }
}

void YoutubeHost::OnPageMessage(const std::string& json) {
  CEF_REQUIRE_UI_THREAD();
  CefRefPtr<CefValue> value = CefParseJSON(json, JSON_PARSER_RFC);
  if (!value || value->GetType() != VTYPE_DICTIONARY) return;
  CefRefPtr<CefDictionaryValue> d = value->GetDictionary();
  const std::string type = d->GetType("t") == VTYPE_STRING ? d->GetString("t").ToString() : "";
  if (closing_) {
    // The page dropped its players (Close): now the browser.
    if (type == "bye") {
      CefPostDelayedTask(TID_UI, base::BindOnce(&YoutubeHost::FinishClose, CefRefPtr<YoutubeHost>(this)),
                         kByeSettleMs);
    }
    return;
  }
  if (!delegate_) return;
  const int slot = d->GetType("s") == VTYPE_INT ? d->GetInt("s") : 0;
  if (type == "boot") {
    if (page_ready_) return;
    page_ready_ = true;
    if (verbose_) LOG(WARNING) << "AMBYT page ready";
    if (verbose_) Run("veyra.verbose()");
    if (!queued_.empty()) {
      std::string queued;
      queued.swap(queued_);
      Run(queued);
    }
    delegate_->OnYoutubeHostReady();
    return;
  }
  if (type == "raw" || type == "vis") {
    if (verbose_) {
      LOG(WARNING) << "AMBYT page " << type << " slot=" << slot << " "
                   << (type == "raw" ? d->GetString("d").ToString() : d->GetString("v").ToString());
    }
    return;
  }
  if (slot <= 0) return;
  ambient::YtEvent event;
  if (type == "ready") {
    event.type = ambient::YtEvent::Type::kReady;
  } else if (type == "state") {
    event.type = ambient::YtEvent::Type::kState;
    event.code = static_cast<int>(NumberAt(d, "v"));
  } else if (type == "time") {
    event.type = ambient::YtEvent::Type::kTime;
    event.time = NumberAt(d, "c");
    event.duration = NumberAt(d, "d");
  } else if (type == "info") {
    event.type = ambient::YtEvent::Type::kInfo;
    if (d->GetType("title") == VTYPE_STRING) event.title = d->GetString("title").ToString();
    event.duration = NumberAt(d, "d");
  } else if (type == "vol") {
    event.type = ambient::YtEvent::Type::kVolume;
    event.time = NumberAt(d, "v");
    event.code = d->GetType("m") == VTYPE_BOOL && d->GetBool("m") ? 1 : 0;
  } else if (type == "error") {
    event.type = ambient::YtEvent::Type::kError;
    event.code = static_cast<int>(NumberAt(d, "v"));
  } else if (type == "fault") {
    // The player's own reason text for an unplayable video; the numeric
    // error follows when a play is tried. Treated as "not available here".
    event.type = ambient::YtEvent::Type::kError;
    const std::string why = d->GetType("v") == VTYPE_STRING ? d->GetString("v").ToString() : "";
    if (verbose_) LOG(WARNING) << "AMBYT page fault slot=" << slot << " " << why;
    event.code = why.find("embed") != std::string::npos ? 150 : 100;
  } else {
    return;
  }
  delegate_->OnYoutubePlayerEvent(slot, event);
}

// ---------------------------------------------------------------------------
// Requests.

bool YoutubeHost::OnBeforeBrowse(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                                 CefRefPtr<CefRequest> request, bool user_gesture,
                                 bool is_redirect) {
  const std::string url = request->GetURL().ToString();
  // The page never navigates away, and every frame in it stays on the
  // player's origin (the players themselves and what they frame from there):
  // nothing else is ever framed, whatever a player tries to load.
  if (frame->IsMain()) return url != PageUrl();
  return !(StartsWith(url, std::string(ambient::kYoutubeEmbedOrigin) + "/") || url == "about:blank" ||
           url == "about:srcdoc");
}

CefRefPtr<CefResourceRequestHandler> YoutubeHost::GetResourceRequestHandler(
    CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, CefRefPtr<CefRequest> request,
    bool is_navigation, bool is_download, const CefString& request_initiator,
    bool& disable_default_handling) {
  // IO thread: only members that never change after construction.
  const std::string url = request->GetURL().ToString();
  if (verbose_) NoteHost(url);
  if (StartsWith(url, std::string(kOrigin) + "/")) return own_;
  // The player document itself: no filter list and no referrer cap may
  // break it (see the header).
  if (is_navigation && ambient::YoutubeWidgetIdOfEmbedUrl(url) > 0) {
    if (verbose_) LOG(WARNING) << "AMBYT net player document requested";
    return nullptr;
  }
  return guarded_;
}

void YoutubeHost::OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser, TerminationStatus status,
                                            int error_code, const CefString& error_string) {
  LOG(WARNING) << "ambient: the YouTube player's page ended unexpectedly (" << error_code << ")";
  Lost();
}

void YoutubeHost::OnLoadEnd(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                            int httpStatusCode) {}

void YoutubeHost::OnLoadError(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                              ErrorCode errorCode, const CefString& errorText,
                              const CefString& failedUrl) {
  if (errorCode == ERR_ABORTED || closing_) return;
  if (frame->IsMain()) {
    LOG(ERROR) << "ambient: the YouTube player's page did not load (" << errorCode << ")";
    return Lost();
  }
  // A player that did not load (offline, DNS, blocked).
  const int slot = ambient::YoutubeWidgetIdOfEmbedUrl(failedUrl.ToString());
  if (verbose_) LOG(WARNING) << "AMBYT load error " << errorCode << " slot=" << slot;
  if (slot <= 0 || !delegate_) return;
  ambient::YtEvent event;
  event.type = ambient::YtEvent::Type::kLoadFailed;
  event.code = errorCode;
  delegate_->OnYoutubePlayerEvent(slot, event);
}

bool YoutubeHost::OnConsoleMessage(CefRefPtr<CefBrowser> browser, cef_log_severity_t level,
                                   const CefString& message, const CefString& source, int line) {
  // The players' console output never reaches the log (REL-007); tests may
  // look at it.
  if (verbose_) {
    LOG(WARNING) << "AMBYT console " << message.ToString().substr(0, 300);
  }
  return true;
}

bool YoutubeHost::OnRequestMediaAccessPermission(CefRefPtr<CefBrowser> browser,
                                                 CefRefPtr<CefFrame> frame,
                                                 const CefString& requesting_origin,
                                                 uint32_t requested_permissions,
                                                 CefRefPtr<CefMediaAccessCallback> callback) {
  callback->Cancel();
  return true;
}

bool YoutubeHost::OnShowPermissionPrompt(CefRefPtr<CefBrowser> browser, uint64_t prompt_id,
                                         const CefString& requesting_origin,
                                         uint32_t requested_permissions,
                                         CefRefPtr<CefPermissionPromptCallback> callback) {
  callback->Continue(CEF_PERMISSION_RESULT_DENY);
  return true;
}

bool YoutubeHost::OnJSDialog(CefRefPtr<CefBrowser> browser, const CefString& origin_url,
                             JSDialogType dialog_type, const CefString& message_text,
                             const CefString& default_prompt_text,
                             CefRefPtr<CefJSDialogCallback> callback, bool& suppress_message) {
  suppress_message = true;
  return false;
}

bool YoutubeHost::OnBeforeUnloadDialog(CefRefPtr<CefBrowser> browser, const CefString& message_text,
                                       bool is_reload, CefRefPtr<CefJSDialogCallback> callback) {
  callback->Continue(true, CefString());
  return true;
}

void YoutubeHost::FetchThumbnail(const std::string& video_id,
                                 std::function<void(std::string)> done) {
  CEF_REQUIRE_UI_THREAD();
  const std::string url = ambient::YoutubeThumbnailUrl(video_id);
  if (url.empty() || !context_ || closing_) return done(std::string());
  CefRefPtr<ThumbnailFetch> fetch = new ThumbnailFetch(std::move(done));
  fetch->Start(url, context_);
}

}  // namespace veyra
