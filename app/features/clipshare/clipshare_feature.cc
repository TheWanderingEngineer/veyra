// "clipshare" feature (universal clipboard, SYNC-019; docs/bridge/clipshare.md): one profile's side of the
// process-wide ClipShareService (clipshare_service.h). Registers the profile's prefs ("Also share copies from other
// apps", the first-time hint) and answers clipshare.* for Settings -> Sync. The on/off switch itself is the
// profile's "clipboard" sync type (sync.setProfileSync).
//
// Privacy: nothing about clipboard contents is logged or kept on disk; items live in memory and, end-to-end
// encrypted, on the sync server for at most an hour.

#include <string>
#include <vector>

#include "app/features/clipshare/clipshare_service.h"
#include "app/features/feature.h"
#include "app/services/prefs/prefs.h"
#include "app/services/util/utf8_path.h"
#include "include/cef_parser.h"
#include "veyra_build_config.h"

namespace veyra {
namespace {

using clipshare::ClipShareService;

class ClipShareFeature : public Feature {
 public:
  std::string_view name() const override { return "clipshare"; }

  void Start(FeatureHost& host) override {
    host_ = &host;
    data_dir_ = host.DataDir();
    // DataDir() is <profile>/Veyra: the profile's directory name is its parent's name.
    profile_dir_ = PathToUtf8(PathFromUtf8(data_dir_).parent_path().filename());
    host.Prefs().Register(clipshare::kOtherAppsPref, false);
    host.Prefs().Register(clipshare::kHintShownPref, false);
    if (!data_dir_.empty()) ClipShareService::Get().AddProfile(data_dir_, profile_dir_, &host);
  }

  void Shutdown() override {
    if (!data_dir_.empty()) ClipShareService::Get().RemoveProfile(data_dir_);
    host_ = nullptr;
  }

  bool AllowCommandFromPage(std::string_view page_host, std::string_view cmd) const override {
    if (page_host != "settings") return false;
#if VEYRA_TEST_HOOKS
    if (cmd == "clipshare.testCopy" || cmd == "clipshare.testRead" || cmd == "clipshare.testStagePng") return true;
#endif
    return cmd == "clipshare.status" || cmd == "clipshare.setOtherApps";
  }

  void HandleCommand(const BridgeRequest& request, BridgeCallback callback) override {
    const std::string& cmd = request.cmd;
    if (request.is_private) return ReplyError(callback, 403, "not in private windows");
    if (cmd == "clipshare.status") return ReplyDictionary(callback, StatusDict());
    if (cmd == "clipshare.setOtherApps") {
      if (request.args->GetType("on") != VTYPE_BOOL) return ReplyError(callback, 400, "on: expected a boolean");
      host_->Prefs().Set(clipshare::kOtherAppsPref, request.args->GetBool("on"));
      return ReplyDictionary(callback, StatusDict());
    }
#if VEYRA_TEST_HOOKS
    if (cmd == "clipshare.testCopy") return TestCopy(request, callback);
    if (cmd == "clipshare.testStagePng") {
      // A PNG larger than one bridge request (64 KiB), in base64 parts; clipshare.testCopy {stagedPng: true} uses it.
      if (request.args->GetType("reset") == VTYPE_BOOL && request.args->GetBool("reset")) staged_png_.clear();
      if (request.args->GetType("data") == VTYPE_STRING) {
        CefRefPtr<CefBinaryValue> bin = CefBase64Decode(request.args->GetString("data"));
        if (bin && bin->GetSize()) {
          const size_t at = staged_png_.size();
          staged_png_.resize(at + bin->GetSize());
          bin->GetData(staged_png_.data() + at, bin->GetSize(), 0);
        }
      }
      CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
      d->SetInt("bytes", static_cast<int>(staged_png_.size()));
      return ReplyDictionary(callback, d);
    }
    if (cmd == "clipshare.testRead") {
      const ClipShareService::FakeView v = ClipShareService::Get().TestRead();
      CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
      d->SetString("text", v.text);
      d->SetString("png", v.png.empty() ? std::string() : CefBase64Encode(v.png.data(), v.png.size()).ToString());
      d->SetInt("pngBytes", static_cast<int>(v.png.size()));
      d->SetDouble("seq", static_cast<double>(v.seq));
      d->SetInt("writes", v.writes);
      return ReplyDictionary(callback, d);
    }
#endif
    ReplyError(callback, 404, "unknown command");
  }

 private:
  CefRefPtr<CefDictionaryValue> StatusDict() const {
    const clipshare::ServiceStatus s = ClipShareService::Get().Status(profile_dir_);
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetBool("otherApps", host_->Prefs().GetBool(clipshare::kOtherAppsPref));
    d->SetBool("syncing", s.syncing);
    d->SetBool("watching", s.watching);
    d->SetString("lastShare", s.last_share);
    d->SetString("lastApply", s.last_apply);
    d->SetInt("shared", s.shared);
    d->SetInt("applied", s.applied);
    d->SetString("lastFrom", s.last_from);
    d->SetDouble("lastAppliedMs", static_cast<double>(s.last_applied_ms));
    d->SetDouble("lastSharedMs", static_cast<double>(s.last_shared_ms));
    return d;
  }

#if VEYRA_TEST_HOOKS
  void TestCopy(const BridgeRequest& request, BridgeCallback callback) {
    const CefRefPtr<CefDictionaryValue>& a = request.args;
    std::vector<uint8_t> png;
    if (a->GetType("stagedPng") == VTYPE_BOOL && a->GetBool("stagedPng")) png.swap(staged_png_);
    if (a->GetType("png") == VTYPE_STRING) {
      CefRefPtr<CefBinaryValue> bin = CefBase64Decode(a->GetString("png"));
      if (bin && bin->GetSize()) {
        png.resize(bin->GetSize());
        bin->GetData(png.data(), png.size(), 0);
      }
    }
    const std::string text = a->GetType("text") == VTYPE_STRING ? a->GetString("text").ToString() : std::string();
    const std::string source = a->GetType("source") == VTYPE_STRING ? a->GetString("source").ToString() : "veyra";
    const bool priv = a->GetType("privateWindow") == VTYPE_BOOL && a->GetBool("privateWindow");
    const bool excluded = a->GetType("excluded") == VTYPE_BOOL && a->GetBool("excluded");
    if (!ClipShareService::Get().TestCopy(source, text, png, priv, excluded)) {
      return ReplyError(callback, 409, "start with --veyra-clipboard-test");
    }
    ReplyDictionary(callback, StatusDict());
  }
#endif

#if VEYRA_TEST_HOOKS
  std::vector<uint8_t> staged_png_;
#endif
  FeatureHost* host_ = nullptr;
  std::string data_dir_;
  std::string profile_dir_;
};

VEYRA_REGISTER_FEATURE(ClipShareFeature);

}  // namespace
}  // namespace veyra
