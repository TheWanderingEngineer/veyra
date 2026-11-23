#include "app/core/tab_audio_renderer.h"

#include <map>
#include <string>
#include <vector>

#include "app/core/tabs/tab_audio.h"
#include "include/cef_process_message.h"

namespace veyra {
namespace {

// Media events that can change "audible" (they do not bubble: caught in the
// capture phase on the document, and on each audible element itself, so a
// playing element that leaves the document is still heard pausing).
constexpr const char* kMediaEvents[] = {"play",  "playing", "waiting",     "pause",
                                        "ended", "emptied", "volumechange"};
// More audible elements than this in one document are not tracked.
constexpr size_t kMaxAudibleElements = 64;

// One frame document's watch: native listeners (CefV8Handler functions, not
// page script) that read the media state through the browser's original
// getters (tabs::AudioWatchOriginalsScript), so a page cannot see, call or
// fake them. Audible elements are kept until they stop. Renderer main
// thread only.
class FrameAudioWatch : public CefV8Handler {
 public:
  FrameAudioWatch(CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context)
      : frame_(frame), context_(context) {}

  bool Install() {
    CefRefPtr<CefV8Value> list;
    CefRefPtr<CefV8Exception> exception;
    if (!context_->Eval(tabs::AudioWatchOriginalsScript(), CefString(), 0, list, exception) ||
        !list || !list->IsArray() || list->GetArrayLength() != tabs::kAudioOriginalCount) {
      return false;
    }
    for (int i = 0; i < tabs::kAudioOriginalCount; ++i) {
      CefRefPtr<CefV8Value> v = list->GetValue(i);
      if (!v || !v->IsObject()) return false;
      originals_.push_back(v);
    }
    media_ = CefV8Value::CreateFunction("media", this);
    CefRefPtr<CefV8Value> window = context_->GetGlobal();
    CefRefPtr<CefV8Value> document = window ? window->GetValue("document") : nullptr;
    if (!media_ || !document || !document->IsObject()) return false;
    for (const char* type : kMediaEvents) Listen(document, type, media_, /*capture=*/true);
    // Back/forward cache: silent while hidden, checked again when shown.
    Listen(window, "pagehide", CefV8Value::CreateFunction("pagehide", this), false);
    Listen(window, "pageshow", CefV8Value::CreateFunction("pageshow", this), false);
    return true;
  }

  bool IsFor(CefRefPtr<CefV8Context> context) const {
    return context_ && context_->IsSame(context);
  }

  // The document goes away (named Detach: Release is the reference count):
  // a last "silent" if it played (best effort; the browser also forgets a
  // frame's report when the frame detaches), then the references are
  // dropped (media_ keeps this object: this breaks the cycle).
  void Detach() {
    if (sent_ && frame_ && frame_->IsValid()) Send(false);
    audible_.clear();
    originals_.clear();
    media_ = nullptr;
    context_ = nullptr;
    frame_ = nullptr;
  }

  bool Execute(const CefString& name, CefRefPtr<CefV8Value> object,
               const CefV8ValueList& arguments, CefRefPtr<CefV8Value>& retval,
               CefString& exception) override {
    if (!context_) return true;  // Detached.
    const std::string n = name.ToString();
    if (n == "media") {
      if (!arguments.empty()) OnMediaEvent(arguments[0]);
    } else if (n == "pagehide") {
      hidden_ = true;
      Report();
    } else if (n == "pageshow") {
      hidden_ = false;
      for (size_t i = audible_.size(); i-- > 0;) {
        if (!IsAudible(audible_[i])) audible_.erase(audible_.begin() + i);
      }
      Report();
    }
    return true;
  }

 private:
  CefRefPtr<CefV8Value> Call(int original, CefRefPtr<CefV8Value> self,
                             const CefV8ValueList& args = {}) {
    return originals_[original]->ExecuteFunctionWithContext(context_, self, args);
  }

  void Listen(CefRefPtr<CefV8Value> target, const char* type, CefRefPtr<CefV8Value> fn,
              bool capture) {
    if (!target || !fn) return;
    Call(tabs::kAddEventListener, target,
         {CefV8Value::CreateString(type), fn, CefV8Value::CreateBool(capture)});
  }

  bool IsFalse(int getter, CefRefPtr<CefV8Value> el) {
    CefRefPtr<CefV8Value> v = Call(getter, el);
    return v && v->IsBool() && !v->GetBoolValue();
  }

