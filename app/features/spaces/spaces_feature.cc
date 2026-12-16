// "spaces" feature (WS-002, TAB-013; docs/bridge/spaces.md): registers the profile's prefs for spaces and tab
// tidying. The spaces themselves live in the windows (app/core/veyra_window_spaces.cc); the list syncs as the
// "spaces" collection (app/features/sync/collections/core/spaces_sync.h).
//   spaces.list      the list of spaces (space_list.h; "" = the implicit single space of a profile that never added
//                    one)
//   tabs.autoClose   "Close tabs not used for X days" (tab_tidy.h; "off" by default)

#include <string>

#include "app/features/feature.h"
#include "app/features/spaces/core/space_list.h"
#include "app/features/spaces/core/tab_tidy.h"
#include "app/services/prefs/prefs.h"

namespace veyra {
namespace {

class SpacesFeature : public Feature {
 public:
  std::string_view name() const override { return "spaces"; }

  void Start(FeatureHost& host) override {
    prefs::Prefs& prefs = host.Prefs();
    if (!prefs.IsRegistered(spaces::kListPref)) prefs.Register(spaces::kListPref, std::string());
    if (!prefs.IsRegistered(spaces::kAutoClosePref)) {
      prefs.Register(spaces::kAutoClosePref, std::string(spaces::kAutoCloseOff));
    }
  }
};

}  // namespace

VEYRA_REGISTER_FEATURE(SpacesFeature);

}  // namespace veyra
