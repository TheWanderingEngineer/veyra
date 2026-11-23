// --veyra-autoplay-test=<port>[:verify|:private]: end-to-end check of the
// autoplay policy (MED-005) in a real tab against the local fixture server of
// tests/privacy/autoplay_e2e.ps1 (http://127.0.0.1:<port> is the site under
// test, http://localhost:<port> a second site). The fixture page has an
// unmuted <video autoplay>, a muted <video autoplay muted> and a probe video
// whose play() it calls without a user gesture; it reports in its title. The
// media is silent WAV audio, so nothing is heard while the test runs.
//
// Covers: MED-005
//
// Run 1 (fresh profile):
//   0  Chromium prefs read back: media.autoplay_allowed false, empty
//      allowlist, AUTOPLAY default BLOCK, privacy.getDefaults autoplay=block.
//   1  default: the unmuted video stays paused, play() rejects with
//      NotAllowedError, the muted video plays. Then a click on the page
//      (DevTools Input.dispatchMouseEvent: CEF input, not OS input) and the
//      page's click handler plays another video: allowed after interaction.
//   2  default "allow" (privacy.setDefault): the unmuted video autoplays.
//   3  default back to "block", site 127.0.0.1 set to "block": blocked as by
//      default, muted autoplay still plays (the AUTOPLAY content setting is
//      not acted on by Chromium; "block" is Chromium's default rule).
//   4  site set to "allow": allowlist pref holds the site, the unmuted video
//      autoplays; a private caller may not change site settings (403).
//   5  the other site (localhost) is still blocked although a high Media
//      Engagement Index was seeded for it (Chromium would let it autoplay
//      with sound; Veyra disables that bypass); the site page and list
//      report the exception.
// Run 2 (":verify", same profile): the site's "allow" survived the restart
// (allowlist pref and behaviour); resetting the site empties the allowlist.
// ":private" (with --veyra-private-window): default blocked / muted plays in
// a private tab; the normal profile's "allow" for the site applies there too.
// "AUTOPLAYTEST RESULT PASS|FAIL" in the debug log; the browser quits itself.

#include <string>

#include "app/features/privacy/core/privacy_policy.h"
#include "app/features/privacy/privacy_feature.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/cef_parser.h"
#include "include/cef_request_context.h"
#include "include/wrapper/cef_closure_task.h"

namespace veyra {

struct PrivacyFeature::AutoplayTest {
  enum class Mode { kRun, kVerify, kPrivate };
  Mode mode = Mode::kRun;
  std::string base;   // http://127.0.0.1:<port>
  std::string third;  // http://localhost:<port>
  int tab_id = 0;
  CefRefPtr<CefBrowser> browser;  // The fixture page's tab.
  std::string await;              // Title prefix awaited ("" = none).
  int polls = 0;
  bool ok = true;
  bool done = false;
};

namespace {

constexpr char kSwitch[] = "veyra-autoplay-test";

void Later(std::function<void()> task, int64_t delay_ms) {
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::function<void()> t) { t(); }, std::move(task)),
                     delay_ms);
}

std::string Field(const std::string& results, const std::string& key) {
  const std::string needle = " " + key + "=";
  const std::string padded = " " + results;
  const size_t at = padded.find(needle);
  if (at == std::string::npos) return {};
  const size_t start = at + needle.size();
  const size_t end = padded.find(' ', start);
  return padded.substr(start, end == std::string::npos ? std::string::npos : end - start);
}

class AutoplayCallback : public CefMessageRouterBrowserSide::Callback {
 public:
  using Done = std::function<void(bool, CefRefPtr<CefDictionaryValue>)>;
  explicit AutoplayCallback(Done done) : done_(std::move(done)) {}
  void Success(const CefString& response) override {
    CefRefPtr<CefValue> v = CefParseJSON(response, JSON_PARSER_RFC);
    Finish(true, v && v->GetType() == VTYPE_DICTIONARY ? v->GetDictionary()
                                                       : CefDictionaryValue::Create());
  }
  void Success(const void* data, size_t size) override { Finish(false, nullptr); }
  void Failure(int error_code, const CefString& error_message) override {
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetInt("code", error_code);
    d->SetString("error", error_message);
    Finish(false, d);
  }

