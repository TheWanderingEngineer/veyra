// "search" feature: search engines, keywords and remote search suggestions
// of a profile (OMN-003, OMN-005, OMN-006, OMN-007, INC-005).
//
//  - Owns the search.* prefs (core/search_engines.h): the default engine,
//    custom engines, built-in keyword overrides and the two suggestion
//    switches. Applies the default engine's template and the engines'
//    keywords to the profile's windows (FeatureHost::SetSearchTemplate /
//    SetSearchKeywords); Enter in the address field resolves them in
//    app/core/url_input.h (authoritative, unit tested).
//  - Fetches remote suggestions for the sidebar (search.suggest) from the
//    browser process (suggest_fetcher.h): only when enabled for the window
//    kind, only for engines with a suggestion URL, never for URL-like text.
//  - Palette command "Manage search engines" (settings, #search-engines).
//
// Bridge: docs/bridge/search.md.

#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "app/features/feature.h"
#include "app/features/search/core/search_engines.h"
#include "app/features/search/suggest_fetcher.h"

namespace veyra {

class SearchFeature : public Feature {
 public:
  SearchFeature();
  ~SearchFeature() override;

  std::string_view name() const override { return "search"; }
  void Start(FeatureHost& host) override;
  void Shutdown() override;
  bool AllowCommandFromPage(std::string_view page_host, std::string_view cmd) const override;
  void HandleCommand(const BridgeRequest& request, BridgeCallback callback) override;
  std::vector<commands::CommandSpec> Commands() const override;
  bool RunCommand(std::string_view id, const TabInfo& active) override;

 private:
  std::vector<search::Engine> Engines() const;
  std::vector<search::Engine> CustomEngines() const;
  std::string DefaultId(const std::vector<search::Engine>& engines) const;
  // Pushes the default template and the keywords to the profile's windows.
  void Apply();
  void OnPrefChanged(const std::string& key);

  void GetEngines(BridgeCallback callback);
  void GetKeywords(BridgeCallback callback);
  void SetDefault(const BridgeRequest& request, BridgeCallback callback);
  void SetKeyword(const BridgeRequest& request, BridgeCallback callback);
  void AddOrUpdateEngine(const BridgeRequest& request, BridgeCallback callback, bool add);
  void RemoveEngine(const BridgeRequest& request, BridgeCallback callback);
  void SetSuggest(const BridgeRequest& request, BridgeCallback callback);
  void Suggest(const BridgeRequest& request, BridgeCallback callback);

  FeatureHost* host_ = nullptr;
  int observer_id_ = 0;
  search::SuggestFetcher fetcher_;
};

}  // namespace veyra