  bool IsAudible(CefRefPtr<CefV8Value> el) {
    // Only real media elements (a page can dispatch "play" on anything).
    CefRefPtr<CefV8Value> is_media =
        Call(tabs::kIsPrototypeOf, originals_[tabs::kMediaPrototype], {el});
    if (!is_media || !is_media->IsBool() || !is_media->GetBoolValue()) return false;
    if (!IsFalse(tabs::kPaused, el) || !IsFalse(tabs::kEnded, el) || !IsFalse(tabs::kMuted, el)) {
      return false;
    }
    // Started, not stalled (HAVE_FUTURE_DATA): a play() still waiting for
    // data (or for a hidden page to be shown) makes no sound yet.
    CefRefPtr<CefV8Value> ready = Call(tabs::kReadyState, el);
    if (!ready || !(ready->IsInt() || ready->IsUInt()) || ready->GetIntValue() < 3) return false;
    CefRefPtr<CefV8Value> volume = Call(tabs::kVolume, el);
    if (!volume) return false;
    if (volume->IsInt()) return volume->GetIntValue() > 0;
    if (volume->IsUInt()) return volume->GetUIntValue() > 0;
    return volume->IsDouble() && volume->GetDoubleValue() > 0;
  }

  void OnMediaEvent(CefRefPtr<CefV8Value> event) {
    if (!event || !event->IsObject()) return;
    CefRefPtr<CefV8Value> el = Call(tabs::kEventTarget, event);
    if (!el || !el->IsObject()) return;
    size_t at = audible_.size();
    for (size_t i = 0; i < audible_.size(); ++i) {
      if (audible_[i]->IsSame(el)) at = i;
    }
    const bool known = at < audible_.size();
    if (IsAudible(el)) {
      if (!known && audible_.size() < kMaxAudibleElements) {
        audible_.push_back(el);
        // Its own listeners (adding the same listener again is a no-op).
        for (const char* type : kMediaEvents) Listen(el, type, media_, false);
      }
    } else if (known) {
      audible_.erase(audible_.begin() + at);
    }
    Report();
  }

  void Report() {
    const bool on = !hidden_ && !audible_.empty();
    if (on != sent_) Send(on);
  }

  void Send(bool on) {
    sent_ = on;
    CefRefPtr<CefProcessMessage> message = CefProcessMessage::Create(tabs::kAudioMessage);
    message->GetArgumentList()->SetBool(0, on);
    frame_->SendProcessMessage(PID_BROWSER, message);
  }

  CefRefPtr<CefFrame> frame_;
  CefRefPtr<CefV8Context> context_;
  std::vector<CefRefPtr<CefV8Value>> originals_;
  CefRefPtr<CefV8Value> media_;
  std::vector<CefRefPtr<CefV8Value>> audible_;
  bool hidden_ = false;
  bool sent_ = false;
  IMPLEMENT_REFCOUNTING(FrameAudioWatch);
};

// The watches of this renderer process, by frame identifier.
std::map<std::string, CefRefPtr<FrameAudioWatch>>& Watches() {
  static std::map<std::string, CefRefPtr<FrameAudioWatch>> watches;
  return watches;
}

}  // namespace

void InstallTabAudioWatch(CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context) {
  if (!frame || !context || !tabs::WatchesAudio(frame->GetURL().ToString())) return;
  // CEF also reports isolated worlds (DevTools page checks, Chromium's own
  // scripts): only the page's main world gets the watch.
  CefRefPtr<CefV8Context> main_world = frame->GetV8Context();
  if (!main_world || !main_world->IsSame(context)) return;
  const std::string id = frame->GetIdentifier().ToString();
  auto& watches = Watches();
  if (auto it = watches.find(id); it != watches.end()) {
    it->second->Detach();  // The frame's previous document.
    watches.erase(it);
  }
  CefRefPtr<FrameAudioWatch> watch = new FrameAudioWatch(frame, context);
  if (watch->Install()) {
    watches[id] = watch;
  } else {
    watch->Detach();
  }
}

void ReleaseTabAudioWatch(CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context) {
  if (!frame) return;
  auto& watches = Watches();
  auto it = watches.find(frame->GetIdentifier().ToString());
  if (it == watches.end() || !it->second->IsFor(context)) return;
  it->second->Detach();
  watches.erase(it);
}

CefRefPtr<CefLoadHandler> CreateTabAudioLoadHandler() {
  class Handler : public CefLoadHandler {
   public:
    void OnLoadStart(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                     TransitionType transition_type) override {
      // Returns the existing context, or creates it (OnContextCreated).
      if (frame && tabs::WatchesAudio(frame->GetURL().ToString())) frame->GetV8Context();
    }

   private:
    IMPLEMENT_REFCOUNTING(Handler);
  };
  return new Handler();
}

}  // namespace veyra
