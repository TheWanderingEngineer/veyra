// "wheel" feature (UI-060, docs/bridge/wheel.md): the Quick Wheel's settings. The gesture, the overlay and the
// actions live in the window code (app/core/veyra_window_wheel.cc) and app/features/wheel/; this feature owns the
// prefs (core/wheel_model.h), the settings page's bridge commands and the "wheel.changed" event. The prefs sync
// with the other settings (app/features/sync/collections/core/settings_sync.cc) unless this device's wheel.sync
// switch is off.

#include <memory>
#include <string>
#include <vector>

#include "app/features/feature.h"
#include "app/features/wheel/core/wheel_model.h"
#include "app/features/wheel/wheel_overlay.h"
#include "app/services/prefs/prefs.h"
#include "include/base/cef_callback.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {
namespace {

using wheel::Context;

// The overlay page is created a little after the first window opens (it then opens instantly).
constexpr int kPrewarmDelayMs = 2500;

class WheelFeature : public Feature {
 public:
  WheelFeature() = default;
  ~WheelFeature() override { Shutdown(); }

  std::string_view name() const override { return "wheel"; }

  void Start(FeatureHost& host) override {
    host_ = &host;
    prefs::Prefs& prefs = host.Prefs();
    if (!prefs.IsRegistered(wheel::kPrefEnabled)) {
      prefs.Register(wheel::kPrefEnabled, true);
      prefs.Register(wheel::kPrefHoldMs, int64_t{wheel::kDefaultHoldMs});
      prefs.Register(wheel::kPrefActivation, std::string("release"));
      prefs.Register(wheel::kPrefLabels, true);
      prefs.Register(wheel::kPrefSize, std::string("comfortable"));
      prefs.Register(wheel::kPrefSync, true);
      prefs.Register(wheel::kPrefFingers, true);
      for (int i = 0; i < wheel::kContextCount; ++i) {
        const Context c = static_cast<Context>(i);
        prefs.Register(wheel::ActionsPrefKey(c), wheel::DefaultActionsPref(c));
      }
    }
    observer_ = prefs.AddObserver([this](const std::string& key) {
      if (key.rfind("wheel.", 0) != 0 || !host_) return;
      // One event per burst (a reset changes several keys).
      if (event_pending_) return;
      event_pending_ = true;
      CefPostTask(TID_UI, base::BindOnce(
                              [](WheelFeature* self, std::shared_ptr<bool> alive) {
                                if (!*alive || !self->host_) return;
                                self->event_pending_ = false;
                                self->host_->Broadcast("wheel.changed", self->StateDict());
                              },
                              this, alive_));
    });
    static bool prewarm_posted = false;
    if (!prewarm_posted) {
      prewarm_posted = true;
      CefPostDelayedTask(TID_UI, base::BindOnce([] { wheel::Overlay::Get().Prewarm(); }), kPrewarmDelayMs);
    }
  }

  void Shutdown() override {
    if (host_ && observer_) host_->Prefs().RemoveObserver(observer_);
    observer_ = 0;
    *alive_ = false;
    host_ = nullptr;
  }

  bool AllowCommandFromPage(std::string_view page_host, std::string_view cmd) const override {
    if (page_host != "settings") return false;
    return cmd == "wheel.get" || cmd == "wheel.set" || cmd == "wheel.setActions" || cmd == "wheel.reset";
  }

