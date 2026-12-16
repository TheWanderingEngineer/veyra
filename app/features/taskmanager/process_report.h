// Which renderer process runs a frame (the task manager, MEM-007). CEF has no API for a browser's process id, so the
// browser asks: a process message to every frame of a browser, each renderer answers with its own process id. Only
// while veyra://task-manager is open (it asks every 2 s): nothing is sent otherwise, and renderers keep no state.
//
// Browser side: the window code asks for tabs and sidebars (VeyraWindow::TaskManagerBrowsers); Veyra's other own
// pages (Quick Wheel, find bar, palette, ambient player, translation engine) register here while their browser
// lives. Every CefClient whose browsers register (and VeyraWindow) passes replies to HandleReply first.
// Renderer side: VeyraApp::OnProcessMessageReceived passes queries to HandleQuery.

#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "include/cef_browser.h"
#include "include/cef_process_message.h"

namespace veyra::process_report {

inline constexpr char kQueryMessage[] = "veyra-pid-query";
inline constexpr char kReplyMessage[] = "veyra-pid-reply";

// ---- Browser process, UI thread.

// One of Veyra's own pages that is not a tab or a sidebar ("Quick Wheel", "Find bar", ...).
void RegisterUiBrowser(CefRefPtr<CefBrowser> browser, const std::string& label);
void UnregisterUiBrowser(CefRefPtr<CefBrowser> browser);
struct UiBrowser {
  CefRefPtr<CefBrowser> browser;
  std::string label;
};
std::vector<UiBrowser> UiBrowsers();

// Sends a query to every frame of |browser| (at most 64). Returns how many were sent.
int Query(CefRefPtr<CefBrowser> browser);
// A reply from a renderer: records it and returns true; false for any other message.
bool HandleReply(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, CefRefPtr<CefProcessMessage> message);
// The process id the frame reported last (0: none yet).
int64_t PidOf(int browser_id, const std::string& frame_id);
// Called after every reply (the task manager finishing a snapshot); one listener, null to remove.
void SetReplyListener(std::function<void()> listener);
// Replies received since the process started (the listener compares counts).
uint64_t RepliesReceived();
// Forgets the frames of browsers that are not in |live_browser_ids|.
void Retain(const std::vector<int>& live_browser_ids);

// ---- Renderer process.

// Answers a query with this process's id: true if |message| was one.
bool HandleQuery(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, CefRefPtr<CefProcessMessage> message);

}  // namespace veyra::process_report