 private:
  void Finish(bool ok, CefRefPtr<CefDictionaryValue> d) {
    if (!done_) return;
    Done done = std::move(done_);
    done_ = nullptr;
    // Replies may arrive synchronously inside HandleCommand: continue later.
    Later([done, ok, d] { done(ok, d); }, 0);
  }
  Done done_;
  IMPLEMENT_REFCOUNTING(AutoplayCallback);
};

CefRefPtr<CefDictionaryValue> Args(std::initializer_list<std::pair<const char*, std::string>> kv) {
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  for (const auto& [k, v] : kv) d->SetString(k, v);
  return d;
}

// The "autoplay" entry of a privacy.getSite / getDefaults reply.
CefRefPtr<CefDictionaryValue> AutoplayEntry(CefRefPtr<CefDictionaryValue> reply) {
  CefRefPtr<CefListValue> list = reply ? reply->GetList("permissions") : nullptr;
  for (size_t i = 0; list && i < list->GetSize(); ++i) {
    CefRefPtr<CefDictionaryValue> d = list->GetDictionary(i);
    if (d && d->GetString("name").ToString() == "autoplay") return d;
  }
  return nullptr;
}

std::string Str(CefRefPtr<CefDictionaryValue> d, const char* key) {
  return d && d->GetType(key) == VTYPE_STRING ? d->GetString(key).ToString() : std::string();
}

// media.autoplay_whitelist as "a|b|c" ("?" if it cannot be read).
std::string AllowlistText(CefRefPtr<CefRequestContext> context) {
  CefRefPtr<CefValue> v =
      context ? context->GetPreference(privacy::kAutoplayAllowlistPref) : nullptr;
  if (!v || v->GetType() != VTYPE_LIST) return "?";
  CefRefPtr<CefListValue> list = v->GetList();
  std::string out;
  for (size_t i = 0; i < list->GetSize(); ++i) {
    out += (out.empty() ? "" : "|") + list->GetString(i).ToString();
  }
  return out;
}

std::string AllowedPrefText(CefRefPtr<CefRequestContext> context) {
  CefRefPtr<CefValue> v = context ? context->GetPreference(privacy::kAutoplayAllowedPref) : nullptr;
  if (!v || v->GetType() != VTYPE_BOOL) return "?";
  return v->GetBool() ? "true" : "false";
}

}  // namespace

#define AP_CHECK(name, cond, detail)                                                     \
  do {                                                                                   \
    const bool pass_ = (cond);                                                           \
    LOG(WARNING) << "AUTOPLAYTEST " << (name) << (pass_ ? " PASS" : " FAIL")             \
                 << (std::string(detail).empty() ? "" : " ") << std::string(detail);     \
    if (!pass_) autoplay_test_->ok = false;                                              \
  } while (0)

void PrivacyFeature::AutoplayTestStart() {
  autoplay_test_ = std::make_shared<AutoplayTest>();
  std::string value = CefCommandLine::GetGlobalCommandLine()->GetSwitchValue(kSwitch).ToString();
  if (const size_t colon = value.find(':'); colon != std::string::npos) {
    const std::string mode = value.substr(colon + 1);
    autoplay_test_->mode = mode == "verify"    ? AutoplayTest::Mode::kVerify
                           : mode == "private" ? AutoplayTest::Mode::kPrivate
                                               : AutoplayTest::Mode::kRun;
    value.resize(colon);
  }
  int port = 0;
  for (char c : value) port = (c >= '0' && c <= '9' && port < 65536) ? port * 10 + (c - '0') : -1;
  if (port <= 0 || port > 65535) {
    LOG(WARNING) << "AUTOPLAYTEST bad port \"" << value << "\"";
    LOG(WARNING) << "AUTOPLAYTEST RESULT FAIL";
    autoplay_test_->done = true;
    return;
  }
  autoplay_test_->base = "http://127.0.0.1:" + std::to_string(port);
  autoplay_test_->third = "http://localhost:" + std::to_string(port);
  LOG(WARNING) << "AUTOPLAYTEST start mode=" << static_cast<int>(autoplay_test_->mode);
  auto alive = alive_;
  Later([alive, this] { if (*alive) AutoplayTestStep(0); }, 1500);
  Later(
      [alive, this] {
        if (!*alive || !autoplay_test_ || autoplay_test_->done) return;
        LOG(WARNING) << "AUTOPLAYTEST timeout waiting for \"" << autoplay_test_->await << "\"";
        autoplay_test_->ok = false;
        AutoplayTestFinish();
      },
      90000);
}