  void HandleCommand(const BridgeRequest& request, BridgeCallback callback) override {
    CEF_REQUIRE_UI_THREAD();
    if (!host_) return ReplyError(callback, 503, "unavailable");
    const std::string& cmd = request.cmd;
    const CefRefPtr<CefDictionaryValue>& args = request.args;
    prefs::Prefs& prefs = host_->Prefs();
    if (cmd == "wheel.get") return ReplyDictionary(callback, StateDict());
    if (cmd == "wheel.set") {
      // Any of: enabled, holdMs, activation, labels, size, sync, fingers. Everything is checked before anything
      // changes.
      if (args->HasKey("enabled") && args->GetType("enabled") != VTYPE_BOOL) return ReplyError(callback, 400, "bad enabled");
      if (args->HasKey("labels") && args->GetType("labels") != VTYPE_BOOL) return ReplyError(callback, 400, "bad labels");
      if (args->HasKey("sync") && args->GetType("sync") != VTYPE_BOOL) return ReplyError(callback, 400, "bad sync");
      if (args->HasKey("fingers") && args->GetType("fingers") != VTYPE_BOOL) {
        return ReplyError(callback, 400, "bad fingers");
      }
      int hold = 0;
      if (args->HasKey("holdMs")) {
        if (args->GetType("holdMs") != VTYPE_INT) return ReplyError(callback, 400, "bad holdMs");
        hold = args->GetInt("holdMs");
        if (wheel::NormalizeHoldMs(hold) != hold) return ReplyError(callback, 400, "bad holdMs");
      }
      std::string activation, size;
      if (args->HasKey("activation")) {
        activation = args->GetType("activation") == VTYPE_STRING ? args->GetString("activation").ToString() : "";
        if (!wheel::IsValidActivation(activation)) return ReplyError(callback, 400, "bad activation");
      }
      if (args->HasKey("size")) {
        size = args->GetType("size") == VTYPE_STRING ? args->GetString("size").ToString() : "";
        if (!wheel::IsValidSize(size)) return ReplyError(callback, 400, "bad size");
      }
      if (args->HasKey("enabled")) prefs.Set(wheel::kPrefEnabled, args->GetBool("enabled"));
      if (args->HasKey("labels")) prefs.Set(wheel::kPrefLabels, args->GetBool("labels"));
      if (args->HasKey("sync")) prefs.Set(wheel::kPrefSync, args->GetBool("sync"));
      if (args->HasKey("fingers")) prefs.Set(wheel::kPrefFingers, args->GetBool("fingers"));
      if (hold) prefs.Set(wheel::kPrefHoldMs, int64_t{hold});
      if (!activation.empty()) prefs.Set(wheel::kPrefActivation, activation);
      if (!size.empty()) prefs.Set(wheel::kPrefSize, size);
      return ReplyDictionary(callback, StateDict());
    }
    if (cmd == "wheel.setActions") {
      // {context, actions: [{id, on}]}: the complete list in ring order.
      Context c;
      if (args->GetType("context") != VTYPE_STRING || !wheel::ParseContext(args->GetString("context").ToString(), &c)) {
        return ReplyError(callback, 400, "bad context");
      }
      if (args->GetType("actions") != VTYPE_LIST) return ReplyError(callback, 400, "bad actions");
      CefRefPtr<CefListValue> list = args->GetList("actions");
      if (list->GetSize() > 64) return ReplyError(callback, 400, "bad actions");
      std::vector<wheel::Entry> entries;
      for (size_t i = 0; i < list->GetSize(); ++i) {
        if (list->GetType(i) != VTYPE_DICTIONARY) return ReplyError(callback, 400, "bad actions");
        CefRefPtr<CefDictionaryValue> e = list->GetDictionary(i);
        if (e->GetType("id") != VTYPE_STRING || e->GetType("on") != VTYPE_BOOL) {
          return ReplyError(callback, 400, "bad actions");
        }
        const std::string id = e->GetString("id").ToString();
        if (!wheel::ActionAllowedIn(id, c)) return ReplyError(callback, 400, "bad action " + id.substr(0, 40));
        entries.push_back({id, e->GetBool("on")});
      }
      int enabled = 0;
      for (const wheel::Entry& e : entries) enabled += e.on ? 1 : 0;
      if (enabled < wheel::kMinWedges || enabled > wheel::kMaxWedges) {
        return ReplyError(callback, 400, "between 2 and 8 actions");
      }
      prefs.Set(wheel::ActionsPrefKey(c), wheel::NormalizeActions(wheel::SerializeActions(entries), c));
      return ReplyDictionary(callback, StateDict());
    }
    if (cmd == "wheel.reset") {
      // {context}: that ring back to its defaults; {all: true}: every wheel setting but this device's sync switch.
      if (args->GetType("all") == VTYPE_BOOL && args->GetBool("all")) {
        for (const char* key : {wheel::kPrefEnabled, wheel::kPrefHoldMs, wheel::kPrefActivation, wheel::kPrefLabels,
                                wheel::kPrefSize, wheel::kPrefFingers}) {
          prefs.Reset(key);
        }
        for (int i = 0; i < wheel::kContextCount; ++i) prefs.Reset(wheel::ActionsPrefKey(static_cast<Context>(i)));
        return ReplyDictionary(callback, StateDict());
      }
      Context c;
      if (args->GetType("context") != VTYPE_STRING || !wheel::ParseContext(args->GetString("context").ToString(), &c)) {
        return ReplyError(callback, 400, "bad context");
      }
      prefs.Reset(wheel::ActionsPrefKey(c));
      return ReplyDictionary(callback, StateDict());
    }
    ReplyError(callback, 404, "unknown command");
  }

