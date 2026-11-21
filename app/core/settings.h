// Global CEF settings shared by the platform entry points.

#pragma once

#include "include/cef_app.h"

namespace veyra {

// Fills |settings| with Veyra's defaults (profile location, logging, ...).
void ConfigureCefSettings(CefSettings& settings);

}  // namespace veyra
