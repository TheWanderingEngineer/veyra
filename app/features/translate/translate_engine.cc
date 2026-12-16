#include "app/features/translate/translate_engine.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <utility>

#include "app/core/ui_scheme.h"
#include "app/core/veyra_app.h"
#include "app/features/ambient/youtube_host_window.h"
#include "app/features/feature.h"
#include "app/features/taskmanager/process_report.h"
#include "app/features/translate/core/model_catalog.h"
#include "app/features/translate/translation_models.h"
#include "app/services/update/json.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/cef_parser.h"
#include "include/cef_resource_handler.h"
#include "include/cef_scheme.h"
#include "include/cef_stream.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include "include/wrapper/cef_stream_resource_handler.h"
#include "veyra_build_config.h"  // VEYRA_TEST_HOOKS

namespace veyra {
namespace {

constexpr char kHost[] = "translate.veyra.browser";
constexpr char kPagePath[] = "/engine.html";
constexpr size_t kMaxPostBytes = 8 * 1024 * 1024;
constexpr char kAutoplayAllowedPref[] = "media.autoplay_allowed";
// The page, its workers and the WebAssembly engine; nothing from anywhere else.
constexpr char kCsp[] =
    "default-src 'none'; script-src 'self' 'wasm-unsafe-eval'; worker-src 'self'; connect-src 'self'; "
    "base-uri 'none'; form-action 'none'; frame-ancestors 'none'";

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

std::string PageUrl() { return std::string(TranslateEngine::kOrigin) + kPagePath; }

void PostToUiDelayed(std::function<void()> task, int64_t delay_ms) {
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::function<void()> t) { t(); }, std::move(task)), delay_ms);
}

CefRefPtr<CefResourceHandler> Respond(int status, const std::string& mime, CefRefPtr<CefStreamReader> stream) {
  CefResponse::HeaderMap headers;
  headers.insert({"Content-Security-Policy", kCsp});
  headers.insert({"X-Content-Type-Options", "nosniff"});
  headers.insert({"Cache-Control", "no-store"});
  if (!stream) {
    // CreateForData refuses an empty buffer (it returns null, and a handler without a stream crashes the IO
    // thread when the response is read), so answers without content carry a short text.
    static constexpr char kOk[] = "ok";
    static constexpr char kNotFound[] = "not found";
    const char* text = status < 300 ? kOk : kNotFound;
    stream = CefStreamReader::CreateForData(const_cast<char*>(text), std::strlen(text));
  }
  return new CefStreamResourceHandler(status, status == 200 ? "OK" : "Not Found", mime, headers, stream);
}

// Serves the engine page's files and the verified model files; takes the page's POSTs. IO thread.
class EngineSchemeFactory : public CefSchemeHandlerFactory {
 public:
  explicit EngineSchemeFactory(std::string ui_root) : ui_root_(std::move(ui_root)) {}