 private:
  CefRefPtr<CefDictionaryValue> StateDict() const {
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    if (!host_) return d;
    prefs::Prefs& prefs = host_->Prefs();
    d->SetBool("enabled", prefs.GetBool(wheel::kPrefEnabled));
    d->SetInt("holdMs", wheel::NormalizeHoldMs(prefs.GetInt(wheel::kPrefHoldMs)));
    const std::string activation = prefs.GetString(wheel::kPrefActivation);
    d->SetString("activation", wheel::IsValidActivation(activation) ? activation : "release");
    d->SetBool("labels", prefs.GetBool(wheel::kPrefLabels));
    const std::string size = prefs.GetString(wheel::kPrefSize);
    d->SetString("size", wheel::IsValidSize(size) ? size : "comfortable");
    d->SetBool("sync", prefs.GetBool(wheel::kPrefSync));
    d->SetBool("fingers", prefs.GetBool(wheel::kPrefFingers));
    CefRefPtr<CefListValue> holds = CefListValue::Create();
    for (int ms : wheel::kHoldChoicesMs) holds->SetInt(holds->GetSize(), ms);
    d->SetList("holdChoices", holds);
    CefRefPtr<CefDictionaryValue> contexts = CefDictionaryValue::Create();
    for (int i = 0; i < wheel::kContextCount; ++i) {
      const Context c = static_cast<Context>(i);
      CefRefPtr<CefListValue> list = CefListValue::Create();
      for (const wheel::Entry& e : wheel::ParseActions(prefs.GetString(wheel::ActionsPrefKey(c)), c)) {
        const wheel::ActionInfo* info = wheel::FindAction(e.id);
        if (!info) continue;
        CefRefPtr<CefDictionaryValue> item = CefDictionaryValue::Create();
        item->SetString("id", e.id);
        item->SetBool("on", e.on);
        item->SetString("label", std::string(info->label));
        item->SetString("icon", std::string(info->icon));
        list->SetDictionary(list->GetSize(), item);
      }
      CefRefPtr<CefListValue> defaults = CefListValue::Create();
      for (const wheel::Entry& e : wheel::DefaultActions(c)) {
        if (e.on) defaults->SetString(defaults->GetSize(), e.id);
      }
      CefRefPtr<CefDictionaryValue> ctx = CefDictionaryValue::Create();
      ctx->SetList("actions", list);
      ctx->SetList("defaults", defaults);
      contexts->SetDictionary(std::string(wheel::ContextName(c)), ctx);
    }
    d->SetDictionary("contexts", contexts);
    return d;
  }

  FeatureHost* host_ = nullptr;
  int observer_ = 0;
  bool event_pending_ = false;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

}  // namespace

VEYRA_REGISTER_FEATURE(WheelFeature);

}  // namespace veyra