void PrivacyFeature::AutoplayTestOnFrame(const TabInfo& info, CefRefPtr<CefFrame> frame) {
  if (!autoplay_test_ || !frame || !frame->IsMain()) return;
  if (frame->GetURL().ToString().find("/autoplay/") != std::string::npos) {
    autoplay_test_->browser = frame->GetBrowser();
  }
}

void PrivacyFeature::AutoplayTestStep(int step) {
  if (!host_ || !autoplay_test_ || autoplay_test_->done) return;
  AutoplayTest& t = *autoplay_test_;
  auto alive = alive_;
  CefRefPtr<CefRequestContext> context = host_->RequestContext();
  // Bridge commands as the settings page of a normal (or private) window.
  auto command = [this](const std::string& cmd, CefRefPtr<CefDictionaryValue> args, bool is_private,
                        AutoplayCallback::Done done) {
    BridgeRequest request;
    request.cmd = cmd;
    request.args = args ? args : CefDictionaryValue::Create();
    request.page_host = "settings";
    request.tab_id = autoplay_test_->tab_id;
    request.is_private = is_private;
    HandleCommand(request, new AutoplayCallback(std::move(done)));
  };
  auto open = [this](const std::string& origin, const std::string& phase, bool new_tab) {
    autoplay_test_->await = "AUTOPLAYTEST" + phase + " ";
    const std::string url = origin + "/autoplay/page.html?phase=" + phase;
    if (new_tab || autoplay_test_->tab_id == 0) {
      host_->OpenUrl(url, OpenDisposition::kForegroundTab);
    } else {
      host_->OpenUrl(url, OpenDisposition::kCurrentTab, autoplay_test_->tab_id);
    }
  };

  if (step == 0) {
    if (host_->AllTabs().empty() || !context) {
      if (++t.polls > 60) {
        LOG(WARNING) << "AUTOPLAYTEST no window";
        t.ok = false;
        AutoplayTestFinish();
        return;
      }
      Later([alive, this] { if (*alive) AutoplayTestStep(0); }, 500);
      return;
    }
    AP_CHECK("pref-autoplay-allowed-off", AllowedPrefText(context) == "false",
             AllowedPrefText(context));
    AP_CHECK("content-setting-default-block",
             context->GetContentSetting("", "", CEF_CONTENT_SETTING_TYPE_AUTOPLAY) ==
                 CEF_CONTENT_SETTING_VALUE_BLOCK,
             "");
    const std::string allowlist = AllowlistText(context);
    if (t.mode == AutoplayTest::Mode::kVerify) {
      AP_CHECK("persist-allowlist", allowlist.find("127.0.0.1") != std::string::npos, allowlist);
      command("privacy.getSite", Args({{"origin", t.base}}), false,
              [alive, this](bool ok, CefRefPtr<CefDictionaryValue> site) {
                if (!*alive || !autoplay_test_) return;
                CefRefPtr<CefDictionaryValue> e = AutoplayEntry(site);
                AP_CHECK("persist-site-allow", ok && Str(e, "value") == "allow", Str(e, "value"));
                // Behaviour after the restart: the site's unmuted video autoplays.
                AutoplayTestStep(10);
              });
      return;
    }
    AP_CHECK("allowlist-empty", allowlist.empty(), allowlist);
    command("privacy.getDefaults", nullptr, false,
            [alive, this, open](bool ok, CefRefPtr<CefDictionaryValue> defaults) {
              if (!*alive || !autoplay_test_) return;
              CefRefPtr<CefDictionaryValue> e = AutoplayEntry(defaults);
              AP_CHECK("default-autoplay-block", ok && Str(e, "value") == "block", Str(e, "value"));
              open(autoplay_test_->base, "1", true);
            });
    return;
  }
  if (step == 10) {  // Verify run: the persisted "allow" in action.
    open(t.base, "6", true);
    return;
  }
}