  CefRefPtr<CefResourceHandler> Create(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, const CefString&,
                                       CefRefPtr<CefRequest> request) override {
    CefURLParts parts;
    if (!CefParseURL(request->GetURL(), parts)) return Respond(404, "text/plain", nullptr);
    const std::string path = CefString(&parts.path).ToString();
    if (request->GetMethod().ToString() == "POST") {
      if (path != "/ready" && path != "/result" && path != "/log") return Respond(404, "text/plain", nullptr);
      std::string body;
      if (CefRefPtr<CefPostData> post = request->GetPostData()) {
        CefPostData::ElementVector elements;
        post->GetElements(elements);
        for (const auto& e : elements) {
          if (e->GetType() != PDE_TYPE_BYTES) continue;
          const size_t n = e->GetBytesCount();
          if (body.size() + n > kMaxPostBytes) return Respond(404, "text/plain", nullptr);
          const size_t at = body.size();
          body.resize(at + n);
          e->GetBytes(n, body.data() + at);
        }
      }
      CefPostTask(TID_UI, base::BindOnce(
                              [](std::string p, std::string b) { TranslateEngine::Get().OnPagePost(p, b); }, path,
                              std::move(body)));
      return Respond(200, "text/plain", nullptr);
    }
    // The page and its scripts (copied as they are from ui/public/translate-engine/ into the UI bundle).
    static const char* const kFiles[][2] = {{"/engine.html", "text/html"},
                                            {"/engine.js", "text/javascript"},
                                            {"/engine-worker.js", "text/javascript"},
                                            {"/bergamot-translator.js", "text/javascript"}};
    for (const auto& [name, mime] : kFiles) {
      if (path == name && !ui_root_.empty()) {
        CefRefPtr<CefStreamReader> stream = CefStreamReader::CreateForFile(ui_root_ + "/translate-engine" + path);
        return stream ? Respond(200, mime, stream) : Respond(404, "text/plain", nullptr);
      }
    }
    static constexpr char kModels[] = "/models/";
    if (path.rfind(kModels, 0) == 0) {
      const std::string name = path.substr(std::strlen(kModels));
      const std::string file = translate::IsValidModelFileName(name) ? TranslationModels::Get().ServablePath(name) : "";
      if (!file.empty()) {
        CefRefPtr<CefStreamReader> stream = CefStreamReader::CreateForFile(file);
        const bool wasm = name.size() > 5 && name.compare(name.size() - 5, 5, ".wasm") == 0;
        if (stream) return Respond(200, wasm ? "application/wasm" : "application/octet-stream", stream);
      }
    }
    return Respond(404, "text/plain", nullptr);
  }

 private:
  const std::string ui_root_;
  IMPLEMENT_REFCOUNTING(EngineSchemeFactory);
};

class EngineContextHandler : public CefRequestContextHandler {
 public:
  void OnRequestContextInitialized(CefRefPtr<CefRequestContext> context) override {
    CefPostTask(TID_UI, base::BindOnce([] { TranslateEngine::Get().OnContextReadyFromHandler(); }));
  }

 private:
  IMPLEMENT_REFCOUNTING(EngineContextHandler);
};

std::string JsonList(const std::vector<std::string>& items) {
  std::string out = "[";
  for (size_t i = 0; i < items.size(); ++i) {
    if (i) out += ",";
    out += update::json::Quote(items[i]);
  }
  return out + "]";
}

}  // namespace

// static
TranslateEngine& TranslateEngine::Get() {
  static TranslateEngine* instance = [] {
    TranslateEngine* e = new TranslateEngine();
    e->AddRef();  // never destroyed
    return e;
  }();
  return *instance;
}

void TranslateEngine::AddUser() {
  CEF_REQUIRE_UI_THREAD();
  ++users_;
#if VEYRA_TEST_HOOKS
  CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
  verbose_ = cl && cl->HasSwitch("veyra-translate-verbose-test");
#endif
}

void TranslateEngine::RemoveUser() {
  CEF_REQUIRE_UI_THREAD();
  if (users_ > 0) --users_;
  if (users_ == 0) {
    FailAll("Veyra is closing");
    Close();
  }
}

int TranslateEngine::Translate(const std::vector<std::string>& route, std::vector<std::string> texts, bool html,
                               Priority priority, Done done) {
  CEF_REQUIRE_UI_THREAD();
  const int id = next_id_++;
  if (users_ == 0) {
    PostToUi([done = std::move(done)] { done({}, "Veyra is closing", 0); });
    return id;
  }
  Job& job = jobs_[id];
  job.route = route;
  job.texts = std::move(texts);
  job.html = html;
  job.priority = priority;
  job.done = std::move(done);
  last_work_ms_ = NowMs();
  PostToUiDelayed([id] { TranslateEngine::Get().OnTimeout(id); }, kJobTimeoutMs);
  if (page_ready_) {
    Send(id, job);
  } else {
    Start();
  }
  UpdateBusy();
  return id;
}

