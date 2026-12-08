#include "app/features/sync/collections/core/pinned_tabs_sync.h"

#include <map>
#include <utility>

#include "app/features/sync/collections/core/sync_util.h"

namespace veyra::sync {
namespace {

std::map<std::string, SharedGroupsModel*>& Registry() {
  static std::map<std::string, SharedGroupsModel*> registry;
  return registry;
}

}  // namespace

MirrorModelOptions PinnedTabsModelOptions() {
  MirrorModelOptions options;
  options.ns = "pt";
  options.pinned = true;
  return options;
}

std::string PinnedMirrorId(std::string_view id) {
  return id.empty() ? std::string() : kPinnedMirrorPrefix + std::string(id);
}

bool IsPinnedMirrorId(std::string_view mirror_id) {
  return mirror_id.size() > 1 && mirror_id.rfind(kPinnedMirrorPrefix, 0) == 0;
}

std::string PinnedTabId(std::string_view mirror_id) {
  return IsPinnedMirrorId(mirror_id) ? std::string(mirror_id.substr(1)) : std::string();
}

std::unique_ptr<CollectionAdapter> CreatePinnedTabsAdapter(std::function<SharedGroupsModel*()> find_model,
                                                           std::function<std::string()> sync_id) {
  return CreateMirrorModelAdapter("pinnedtabs", std::move(find_model), std::move(sync_id));
}

void RegisterPinnedTabsModel(const std::string& data_dir, SharedGroupsModel* model) { Registry()[data_dir] = model; }

void UnregisterPinnedTabsModel(const std::string& data_dir, SharedGroupsModel* model) {
  auto it = Registry().find(data_dir);
  if (it != Registry().end() && it->second == model) Registry().erase(it);
}

SharedGroupsModel* FindPinnedTabsModel(const std::string& data_dir) {
  auto it = Registry().find(data_dir);
  return it == Registry().end() ? nullptr : it->second;
}

}  // namespace veyra::sync
