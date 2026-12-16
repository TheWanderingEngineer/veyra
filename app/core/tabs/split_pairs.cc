#include "app/core/tabs/split_pairs.h"

#include <algorithm>
#include <map>

namespace veyra::tabs {

const SplitPair* SplitPairs::Find(int tab) const {
  if (tab == 0) return nullptr;
  for (const SplitPair& p : pairs_) {
    if (p.Has(tab)) return &p;
  }
  return nullptr;
}

SplitPair* SplitPairs::MutableFind(int tab) {
  return const_cast<SplitPair*>(static_cast<const SplitPairs*>(this)->Find(tab));
}

int SplitPairs::PartnerOf(int tab) const {
  const SplitPair* p = Find(tab);
  return p ? p->Other(tab) : 0;
}

bool SplitPairs::Add(int first, int second, int ratio, bool vertical) {
  if (first == 0 || second == 0 || first == second) return false;
  Remove(first);
  Remove(second);
  pairs_.push_back(SplitPair{first, second, std::clamp(ratio, 0, 1000), vertical});
  return true;
}

bool SplitPairs::Remove(int tab) {
  const auto it = std::find_if(pairs_.begin(), pairs_.end(), [tab](const SplitPair& p) { return p.Has(tab); });
  if (it == pairs_.end()) return false;
  pairs_.erase(it);
  return true;
}

bool SplitPairs::Swap(int tab) {
  SplitPair* p = MutableFind(tab);
  if (!p) return false;
  std::swap(p->first, p->second);
  p->ratio = 1000 - p->ratio;  // Each pane keeps its size.
  return true;
}

bool SplitPairs::SetRatio(int tab, int ratio) {
  SplitPair* p = MutableFind(tab);
  if (!p) return false;
  ratio = std::clamp(ratio, 0, 1000);
  if (p->ratio == ratio) return false;
  p->ratio = ratio;
  return true;
}

bool SplitPairs::SetVertical(int tab, bool vertical) {
  SplitPair* p = MutableFind(tab);
  if (!p || p->vertical == vertical) return false;
  p->vertical = vertical;
  return true;
}

bool SplitPairs::Normalize(TabStripModel& strip, int anchor, std::vector<int>* ended,
                           const std::function<bool(const SplitPair&)>& kept) {
  bool changed = false;
  auto end_pair = [&](size_t i) {
    if (ended) {
      ended->push_back(pairs_[i].first);
      ended->push_back(pairs_[i].second);
    }
    pairs_.erase(pairs_.begin() + static_cast<std::ptrdiff_t>(i));
    changed = true;
  };
  // Two passes: putting one pair back together never pulls another apart
  // (a tab is only ever inserted next to its own partner), but a second look
  // costs nothing and keeps the invariant certain.
  for (int pass = 0; pass < 2; ++pass) {
    for (size_t i = 0; i < pairs_.size();) {
      SplitPair& p = pairs_[i];
      const TabEntry* a = strip.Find(p.first);
      const TabEntry* b = strip.Find(p.second);
      if (!a && !b && kept && kept(p)) {
        ++i;
        continue;
      }
      if (!a || !b || a->pinned || b->pinned) {
        end_pair(i);
        continue;
      }
      const int ia = strip.IndexOf(p.first);
      const int ib = strip.IndexOf(p.second);
      if (a->group == b->group && ib == ia + 1) {
        ++i;
        continue;
      }
      if (a->group == b->group && ib == ia - 1) {
        // One row dragged above the other: the panes swap sides.
        std::swap(p.first, p.second);
        p.ratio = 1000 - p.ratio;
        changed = true;
        ++i;
        continue;
      }
      // Pulled apart: the tab the user moved keeps its new place and the
      // other one joins it on its own side.
      const bool second_moved = anchor != 0 && anchor == p.second;
      const int keep = second_moved ? p.second : p.first;
      const int move = second_moved ? p.first : p.second;
      const int group = strip.Find(keep)->group;
      int at = strip.IndexOf(keep);
      if (strip.IndexOf(move) < at) --at;  // |keep|'s index once |move| is out.
      strip.Move(move, second_moved ? at : at + 1, group);
      changed = true;
      const TabEntry* na = strip.Find(p.first);
      const TabEntry* nb = strip.Find(p.second);
      if (!na || !nb || na->group != nb->group || strip.IndexOf(p.second) != strip.IndexOf(p.first) + 1) {
        end_pair(i);  // Could not be put back (a group boundary in the way).
        continue;
      }
      ++i;
    }
  }
  return changed;
}

int SplitPairs::SavedNumber(const TabStripModel& strip, int tab) const {
  return SavedNumber(std::vector<const TabStripModel*>{&strip}, tab);
}

int SplitPairs::SavedNumber(const std::vector<const TabStripModel*>& strips, int tab) const {
  const SplitPair* mine = Find(tab);
  if (!mine) return 0;
  // A tab's place in the strips one after the other (-1: in none).
  auto position = [&](int id) {
    int offset = 0;
    for (const TabStripModel* s : strips) {
      if (!s) continue;
      const int i = s->IndexOf(id);
      if (i >= 0) return offset + i;
      offset += s->count();
    }
    return -1;
  };
  const int at = position(mine->first);
  if (at < 0) return 0;
  int number = 1;
  for (const SplitPair& p : pairs_) {
    const int i = position(p.first);
    if (&p != mine && i >= 0 && i < at) ++number;
  }
  return number;
}

void SplitPairs::Restore(const std::vector<SavedTab>& tabs) {
  std::map<int, std::vector<const SavedTab*>> by_number;
  for (const SavedTab& t : tabs) {
    if (t.number > 0 && t.tab_id != 0) by_number[t.number].push_back(&t);
  }
  for (const auto& [number, members] : by_number) {
    if (members.size() != 2) continue;
    Add(members[0]->tab_id, members[1]->tab_id, members[0]->ratio, members[0]->vertical);
  }
}

}  // namespace veyra::tabs
