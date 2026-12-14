#include "app/features/clipshare/clipshare_service.h"

#include <chrono>
#include <cstdlib>
#include <utility>

#include "app/core/veyra_window.h"
#include "app/features/clipguard/core/command_check.h"
#include "app/features/clipshare/clip_exclusions.h"
#include "app/features/feature.h"
#include "app/features/sync/sync_service.h"
#include "app/services/crypto/crypto.h"
#include "app/services/prefs/prefs.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/cef_image.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"
#include "veyra_build_config.h"

namespace veyra::clipshare {

namespace {

int64_t NowMs() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

void OnFileThread(std::function<void()> task) {
  CefPostTask(TID_FILE_USER_BLOCKING, base::BindOnce([](std::function<void()> t) { t(); }, std::move(task)));
}

std::vector<uint8_t> BinaryBytes(CefRefPtr<CefBinaryValue> v) {
  std::vector<uint8_t> out;
  if (!v || !v->GetSize()) return out;
  out.resize(v->GetSize());
  v->GetData(out.data(), out.size(), 0);
  return out;
}

// A clipboard image re-encoded for sharing (file thread): PNG when it fits, else JPEG (opaque images), smaller and
// smaller until it fits kMaxImageBytes. Nothing of the original file (metadata, color profile chunks) is kept.
struct Encoded {
  std::string data;
  std::string mime;
  uint32_t width = 0;
  uint32_t height = 0;
};
std::optional<Encoded> EncodeForShare(const std::vector<uint8_t>& png) {
  if (png.empty() || png.size() > kMaxSourceImageBytes) return std::nullopt;
  CefRefPtr<CefImage> src = CefImage::CreateImage();
  if (!src->AddPNG(1.0f, png.data(), png.size())) return std::nullopt;
  int w = 0, h = 0;
  const std::vector<uint8_t> bgra =
      BinaryBytes(src->GetAsBitmap(1.0f, CEF_COLOR_TYPE_BGRA_8888, CEF_ALPHA_TYPE_POSTMULTIPLIED, w, h));
  if (w <= 0 || h <= 0 || bgra.size() != static_cast<size_t>(w) * h * 4) return std::nullopt;
  const bool alpha = HasAlpha(bgra);
  for (int attempt = 0; attempt < 8; ++attempt) {
    const auto [tw, th] = ImagePlan(static_cast<uint32_t>(w), static_cast<uint32_t>(h), attempt);
    if (!tw || !th) break;
    const std::vector<uint8_t> px = ResizeBgra(bgra, static_cast<uint32_t>(w), static_cast<uint32_t>(h), tw, th);
    if (px.empty()) break;
    CefRefPtr<CefImage> img = CefImage::CreateImage();
    if (!img->AddBitmap(1.0f, static_cast<int>(tw), static_cast<int>(th), CEF_COLOR_TYPE_BGRA_8888,
                        CEF_ALPHA_TYPE_POSTMULTIPLIED, px.data(), px.size())) {
      break;
    }
    int ow = 0, oh = 0;
    std::vector<uint8_t> out = BinaryBytes(img->GetAsPNG(1.0f, true, ow, oh));
    std::string mime = "image/png";
    if ((out.empty() || out.size() > kMaxImageBytes) && !alpha) {
      out = BinaryBytes(img->GetAsJPEG(1.0f, 85, ow, oh));
      mime = "image/jpeg";
    }
    if (!out.empty() && out.size() <= kMaxImageBytes) {
      return Encoded{std::string(out.begin(), out.end()), mime, tw, th};
    }
  }
  return std::nullopt;
}

// An item's image as PNG for the clipboard (file thread).
std::vector<uint8_t> PngForClipboard(const ClipItem& item) {
  const auto* p = reinterpret_cast<const uint8_t*>(item.data.data());
  if (item.mime == "image/png") return std::vector<uint8_t>(p, p + item.data.size());
  CefRefPtr<CefImage> img = CefImage::CreateImage();
  if (!img->AddJPEG(1.0f, p, item.data.size())) return {};
  int w = 0, h = 0;
  return BinaryBytes(img->GetAsPNG(1.0f, true, w, h));
}

std::string ThisDeviceName() {
  if (sync::Engine* engine = sync::SyncService::Get().engine(); engine && engine->signed_in()) {
    const std::string name = engine->Status().device_name;
    if (!name.empty()) return name.substr(0, kMaxDeviceNameBytes);
  }
  return {};
}

}  // namespace

#if VEYRA_TEST_HOOKS
struct ClipShareService::Fake {
  platform::Content content;
  uint64_t seq = 1;
  int writes = 0;
  std::vector<uint64_t> self;
};
#endif

ClipShareService& ClipShareService::Get() {
  static ClipShareService* service = new ClipShareService();  // lives until exit
  return *service;
}

ClipShareService::ClipShareService() {
  apply_.started_ms = NowMs();
#if VEYRA_TEST_HOOKS
  CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
  if (cl && cl->HasSwitch("veyra-clipboard-test")) fake_ = std::make_unique<Fake>();
  if (cl && cl->HasSwitch("veyra-clipboard-lifetime-test")) {
    const int64_t ms = std::atoll(cl->GetSwitchValue("veyra-clipboard-lifetime-test").ToString().c_str());
    if (ms > 0) apply_.lifetime_ms = ms;
  }
#endif
  ClipSyncAccessInstance() = this;
}

ClipShareService::~ClipShareService() {
  *alive_ = false;
  if (ClipSyncAccessInstance() == this) ClipSyncAccessInstance() = nullptr;
}

// ---------------------------------------------------------------- profiles

void ClipShareService::AddProfile(const std::string& data_dir, const std::string& profile_dir, FeatureHost* host) {
  Profile& p = profiles_[data_dir];
  p.profile_dir = profile_dir;
  p.host = host;
  UpdateWatching();
}

void ClipShareService::RemoveProfile(const std::string& data_dir) {
  auto it = profiles_.find(data_dir);
  if (it == profiles_.end()) return;
  // The collection may keep running without the feature (app quit order): no host, no sharing.
  it->second.host = nullptr;
  if (!it->second.publish) profiles_.erase(it);
  UpdateWatching();
}

ClipShareService::Profile* ClipShareService::FindByDir(const std::string& profile_dir) {
  for (auto& [data_dir, p] : profiles_) {
    if (p.profile_dir == profile_dir) return &p;
  }
  return nullptr;
}

ClipShareService::Profile* ClipShareService::FindByDataDir(const std::string& data_dir) {
  auto it = profiles_.find(data_dir);
  return it == profiles_.end() ? nullptr : &it->second;
}

ServiceStatus ClipShareService::Status(const std::string& profile_dir) const {
  ServiceStatus s = status_;
  s.watching = watching_;
  s.syncing = false;
  for (const auto& [data_dir, p] : profiles_) {
    if (p.profile_dir == profile_dir) s.syncing = !!p.publish;
  }
  return s;
}

void ClipShareService::CollectionStarted(const std::string& profile_dir, std::function<void(ClipItem)> publish) {
  Profile* p = FindByDir(profile_dir);
  if (!p) {
    // The feature registers later (start order): keep the callback under a placeholder key.
    p = &profiles_["?" + profile_dir];
    p->profile_dir = profile_dir;
  }
  p->publish = std::move(publish);
  if (sync::Engine* engine = sync::SyncService::Get().engine()) apply_.own_device_id = engine->device_id();
  UpdateWatching();
}

void ClipShareService::CollectionStopped(const std::string& profile_dir) {
  for (auto it = profiles_.begin(); it != profiles_.end(); ++it) {
    if (it->second.profile_dir != profile_dir) continue;
    it->second.publish = nullptr;
    if (!it->second.host) profiles_.erase(it);
    break;
  }
  UpdateWatching();
}

void ClipShareService::UpdateWatching() {
  // Merge a placeholder (collection started before the feature) into the feature's entry.
  for (auto it = profiles_.begin(); it != profiles_.end();) {
    if (it->first.rfind('?', 0) == 0) {
      Profile* real = nullptr;
      for (auto& [k, p] : profiles_) {
        if (k[0] != '?' && p.profile_dir == it->second.profile_dir) real = &p;
      }
      if (real) {
        if (!real->publish) real->publish = std::move(it->second.publish);
        it = profiles_.erase(it);
        continue;
      }
    }
    ++it;
  }
  bool want = false;
  for (const auto& [k, p] : profiles_) want = want || (p.publish && p.host);
  if (want == watching_) return;
  watching_ = want;
  if (want) {
    BackendStart();
  } else {
    BackendStop();
  }
}

// ---------------------------------------------------------------- local copies

void ClipShareService::OnChange(const platform::Change& change, bool force_private, bool excluded) {
  if (change.source == Source::kSelf) return;
  const int64_t now = NowMs();
  apply_.last_local_change_ms = now;

  bool private_window = force_private;
  std::string data_dir;
  if (!VeyraWindow::ActiveWindowInfo(&private_window, &data_dir)) data_dir.clear();
  private_window = private_window || force_private;
  Profile* p = data_dir.empty() ? nullptr : FindByDataDir(data_dir);
  if (!p) {
    for (auto& [k, prof] : profiles_) {
      if (prof.host && prof.publish) p = &prof;  // no window: the first syncing profile
      if (p) break;
    }
  }
  ShareInput in;
  in.source = change.source;
  in.private_window = private_window;
  in.excluded = excluded || IsClipboardSequenceExcluded(change.seq);
  in.other_apps = p && p->host && p->host->Prefs().GetBool(kOtherAppsPref);
  in.syncing = p && p->host && p->publish;
  ShareDecision d = DecideShare(in);
  platform::Content content;
  if (d == ShareDecision::kShare) {
    content = BackendRead();
    // SAFE-004: a hidden command of a fake "verify you are human" page never goes to the other devices.
    in.dangerous = !content.text.empty() && clipguard::Check(content.text).level == clipguard::Level::kDangerous;
    d = DecideShare(in);
  }
  status_.last_share = ShareDecisionName(d);
  if (d != ShareDecision::kShare) return;
  Share(*p, content);
}

void ClipShareService::Share(Profile& p, const platform::Content& content) {
  const std::string profile_dir = p.profile_dir;
  const int64_t now = NowMs();
  if (!content.png.empty()) {
    std::weak_ptr<bool> alive = alive_;
    OnFileThread([this, alive, profile_dir, png = content.png, now] {
      std::optional<Encoded> enc = EncodeForShare(png);
      veyra::PostToUi([this, alive, profile_dir, enc = std::move(enc), now] {
        auto a = alive.lock();
        if (!a || !*a) return;
        if (!enc) {
          status_.last_share = "image_too_large";
          return;
        }
        ClipItem item;
        item.kind = ClipKind::kImage;
        item.data = enc->data;
        item.mime = enc->mime;
        item.width = enc->width;
        item.height = enc->height;
        item.created_ms = now;
        Publish(profile_dir, std::move(item));
      });
    });
    return;
  }
  std::optional<ClipItem> item = TextItem(content.text);
  if (!item) {
    status_.last_share = content.text.empty() ? "empty" : "text_not_shared";
    return;
  }
  // Some apps write the same text twice in a row (two clipboard transactions): one upload.
  if (item->data == last_shared_text_ && now - last_shared_text_ms_ < 3000) {
    status_.last_share = "duplicate";
    return;
  }
  last_shared_text_ = item->data;
  last_shared_text_ms_ = now;
  item->created_ms = now;
  Publish(profile_dir, std::move(*item));
}

void ClipShareService::Publish(const std::string& profile_dir, ClipItem item) {
  Profile* p = FindByDir(profile_dir);
  if (!p || !p->publish) return;
  item.item_id = ItemIdOf(crypto::RandomBytes(16));
  item.device_name = ThisDeviceName();
  item.platform = platform::PlatformName();
  // A remote item copied before this one must not replace it later.
  apply_.last_local_change_ms = std::max(apply_.last_local_change_ms, item.created_ms);
  status_.shared++;
  status_.last_shared_ms = item.created_ms;
  p->publish(std::move(item));
}

// ---------------------------------------------------------------- remote items

void ClipShareService::RemoteItem(const std::string& profile_dir, const ClipItem& item) {
  if (sync::Engine* engine = sync::SyncService::Get().engine()) apply_.own_device_id = engine->device_id();
  const ApplyDecision d = DecideApply(item, apply_, NowMs());
  status_.last_apply = ApplyDecisionName(d);
  if (d == ApplyDecision::kOwn) return;
  if (item.hlc > apply_.applied_hlc) apply_.applied_hlc = item.hlc;
  if (d != ApplyDecision::kApply) return;
  if (item.kind != ClipKind::kImage) {
    Apply(profile_dir, item, {});
    return;
  }
  std::weak_ptr<bool> alive = alive_;
  OnFileThread([this, alive, profile_dir, item] {
    std::vector<uint8_t> png = PngForClipboard(item);
    veyra::PostToUi([this, alive, profile_dir, item, png = std::move(png)]() mutable {
      auto a = alive.lock();
      if (a && *a) Apply(profile_dir, item, std::move(png));
    });
  });
}

void ClipShareService::Apply(const std::string& profile_dir, const ClipItem& item, std::vector<uint8_t> png) {
  // Something copied here while the image was converted wins.
  if (item.created_ms <= apply_.last_local_change_ms || item.hlc < apply_.applied_hlc) {
    status_.last_apply = ApplyDecisionName(ApplyDecision::kLocalNewer);
    return;
  }
  uint64_t seq = 0;
  if (item.kind == ClipKind::kImage) {
    if (!png.empty()) seq = BackendWriteImage(png);
  } else {
    seq = BackendWriteText(item.data);
  }
  if (!seq) {
    status_.last_apply = "write_failed";
    return;
  }
  status_.applied++;
  status_.last_applied_ms = NowMs();
  status_.last_from = FromLabel(item);
  ShowHint(profile_dir, item);
}

void ClipShareService::ShowHint(const std::string& profile_dir, const ClipItem& item) {
  Profile* p = FindByDir(profile_dir);
  if (!p || !p->host) return;
  prefs::Prefs& prefs = p->host->Prefs();
  if (prefs.GetBool(kHintShownPref)) return;
  prefs.Set(kHintShownPref, true);
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  d->SetString("from", FromLabel(item));
  d->SetString("kind", item.kind == ClipKind::kImage ? "image" : item.kind == ClipKind::kLink ? "link" : "text");
  const int window = p->host->ActiveWindowId();
  if (window) p->host->SendToWindow(window, "clipshare.received", d);
}

// ---------------------------------------------------------------- backend

void ClipShareService::BackendStart() {
#if VEYRA_TEST_HOOKS
  if (fake_) return;
#endif
  if (watcher_id_) return;
  std::weak_ptr<bool> alive = alive_;
  watcher_id_ = platform::AddWatcher([this, alive](const platform::Change& change) {
    auto a = alive.lock();
    if (a && *a) OnChange(change);
  });
}

void ClipShareService::BackendStop() {
#if VEYRA_TEST_HOOKS
  if (fake_) return;
#endif
  if (watcher_id_) platform::RemoveWatcher(watcher_id_);
  watcher_id_ = 0;
}

platform::Content ClipShareService::BackendRead() {
#if VEYRA_TEST_HOOKS
  if (fake_) return fake_->content;
#endif
  return platform::Read();
}

uint64_t ClipShareService::BackendWriteText(const std::string& text) {
#if VEYRA_TEST_HOOKS
  if (fake_) {
    fake_->content = platform::Content{text, {}};
    fake_->writes++;
    return ++fake_->seq;
  }
#endif
  return platform::WriteText(text);
}

uint64_t ClipShareService::BackendWriteImage(const std::vector<uint8_t>& png) {
#if VEYRA_TEST_HOOKS
  if (fake_) {
    fake_->content = platform::Content{{}, png};
    fake_->writes++;
    return ++fake_->seq;
  }
#endif
  return platform::WriteImage(png);
}

#if VEYRA_TEST_HOOKS
bool ClipShareService::TestCopy(const std::string& source, const std::string& text, const std::vector<uint8_t>& png,
                                bool private_window, bool excluded) {
  if (!fake_) return false;
  fake_->content = platform::Content{text, png};
  platform::Change change;
  change.seq = ++fake_->seq;
  change.source = source == "other" ? Source::kOtherApp : source == "concealed" ? Source::kConcealed : Source::kVeyra;
  if (!watching_) {
    // Not watching (no collection runs): the change still counts as a local copy.
    apply_.last_local_change_ms = NowMs();
    status_.last_share = ShareDecisionName(ShareDecision::kNotSyncing);
    return true;
  }
  OnChange(change, private_window, excluded);
  return true;
}

ClipShareService::FakeView ClipShareService::TestRead() const {
  FakeView v;
  if (!fake_) return v;
  v.text = fake_->content.text;
  v.png = fake_->content.png;
  v.seq = fake_->seq;
  v.writes = fake_->writes;
  return v;
}
#endif

}  // namespace veyra::clipshare