void PrivacyFeature::AutoplayTestOnTitle(const TabInfo& info) {
  if (!autoplay_test_ || autoplay_test_->done || autoplay_test_->await.empty()) return;
  if (info.title.rfind(autoplay_test_->await, 0) != 0) return;
  AutoplayTest& t = *autoplay_test_;
  // "AUTOPLAYTEST" + phase + " "
  const std::string phase = t.await.substr(12, t.await.size() - 13);
  const std::string r = info.title.substr(t.await.size());
  t.await.clear();
  t.tab_id = info.tab_id;
  LOG(WARNING) << "AUTOPLAYTEST page " << phase << (info.is_private ? " (private)" : "") << ": "
               << r;
  auto alive = alive_;
  auto command = [this](const std::string& cmd, CefRefPtr<CefDictionaryValue> args, bool is_private,
                        AutoplayCallback::Done done) {
    BridgeRequest request;
    request.cmd = cmd;
    request.args = args ? args : CefDictionaryValue::Create();
    request.page_host = "settings";
    request.tab_id = autoplay_test_->tab_id;
    request.is_private = is_private;
    HandleCommand(request, new AutoplayCallback(std::move(done)));
  };
  auto reload = [this](const std::string& origin, const std::string& next) {
    autoplay_test_->await = "AUTOPLAYTEST" + next + " ";
    host_->OpenUrl(origin + "/autoplay/page.html?phase=" + next, OpenDisposition::kCurrentTab,
                   autoplay_test_->tab_id);
  };
  const std::string detail = "sound=" + Field(r, "sound") + " probe=" + Field(r, "probe") +
                             " muted=" + Field(r, "muted") + " ready=" + Field(r, "ready");
  auto expect_blocked = [&](const std::string& prefix) {
    AP_CHECK(prefix + "-sound-autoplay-blocked", Field(r, "sound") == "paused", detail);
    AP_CHECK(prefix + "-play-rejected", Field(r, "probe") == "NotAllowedError", detail);
    AP_CHECK(prefix + "-muted-autoplay-plays", Field(r, "muted") == "playing", detail);
  };
  auto expect_allowed = [&](const std::string& prefix) {
    AP_CHECK(prefix + "-sound-autoplays", Field(r, "sound") == "playing", detail);
    AP_CHECK(prefix + "-play-resolves", Field(r, "probe") == "ok", detail);
  };

  if (phase == "1") {
    AP_CHECK("media-loaded", Field(r, "ready") == "4" || Field(r, "ready") == "3", detail);
    expect_blocked("default");
    if (t.mode == AutoplayTest::Mode::kPrivate) {
      AP_CHECK("private-tab", info.is_private, "");
      // The normal profile's "allow" for the site reaches private windows.
      command("privacy.setSitePermission",
              Args({{"origin", t.base}, {"name", "autoplay"}, {"value", "allow"}}), false,
              [alive, this, reload](bool ok, CefRefPtr<CefDictionaryValue> reply) {
                if (!*alive || !autoplay_test_) return;
                AP_CHECK("site-allow-set", ok && Str(reply, "effective") == "allow",
                         Str(reply, "effective"));
                reload(autoplay_test_->base, "4");
              });
      return;
    }
    // A click on the page (CEF input to the tab): the user interacted, so
    // the page may now start audible playback.
    if (!t.browser) {
      AP_CHECK("click-target", false, "no browser for the fixture tab");
      AutoplayTestFinish();
      return;
    }
    t.await = "AUTOPLAYTEST1C ";
    for (const char* type : {"mousePressed", "mouseReleased"}) {
      CefRefPtr<CefDictionaryValue> p = CefDictionaryValue::Create();
      p->SetString("type", type);
      p->SetInt("x", 200);
      p->SetInt("y", 300);
      p->SetString("button", "left");
      p->SetInt("buttons", 1);
      p->SetInt("clickCount", 1);
      t.browser->GetHost()->ExecuteDevToolsMethod(0, "Input.dispatchMouseEvent", p);
    }
    return;
  }
  if (phase == "1C") {
    AP_CHECK("interaction-unlocks-sound", Field(r, "clickplay") == "ok",
             "clickplay=" + Field(r, "clickplay"));
    command("privacy.setDefault", Args({{"name", "autoplay"}, {"value", "allow"}}), false,
            [alive, this, reload](bool ok, CefRefPtr<CefDictionaryValue> reply) {
              if (!*alive || !autoplay_test_) return;
              CefRefPtr<CefRequestContext> c = host_->RequestContext();
              AP_CHECK("default-allow-set",
                       ok && Str(reply, "value") == "allow" && AllowedPrefText(c) == "true",
                       Str(reply, "value") + " media.autoplay_allowed=" + AllowedPrefText(c));
              reload(autoplay_test_->base, "2");
            });
    return;
  }
  if (phase == "2") {
    expect_allowed("default-allow");
    command("privacy.setDefault", Args({{"name", "autoplay"}, {"value", "block"}}), false,
            [alive, this, command, reload](bool ok, CefRefPtr<CefDictionaryValue> reply) {
              if (!*alive || !autoplay_test_) return;
              CefRefPtr<CefRequestContext> c = host_->RequestContext();
              AP_CHECK("default-block-restored", ok && AllowedPrefText(c) == "false",
                       "media.autoplay_allowed=" + AllowedPrefText(c));
              command("privacy.setSitePermission",
                      Args({{"origin", autoplay_test_->base},
                            {"name", "autoplay"},
                            {"value", "block"}}),
                      false,
                      [alive, this, reload](bool ok, CefRefPtr<CefDictionaryValue> reply) {
                        if (!*alive || !autoplay_test_) return;
                        AP_CHECK("site-block-set",
                                 ok && Str(reply, "value") == "block" &&
                                     Str(reply, "effective") == "block",
                                 Str(reply, "value") + "/" + Str(reply, "effective"));
                        reload(autoplay_test_->base, "3");
                      });
            });
    return;
  }
  if (phase == "3") {
    expect_blocked("site-block");
    command("privacy.setSitePermission",
            Args({{"origin", t.base}, {"name", "autoplay"}, {"value", "allow"}}), false,
            [alive, this, command, reload](bool ok, CefRefPtr<CefDictionaryValue> reply) {
              if (!*alive || !autoplay_test_) return;
              const std::string allowlist = AllowlistText(host_->RequestContext());
              AP_CHECK("site-allow-set", ok && Str(reply, "effective") == "allow",
                       Str(reply, "effective"));
              AP_CHECK("allowlist-has-site", allowlist.find("127.0.0.1") != std::string::npos &&
                                                 allowlist.find("localhost") == std::string::npos,
                       allowlist);
              // INC-001: a private window may not change site settings.
              command("privacy.setSitePermission",
                      Args({{"origin", autoplay_test_->third},
                            {"name", "autoplay"},
                            {"value", "allow"}}),
                      true, [alive, this, reload](bool ok, CefRefPtr<CefDictionaryValue> reply) {
                        if (!*alive || !autoplay_test_) return;
                        AP_CHECK("private-caller-refused",
                                 !ok && reply && reply->GetInt("code") == 403 &&
                                     AllowlistText(host_->RequestContext()).find("localhost") ==
                                         std::string::npos,
                                 reply ? std::to_string(reply->GetInt("code")) : "");
                        reload(autoplay_test_->base, "4");
                      });
            });
    return;
  }
  if (phase == "4") {
    expect_allowed(t.mode == AutoplayTest::Mode::kPrivate ? "private-site-allow" : "site-allow");
    AP_CHECK("site-allow-muted-plays", Field(r, "muted") == "playing", detail);
    if (t.mode == AutoplayTest::Mode::kPrivate) {
      AP_CHECK("private-tab-still", info.is_private, "");
      command("privacy.setSitePermission",
              Args({{"origin", t.base}, {"name", "autoplay"}, {"value", "allow"}}), true,
              [alive, this](bool ok, CefRefPtr<CefDictionaryValue> reply) {
                if (!*alive || !autoplay_test_) return;
                AP_CHECK("private-caller-refused", !ok && reply && reply->GetInt("code") == 403,
                         reply ? std::to_string(reply->GetInt("code")) : "");
                AutoplayTestFinish();
              });
      return;
    }
    // The other site keeps the default, even with a high Media Engagement
    // Index (seeded here as if it had been played often): Veyra turns off
    // Chromium's MEI autoplay bypass.
    CefRefPtr<CefDictionaryValue> mei = CefDictionaryValue::Create();
    mei->SetInt("visits", 30);
    mei->SetInt("mediaPlaybacks", 30);
    mei->SetBool("hasHighScore", true);
    CefRefPtr<CefValue> mei_value = CefValue::Create();
    mei_value->SetDictionary(mei);
    CefRefPtr<CefRequestContext> context = host_->RequestContext();
    context->SetWebsiteSetting(t.third, t.third, CEF_CONTENT_SETTING_TYPE_MEDIA_ENGAGEMENT,
                               mei_value);
    CefRefPtr<CefValue> stored =
        context->GetWebsiteSetting(t.third, t.third, CEF_CONTENT_SETTING_TYPE_MEDIA_ENGAGEMENT);
    AP_CHECK("mei-seeded",
             stored && stored->GetType() == VTYPE_DICTIONARY &&
                 stored->GetDictionary()->GetBool("hasHighScore"),
             "");
    reload(t.third, "5");
    return;
  }
  if (phase == "5") {
    expect_blocked("other-site-high-mei");
    command("privacy.getSite", Args({{"origin", t.base}}), false,
            [alive, this, command](bool ok, CefRefPtr<CefDictionaryValue> site) {
              if (!*alive || !autoplay_test_) return;
              CefRefPtr<CefDictionaryValue> e = AutoplayEntry(site);
              AP_CHECK("site-page-autoplay",
                       ok && Str(e, "value") == "allow" && Str(e, "effective") == "allow" &&
                           Str(e, "default") == "block",
                       Str(e, "value") + "/" + Str(e, "effective") + "/" + Str(e, "default"));
              command("privacy.listSites", nullptr, false,
                      [alive, this](bool ok, CefRefPtr<CefDictionaryValue> list) {
                        if (!*alive || !autoplay_test_) return;
                        int perms = -1;
                        CefRefPtr<CefListValue> sites = list ? list->GetList("sites") : nullptr;
                        for (size_t i = 0; sites && i < sites->GetSize(); ++i) {
                          CefRefPtr<CefDictionaryValue> d = sites->GetDictionary(i);
                          if (d && d->GetString("site").ToString() == "127.0.0.1") {
                            perms = d->GetInt("permissions");
                          }
                        }
                        AP_CHECK("site-list-exception", ok && perms >= 1,
                                 "permissions=" + std::to_string(perms));
                        AutoplayTestFinish();
                      });
            });
    return;
  }
  if (phase == "6") {  // Verify run.
    expect_allowed("persist");
    command("privacy.resetSite", Args({{"origin", t.base}}), false,
            [alive, this](bool ok, CefRefPtr<CefDictionaryValue>) {
              if (!*alive || !autoplay_test_) return;
              const std::string allowlist = AllowlistText(host_->RequestContext());
              AP_CHECK("reset-empties-allowlist", ok && allowlist.empty(), allowlist);
              AutoplayTestFinish();
            });
    return;
  }
}

void PrivacyFeature::AutoplayTestFinish() {
  if (!autoplay_test_ || autoplay_test_->done) return;
  autoplay_test_->done = true;
  autoplay_test_->browser = nullptr;
  LOG(WARNING) << "AUTOPLAYTEST RESULT " << (autoplay_test_->ok ? "PASS" : "FAIL");
  auto alive = alive_;
  Later(
      [alive, this] {
        if (!*alive || !host_) return;
        for (const TabInfo& t : host_->AllTabs()) host_->CloseTab(t.tab_id);
      },
      500);
}

}  // namespace veyra
