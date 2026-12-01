// What --veyra-basics-test (app/core/basics_selftest.cc) observes in the
// page handlers of app/core/veyra_window_page.cc. Only filled while the
// test runs (UI thread).

#pragma once

#include <string>
#include <vector>

namespace veyra {

struct BasicsTestHooks {
  bool active = false;  // --veyra-basics-test is running.
  // Context menus: the next menu is recorded (after Veyra's adjustments)
  // and, instead of being shown, runs |menu_command| (> 0) or is cancelled
  // (-1). 0: shown natively (screenshots).
  int menu_command = -1;
  int menu_delay_ms = 0;            // Pick the item this much later.
  std::string raw_menu;             // The same, before Veyra's changes.
  int menus_seen = 0;
  std::string last_menu;            // One "id|label|flags" line per item.
  int last_menu_flags = 0;          // CefContextMenuParams::GetTypeFlags.
  std::string last_misspelled;      // GetMisspelledWord.
  std::vector<std::string> last_suggestions;
  bool last_spellcheck_enabled = false;
  int veyra_commands_run = 0;       // Veyra's own items handled.
  // Links opened in a special way.
  std::vector<std::string> routed;  // "<target>|<url>" per routed link.
  // Alloy-tab media items (media_commands.h): the script's report per Loop /
  // Show Controls / Picture in Picture, "copy-image=ok|failed".
  std::vector<std::string> media_reports;
  // JavaScript dialogs.
  int js_dialogs = 0;               // OnJSDialog calls.
  int js_dialogs_suppressed = 0;
  bool auto_answer_dialogs = false;  // Answer "OK" without showing them.
  std::string last_dialog_origin;
  int before_unload_dialogs = 0;
  bool auto_leave_unload = false;   // Answer beforeunload with "Leave".
  int dialogs_closed = 0;
  // File chooser / save dialogs (never shown): cancelled, or answered with
  // |file_dialog_answer| (a full path) when that is set.
  std::vector<std::string> file_dialogs;  // "<mode>|<default path>".
  std::string file_dialog_answer;
  // Permission prompts (OnShowPermissionPrompt), answered "deny" without a
  // bubble, so no notification is ever shown.
  std::vector<std::string> permission_prompts;  // "<origin>|<permissions>".
  // Drags that entered the sidebar.
  int sidebar_drag_enters = 0;
  // Browsers Chromium opened on its own and veyra_app.cc adopted as tabs
  // (each one was a Chrome window flashing up).
  int stray_adoptions = 0;
};

BasicsTestHooks& BasicsTest();

}  // namespace veyra