void TranslateEngine::Cancel(const std::vector<int>& job_ids) {
  std::vector<int> sent;
  for (int id : job_ids) {
    auto it = jobs_.find(id);
    if (it == jobs_.end()) continue;
    if (it->second.sent) sent.push_back(id);
    Finish(id, {}, "cancelled", 0);
  }
  if (!sent.empty() && page_ready_) {
    std::string ids = "[";
    for (size_t i = 0; i < sent.size(); ++i) ids += (i ? "," : "") + std::to_string(sent[i]);
    Event("translate.cancel", "{\"ids\":" + ids + "]}");
  }
}

void TranslateEngine::Start() {
  if (starting_ || browser_ || closing_ || users_ == 0) return;
  starting_ = true;
  if (context_) {
    CreateBrowser();
    return;
  }
  // An in-memory (off-the-record) context of its own: nothing of the engine reaches a profile.
  CefRequestContextSettings settings;
  settings.persist_session_cookies = false;
  context_ = CefRequestContext::CreateContext(settings, new EngineContextHandler());
  if (!context_) {
    starting_ = false;
    LOG(ERROR) << "translate: cannot create the engine's request context";
    FailAll("the translation engine could not start");
  }
}

void TranslateEngine::OnContextReadyFromHandler() {
  if (!context_ || users_ == 0) {
    starting_ = false;
    return;
  }
  context_->RegisterSchemeHandlerFactory("https", kHost, new EngineSchemeFactory(AppResourceDir() + "/ui"));
  // The silent audio stream that keeps the engine's process at normal priority starts without a click.
  CefRefPtr<CefValue> allow = CefValue::Create();
  allow->SetBool(true);
  CefString error;
  if (!context_->CanSetPreference(kAutoplayAllowedPref) || !context_->SetPreference(kAutoplayAllowedPref, allow, error)) {
    LOG(WARNING) << "translate: cannot allow the engine's silent audio: " << error.ToString();
  }
  CreateBrowser();
}

void TranslateEngine::CreateBrowser() {
  window_ = ambient_host::CreateHostWindow();
  if (!window_) {
    starting_ = false;
    LOG(ERROR) << "translate: no host window for the engine";
    FailAll("the translation engine could not start");
    return;
  }
  CefWindowInfo info;
  ambient_host::ConfigureBrowserWindow(info, window_);
  info.runtime_style = CEF_RUNTIME_STYLE_ALLOY;
  CefBrowserSettings settings;
  counted_ = true;
  BackgroundBrowserOpened();
  if (!CefBrowserHost::CreateBrowser(info, this, PageUrl(), settings, nullptr, context_)) {
    starting_ = false;
    counted_ = false;
    BackgroundBrowserClosed();
    ambient_host::DestroyHostWindow(window_);
    window_ = {};
    LOG(ERROR) << "translate: cannot create the engine's browser";
    FailAll("the translation engine could not start");
  }
}

void TranslateEngine::OnAfterCreated(CefRefPtr<CefBrowser> browser) {
  CEF_REQUIRE_UI_THREAD();
  browser_ = browser;
  starting_ = false;
  process_report::RegisterUiBrowser(browser, "Translation engine");  // MEM-007
  if (verbose_) LOG(WARNING) << "TRNENGINE browser created";
  if (users_ == 0) Close();
}

bool TranslateEngine::DoClose(CefRefPtr<CefBrowser> browser) {
  CefPostTask(TID_UI, base::BindOnce(&ambient_host::DestroyHostWindow, window_));
  return true;
}

bool TranslateEngine::OnProcessMessageReceived(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                                               CefProcessId source_process, CefRefPtr<CefProcessMessage> message) {
  return source_process == PID_RENDERER && process_report::HandleReply(browser, frame, message);
}

