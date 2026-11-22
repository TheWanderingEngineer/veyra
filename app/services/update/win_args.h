// Windows command-line quoting (the rules of CommandLineToArgvW and the MSVC
// runtime), used when the browser relaunches through the launcher and when
// the launcher starts the browser (UPD-001). Pure string logic, no CEF or
// Windows dependency (tests/unit/update_win_args_test.cc).

#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace veyra::update {

// One argument, quoted only when needed; backslashes before quotes doubled.
std::string QuoteWindowsArg(std::string_view arg);
// "exe" arg1 arg2 ... (the executable is always quoted).
std::string BuildWindowsCommandLine(std::string_view exe, const std::vector<std::string>& args);

// Switch helpers for "--name=value" / "--name" arguments.
bool HasSwitch(const std::vector<std::string>& args, std::string_view name);
std::string SwitchValue(const std::vector<std::string>& args, std::string_view name);
// |args| without any "--name" or "--name=..." for the given names.
std::vector<std::string> WithoutSwitches(const std::vector<std::string>& args,
                                         const std::vector<std::string_view>& names);

}  // namespace veyra::update
