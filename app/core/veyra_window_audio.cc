// Tab audio indicator (TAB-005, a VeyraWindow part, kept out of
// veyra_window.cc): the speaker on a tab that plays sound, which mutes it.
//
// Where "audible" comes from. CEF 158 has no audible state for Chrome-style
// browsers: CefAudioHandler is Alloy-only (and captures the audio instead of
// playing it), and Chromium's WebContents::IsCurrentlyAudible is not
// exposed. Windows audio sessions cannot tell tabs apart: Chromium plays the
// sound of every tab through one audio service process. A DevTools session
// per tab (the isolated-world approach of the sleeping-tabs page check, with
// Runtime.addBinding reports) was tried and ruled out: an attached DevTools
// client makes Chromium ignore unresponsive renderers (no "page isn't
// responding" notice, SES-006; tests/reliability -Phases hung failed with
// it), and bindings only reach new documents with Runtime.enable, which
// pages can detect. So the renderer watches (app/core/tab_audio_renderer.cc):
//
//   - in every web frame's main world, from script-context creation (before
//     any page script; created at load start for documents without
//     scripts), native listeners for media events: capture phase on the
//     document, and on each audible element itself;
//   - they read paused / ended / muted / volume through the browser's own
//     getters captured at that point, so page code can neither see the
//     watch nor fake its result (only real playing, unmuted media counts);
//   - each frame sends tabs::kAudioMessage when it starts or stops playing
//     audible media. Event driven: no timers, no polling, nothing per tab
//     in the browser process besides a small set of frame ids.
//
// The browser keeps the frames' reports per tab (Tab::audio_reports). A
// document that goes away reports "silent" itself (pagehide, context
// release); a frame's report also goes when the frame detaches
// (OnFrameDetached: removed, moved to another process, back/forward cache),
// and all of them with a crashed renderer or when the tab sleeps. Not on
// load start: a new document can start playing before the browser sees its
// load start (seen in tests/memory), so that would drop a fresh report.
// The speaker stays kAudibleHoldMs after the sound stopped (one-shot timer,
// only while pending), like Chrome, so pausing briefly does not flicker.
// Muting does not change "audible": the sidebar shows the muted speaker for
// a muted tab whether or not it plays. Features hear about changes of the
// speaker or the mute state through Feature::OnTabAudioChanged (ambient
// sound ducking, AMB-008).
//
// Covers: TAB-005, AMB-008

#include <string>

#include "app/core/veyra_window.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {

bool VeyraWindow::IsTabAudible(int id) const {
  for (const auto& tab : tabs_) {
    if (tab->id == id) return tab->audible.shown();
  }
  return false;
}

// static
void VeyraWindow::OnAudioReport(CefRefPtr<CefBrowser> browser, const std::string& frame_id,
                                std::optional<bool> audible) {
  CEF_REQUIRE_UI_THREAD();
  // The tab may have moved to another window (TAB-002).
  for (VeyraWindow* w : LiveWindows()) {
    Tab* tab = w->FindTabByBrowser(browser);
    if (!tab) continue;
    if (tab->closing) return;
    if (!audible) {
      tab->audio_reports.Remove(frame_id);
    } else if (!tab->audio_reports.Set(frame_id, *audible)) {
      LOG(WARNING) << "Tab " << tab->id << " audio report refused";
      return;
    }
    w->UpdateAudible(tab);
    return;
  }
}

void VeyraWindow::OnFrameDetached(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame) {
  if (browser && frame) OnAudioReport(browser, frame->GetIdentifier().ToString(), std::nullopt);
}

void VeyraWindow::UpdateAudible(Tab* tab) {
  using Action = tabs::AudibleIndicator::Action;
  switch (tab->audible.SetPlaying(tab->audio_reports.playing())) {
    case Action::kNone:
      return;
    case Action::kChanged:
      VLOG(1) << "Tab " << tab->id << " audible";
      NotifyTabAudio(tab);
      PushState();
      return;
    case Action::kScheduleOff:
      CefPostDelayedTask(TID_UI,
                         base::BindOnce(&VeyraWindow::OnAudibleHoldEnded,
                                        CefRefPtr<VeyraWindow>(this), tab->id, tab->audible.seq()),
                         tabs::kAudibleHoldMs);
      return;
  }
}

void VeyraWindow::ResetTabAudio(Tab* tab) {
  tab->audio_reports.Clear();
  if (tab->audible.Reset()) {
    NotifyTabAudio(tab);
    PushState();
  }
}

void VeyraWindow::NotifyTabAudio(Tab* tab) {
  if (closing_ || tab->closing) return;
  const TabInfo info = MakeTabInfo(*tab);
  NotifyFeatures([&](Feature& f) { f.OnTabAudioChanged(info); });
}

void VeyraWindow::OnAudibleHoldEnded(int tab_id, int seq) {
  // The tab may have moved to another window meanwhile (TAB-002).
  for (VeyraWindow* w : LiveWindows()) {
    Tab* tab = w->FindTabById(tab_id);
    if (!tab) continue;
    if (tab->audible.OffTimerFired(seq)) {
      VLOG(1) << "Tab " << tab_id << " no longer audible";
      w->NotifyTabAudio(tab);
      w->PushState();
    }
    return;
  }
}

}  // namespace veyra