void TranslateEngine::OnBeforeClose(CefRefPtr<CefBrowser> browser) {
  CEF_REQUIRE_UI_THREAD();
  process_report::UnregisterUiBrowser(browser);
  if (verbose_) LOG(WARNING) << "TRNENGINE closed";
  browser_ = nullptr;
  page_ready_ = false;
  busy_ = false;
  closing_ = false;
  starting_ = false;
  ambient_host::DestroyHostWindow(window_);
  window_ = {};
  // The context goes too: the engine's memory (the in-memory profile) is released.
  context_ = nullptr;
  if (counted_) {
    counted_ = false;
    BackgroundBrowserClosed();
  }
  if (users_ == 0) {
    FailAll("Veyra is closing");
    return;
  }
  // Work that arrived while it was closing (after an idle close): start again.
  for (auto& [id, job] : jobs_) job.sent = false;
  if (!jobs_.empty()) Start();
}

void TranslateEngine::Close() {
  if (!browser_ || closing_) return;
  closing_ = true;
  page_ready_ = false;
  browser_->GetHost()->CloseBrowser(true);
}

void TranslateEngine::FailAll(const std::string& error) {
  std::vector<int> ids;
  for (const auto& [id, job] : jobs_) ids.push_back(id);
  for (int id : ids) Finish(id, {}, error, 0);
}

void TranslateEngine::Finish(int id, std::vector<std::string> texts, const std::string& error, int ms) {
  auto it = jobs_.find(id);
  if (it == jobs_.end()) return;
  Done done = std::move(it->second.done);
  jobs_.erase(it);
  last_work_ms_ = NowMs();
  UpdateBusy();
  if (jobs_.empty()) ScheduleIdleCheck();
  if (done) done(std::move(texts), error, ms);
}

void TranslateEngine::Send(int id, Job& job) {
  const translate::ModelCatalog& catalog = TranslationModels::Get().Catalog();
  std::string route = "[";
  for (size_t i = 0; i < job.route.size(); ++i) {
    const translate::ModelPair* p = translate::FindPairById(catalog, job.route[i]);
    if (!p) {
      PostToUi([id] { TranslateEngine::Get().Finish(id, {}, "unknown language pair", 0); });
      return;
    }
    std::string files = "[";
    for (size_t k = 0; k < p->files.size(); ++k) {
      files += (k ? "," : "") + std::string("{\"name\":") + update::json::Quote(p->files[k].name) +
               ",\"kind\":" + update::json::Quote(p->files[k].kind) + "}";
    }
    route += (i ? "," : "") + std::string("{\"id\":") + update::json::Quote(p->id()) +
             ",\"from\":" + update::json::Quote(p->from) + ",\"to\":" + update::json::Quote(p->to) +
             ",\"files\":" + files + "]}";
  }
  route += "]";
  job.sent = true;
  Event("translate.job", "{\"id\":" + std::to_string(id) + ",\"priority\":" + std::to_string(job.priority) +
                             ",\"html\":" + (job.html ? "true" : "false") + ",\"route\":" + route +
                             ",\"texts\":" + JsonList(job.texts) + "}");
}

void TranslateEngine::Event(const std::string& event, const std::string& data_json) {
  if (!browser_ || !page_ready_) return;
  CefRefPtr<CefFrame> frame = browser_->GetMainFrame();
  if (!frame) return;
  // JSON is valid JavaScript; the page's handler gets plain data.
  frame->ExecuteJavaScript("veyraEngine.event(" + update::json::Quote(event) + "," + data_json + ")", PageUrl(), 0);
}

void TranslateEngine::UpdateBusy() {
  const bool busy = !jobs_.empty();
  if (busy == busy_ || !page_ready_) return;
  busy_ = busy;
  Event("translate.busy", busy ? "{\"on\":true}" : "{\"on\":false}");
}

void TranslateEngine::ScheduleIdleCheck() {
  const int generation = ++idle_generation_;
  PostToUiDelayed([generation] { TranslateEngine::Get().OnIdleCheck(generation); }, kIdleCloseMs + 1000);
}

void TranslateEngine::OnIdleCheck(int generation) {
  if (generation != idle_generation_ || !jobs_.empty()) return;
  if (NowMs() - last_work_ms_ < kIdleCloseMs) return ScheduleIdleCheck();
  if (verbose_) LOG(WARNING) << "TRNENGINE idle: closing";
  Close();
}

void TranslateEngine::OnTimeout(int id) {
  if (!jobs_.count(id)) return;
  LOG(WARNING) << "translate: a translation took too long";
  Finish(id, {}, "the translation took too long", 0);
}

void TranslateEngine::OnPagePost(const std::string& path, const std::string& body) {
  CEF_REQUIRE_UI_THREAD();
  if (!browser_ || closing_) return;
  if (path == "/log") {
    if (verbose_) LOG(WARNING) << "TRNENGINE page: " << body.substr(0, 400);
    return;
  }
  if (path == "/ready") {
    if (page_ready_) return;
    page_ready_ = true;
    if (verbose_) LOG(WARNING) << "TRNENGINE page ready";
    Event("translate.setup",
          "{\"engine\":" + update::json::Quote(TranslationModels::Get().Catalog().engine.name) + "}");
    busy_ = false;
    UpdateBusy();
    for (auto& [id, job] : jobs_) {
      if (!job.sent) Send(id, job);
    }
    if (jobs_.empty()) ScheduleIdleCheck();
    return;
  }
  // /result: {id, texts: [...], error, ms}
  std::optional<update::json::Value> v = update::json::Parse(body);
  if (!v || !v->is_object()) return;
  const update::json::Value* id = v->Find("id");
  if (!id || !id->integer) return;
  auto it = jobs_.find(static_cast<int>(*id->integer));
  if (it == jobs_.end()) return;
  const update::json::Value* error = v->Find("error");
  const update::json::Value* ms = v->Find("ms");
  const int took = ms && ms->integer ? static_cast<int>(*ms->integer) : 0;
  if (error && error->is_string() && !error->string.empty()) {
    Finish(it->first, {}, error->string, took);
    return;
  }
  const update::json::Value* texts = v->Find("texts");
  std::vector<std::string> out;
  if (texts && texts->type == update::json::Value::Type::kArray) {
    for (const auto& t : texts->array) out.push_back(t.is_string() ? t.string : std::string());
  }
  if (out.size() != it->second.texts.size()) {
    Finish(it->first, {}, "the engine returned an incomplete translation", took);
    return;
  }
  if (verbose_) LOG(WARNING) << "TRNENGINE job " << it->first << " done in " << took << " ms";
  Finish(it->first, std::move(out), "", took);
}

bool TranslateEngine::OnBeforeBrowse(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                                     CefRefPtr<CefRequest> request, bool user_gesture, bool is_redirect) {
  // The engine's page only: no other document, no frames.
  return !frame->IsMain() || is_redirect || request->GetURL().ToString() != PageUrl();
}

void TranslateEngine::OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser, TerminationStatus status,
                                                int error_code, const CefString& error_string) {
  LOG(WARNING) << "translate: the engine's page ended (" << static_cast<int>(status) << ")";
  page_ready_ = false;
  busy_ = false;
  FailAll("the translation engine stopped");
  // Closed: the next translation starts it again.
  Close();
}

void TranslateEngine::OnLoadError(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, ErrorCode error_code,
                                  const CefString& error_text, const CefString& failed_url) {
  if (error_code == ERR_ABORTED || !frame->IsMain()) return;
  LOG(ERROR) << "translate: the engine's page did not load (" << error_code << ")";
  FailAll("the translation engine could not start");
  Close();
}

bool TranslateEngine::OnConsoleMessage(CefRefPtr<CefBrowser> browser, cef_log_severity_t level,
                                       const CefString& message, const CefString& source, int line) {
  if (verbose_ || level >= LOGSEVERITY_ERROR) {
    LOG(WARNING) << "translate engine: " << message.ToString().substr(0, 300);
  }
  return true;
}

}  // namespace veyra
