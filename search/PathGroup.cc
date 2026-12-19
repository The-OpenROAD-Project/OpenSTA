// OpenSTA, Static Timing Analyzer
// Copyright (c) 2026, Parallax Software, Inc.
// 
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
// 
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
// 
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.
// 
// The origin of this software must not be misrepresented; you must not
// claim that you wrote the original software.
// 
// Altered source versions must be plainly marked as such, and must not be
// misrepresented as being the original software.
// 
// This notice may not be removed or altered from any source distribution.

#include "PathGroup.hh"

#include <algorithm>
#include <limits>
#include <map>
#include <set>
#include <utility>

#include "ContainerHelpers.hh"
#include "Debug.hh"
#include "DispatchQueue.hh"
#include "ExceptionPath.hh"
#include "Fuzzy.hh"
#include "Graph.hh"
#include "MinMax.hh"
#include "Mode.hh"
#include "Mutex.hh"
#include "Path.hh"
#include "PathEnd.hh"
#include "PathEnum.hh"
#include "Scene.hh"
#include "Sdc.hh"
#include "Search.hh"
#include "Stats.hh"
#include "StringUtil.hh"
#include "Tag.hh"
#include "VisitPathEnds.hh"

namespace sta {

// ---- OpenROAD fork: precomputed PathGroup sort keys (begin) ----
struct PathEndSortKey
{
  PathEnd *path_end;
  Delay key;
  bool unconstrained;
};

static void
sortPathEnds(PathEndSeq &path_ends,
             bool cmp_slack,
             const StaState *sta)
{
  if (path_ends.size() > 1) {
    std::vector<PathEndSortKey> keyed;
    keyed.reserve(path_ends.size());
    for (PathEnd *path_end : path_ends) {
      bool unconstrained = path_end->isUnconstrained();
      Delay key = (!cmp_slack || unconstrained)
                      ? path_end->dataArrivalTime(sta)
                      : path_end->slack(sta);
      keyed.push_back({.path_end = path_end,
                       .key = key,
                       .unconstrained = unconstrained});
    }
    std::ranges::stable_sort(
        keyed,
        [cmp_slack, sta](const PathEndSortKey &a, const PathEndSortKey &b) {
          bool result;
          if (a.unconstrained != b.unconstrained)
            result = PathEnd::less(a.path_end, b.path_end, cmp_slack, sta);
          else if (cmp_slack && !a.unconstrained
                   && delayZero(a.key, sta) && delayZero(b.key, sta)
                   && a.path_end->isLatchCheck()
                   && b.path_end->isLatchCheck())
            result = PathEnd::less(a.path_end, b.path_end, true, sta);
          else {
            int cmp;
            if (!cmp_slack || a.unconstrained) {
              if (delayEqual(a.key, b.key, sta))
                cmp = 0;
              else if (delayLess(a.key, b.key, a.path_end->minMax(sta), sta))
                cmp = 1;
              else
                cmp = -1;
            }
            else if (delayEqual(a.key, b.key, sta))
              cmp = 0;
            else if (delayLess(a.key, b.key, sta))
              cmp = -1;
            else
              cmp = 1;
            if (cmp == 0) {
              const Path *path1 = a.path_end->path();
              const Path *path2 = b.path_end->path();
              cmp = Path::cmpPinTrClk(path1, path2, sta);
              if (cmp == 0) {
                const Path *clk_path1 = a.path_end->targetClkPath();
                const Path *clk_path2 = b.path_end->targetClkPath();
                cmp = Path::cmpPinTrClk(clk_path1, clk_path2, sta);
                if (cmp == 0) {
                  cmp = Path::cmpAll(path1, path2, sta);
                  if (cmp == 0)
                    cmp = Path::cmpAll(clk_path1, clk_path2, sta);
                }
              }
            }
            result = cmp < 0;
          }
          return result;
        });
    for (size_t i = 0; i < keyed.size(); ++i)
      path_ends[i] = keyed[i].path_end;
  }
}
// ---- OpenROAD fork: precomputed PathGroup sort keys (end) ----

size_t PathGroup::group_path_count_max = std::numeric_limits<int>::max();

PathGroup *
PathGroup::makePathGroupSlack(std::string_view name,
                              size_t group_path_count,
                              size_t endpoint_path_count,
                              bool unique_pins,
                              bool unique_edges,
                              float slack_min,
                              float slack_max,
                              const StaState *sta)
{
  return new PathGroup(name, group_path_count, endpoint_path_count,
                       unique_pins, unique_edges, slack_min, slack_max,
                       true, MinMax::min(), sta);
}

PathGroup *
PathGroup::makePathGroupArrival(std::string_view name,
                                size_t group_path_count,
                                size_t endpoint_path_count,
                                bool unique_pins,
                                bool unique_edges,
                                const MinMax *min_max,
                                const StaState *sta)
{
  return new PathGroup(name, group_path_count, endpoint_path_count,
                       unique_pins, unique_edges, 0.0, 0.0,
                       false, min_max, sta);
}

PathGroup::PathGroup(std::string_view name,
                     size_t group_path_count,
                     size_t endpoint_path_count,
                     bool unique_pins,
                     bool unique_edges,
                     float slack_min,
                     float slack_max,
                     bool cmp_slack,
                     const MinMax *min_max,
                     const StaState *sta) :
  name_(name),
  group_path_count_(group_path_count),
  endpoint_path_count_(endpoint_path_count),
  unique_pins_(unique_pins),
  unique_edges_(unique_edges),
  slack_min_(slack_min),
  slack_max_(slack_max),
  min_max_(min_max),
  cmp_slack_(cmp_slack),
  threshold_(min_max->initValue()),
  sta_(sta)
{
}

PathGroup::~PathGroup()
{
  deleteContents(path_ends_);
}

bool
PathGroup::saveable(PathEnd *path_end)
{
  // OpenROAD fork: Relaxed atomic threshold skips the lock on fast rejects.
  float threshold = threshold_.load(std::memory_order_relaxed);
  if (cmp_slack_) {
    // Crpr increases the slack, so check the slack
    // without crpr first because it is expensive to find.
    Slack slack_no_crpr = path_end->slackNoCrpr(sta_);
    if (!delayIsInitValue(slack_no_crpr, min_max_)
        && delayLessEqual(slack_no_crpr, threshold, sta_)
        && delayLessEqual(slack_no_crpr, slack_max_, sta_)) {
      // Now check with crpr.
      Slack slack = path_end->slack(sta_);
      return delayLessEqual(slack, threshold, sta_)
        && delayLessEqual(slack, slack_max_, sta_)
        && delayGreaterEqual(slack, slack_min_, sta_);
    }
  }
  else {
    const Arrival &arrival = path_end->dataArrivalTime(sta_);
    return !delayIsInitValue(arrival, min_max_)
      && delayGreaterEqual(arrival, threshold, min_max_, sta_);
  }
  return false;
}

// endpoint_path_count > 1 with slack_min requires
// saving endpoints with slack > slack_min so that
// path enumeration can find them. Use the path end
// with the min(max) delay to prune ends that cannot
// onion peel down to slack_min.
bool
PathGroup::enumMinSlackUnderMin(PathEnd *path_end)
{
  if (cmp_slack_
      && endpoint_path_count_ > 1
      && slack_min_ > -INF) {
    const Path *path = path_end->path();
    const Tag *tag = path->tag(sta_);
    VertexPathIterator other_iter(path->vertex(sta_),
                                  path->scene(sta_),
                                  path->tgtClkMinMax(sta_),
                                  path->transition(sta_), sta_);
    while (other_iter.hasNext()) {
      Path *other = other_iter.next();
      if (Tag::matchCrpr(other->tag(sta_), tag)) {
        PathEnd *end_min = path_end->copy();
        end_min->setPath(other);
        float slack = delayAsFloat(end_min->slackNoCrpr(sta_));
        bool slack_under = fuzzyGreater(slack, slack_min_);
        delete end_min;
        if (slack_under)
          return true;
      }
    }
  }
  return false;
}

void
PathGroup::insert(PathEnd *path_end)
{
  LockGuard lock(lock_);
  path_ends_.push_back(path_end);
   path_end->setPathGroup(this);
  if (group_path_count_ != group_path_count_max
      && path_ends_.size() > group_path_count_ * 2)
    prune();
}

void
PathGroup::prune()
{
  sort();
  VertexPathCountMap path_counts;
  size_t end_count = 0;
  for (PathEnd *path_end : path_ends_) {
    Vertex *vertex = path_end->vertex(sta_);
    // Squish up to endpoint_path_count path ends per vertex
    // up to the front of path_ends_.
    if (end_count < group_path_count_
        && path_counts[vertex] < endpoint_path_count_) {
      path_ends_[end_count++] = path_end;
      path_counts[vertex]++;
    }
    else
      delete path_end;
  }
  path_ends_.resize(end_count);

  // Set a threshold to the bottom of the sorted list that future
  // inserts need to beat.
  if (end_count > 0) {
    PathEnd *last_end = path_ends_[end_count - 1];
    float threshold = cmp_slack_ ? delayAsFloat(last_end->slack(sta_))
                                 : delayAsFloat(last_end->dataArrivalTime(sta_));
    threshold_.store(threshold, std::memory_order_relaxed);
  }
}

void
PathGroup::pushEnds(PathEndSeq &path_ends)
{
  ensureSortedMaxPaths();
  for (PathEnd *path_end : path_ends_)
    path_ends.push_back(path_end);
}

void
PathGroup::ensureSortedMaxPaths()
{
  if (path_ends_.size() > group_path_count_)
    prune();
  else
    sort();
}

void
PathGroup::sort()
{
  sortPathEnds(path_ends_, cmp_slack_, sta_);
}

void
PathGroup::clear()
{
  threshold_.store(min_max_->initValue(), std::memory_order_relaxed);
  LockGuard lock(lock_);
  path_ends_.clear();
}

////////////////////////////////////////////////////////////////

PathGroups::PathGroups(size_t group_path_count,
                       size_t endpoint_path_count,
                       bool unique_pins,
                       bool unique_edges,
                       float slack_min,
                       float slack_max,
                       StringSeq &group_names,
                       bool setup,
                       bool hold,
                       bool recovery,
                       bool removal,
                       bool clk_gating_setup,
                       bool clk_gating_hold,
                       bool unconstrained,
                       const Mode *mode) :
  StaState(mode->sta()),
  mode_(mode),
  group_path_count_(group_path_count),
  endpoint_path_count_(endpoint_path_count),
  unique_pins_(unique_pins),
  unique_edges_(unique_edges),
  slack_min_(slack_min),
  slack_max_(slack_max)
{
  StringSet groups;
  for (std::string &group_name : group_names)
    groups.insert(group_name);

  makeGroups(group_path_count, endpoint_path_count, unique_pins, unique_edges,
             slack_min, slack_max, groups,
             setup, recovery, clk_gating_setup, unconstrained,
             MinMax::max());
  makeGroups(group_path_count, endpoint_path_count, unique_pins, unique_edges,
             slack_min, slack_max, groups,
             hold, removal, clk_gating_hold, unconstrained,
             MinMax::min());
}

void
PathGroups::makeGroups(size_t group_path_count,
                       size_t endpoint_path_count,
                       bool unique_pins,
                       bool unique_edges,
                       float slack_min,
                       float slack_max,
                       StringSet &group_names,
                       bool setup_hold,
                       bool async,
                       bool gated_clk,
                       bool unconstrained,
                       const MinMax *min_max)
{
  size_t mm_index = min_max->index();
  if (setup_hold) {
    const Sdc *sdc = mode_->sdc();
    for (const auto& [name, group] : sdc->groupPaths()) {
      if (reportGroup(name, group_names)) {
        PathGroup *group = PathGroup::makePathGroupSlack(name,
                                                         group_path_count,
                                                         endpoint_path_count,
                                                         unique_pins,
                                                         unique_edges,
                                                         slack_min, slack_max,
                                                         this);
        named_map_[mm_index][name] = group;
      }
    }

    for (Clock *clk : sdc->clocks()) {
      const std::string &clk_name = clk->name();
      if (reportGroup(clk_name, group_names)) {
        PathGroup *group = PathGroup::makePathGroupSlack(clk_name,
                                                         group_path_count,
                                                         endpoint_path_count,
                                                         unique_pins,
                                                         unique_edges,
                                                         slack_min, slack_max,
                                                         this);
        clk_map_[mm_index][clk] = group;
      }
    }
  }

  if (setup_hold
      && reportGroup(std::string(path_delay_group_name_), group_names))
    path_delay_[mm_index] = PathGroup::makePathGroupSlack(path_delay_group_name_,
                                                          group_path_count,
                                                          endpoint_path_count,
                                                          unique_pins,
                                                          unique_edges,
                                                          slack_min, slack_max,
                                                          this);
  else
    path_delay_[mm_index] = nullptr;

  if (gated_clk
      && reportGroup(std::string(gated_clk_group_name_), group_names))
    gated_clk_[mm_index] = PathGroup::makePathGroupSlack(gated_clk_group_name_,
                                                         group_path_count,
                                                         endpoint_path_count,
                                                         unique_pins,
                                                         unique_edges,
                                                         slack_min, slack_max,
                                                         this);
  else
    gated_clk_[mm_index] = nullptr;

  if (async
      && reportGroup(std::string(async_group_name_), group_names))
    async_[mm_index] = PathGroup::makePathGroupSlack(async_group_name_,
                                                     group_path_count,
                                                     endpoint_path_count,
                                                     unique_pins,
                                                     unique_edges,
                                                     slack_min, slack_max,
                                                     this);
  else
    async_[mm_index] = nullptr;

  if (unconstrained
      && reportGroup(std::string(unconstrained_group_name_), group_names))
    unconstrained_[mm_index] =
      PathGroup::makePathGroupArrival(unconstrained_group_name_,
                                      group_path_count, endpoint_path_count,
                                      unique_pins, unique_edges, min_max, this);
  else
    unconstrained_[mm_index] = nullptr;
}

PathGroups::~PathGroups()
{
  for (size_t mm_index : MinMax::rangeIndex()) {
    deleteContents(named_map_[mm_index]);
    deleteContents(clk_map_[mm_index]);
    delete path_delay_[mm_index];
    delete gated_clk_[mm_index];
    delete async_[mm_index];
    delete unconstrained_[mm_index];
  }
}

PathGroup *
PathGroups::findPathGroup(const std::string &name,
                          const MinMax *min_max) const
{
  auto itr = named_map_[min_max->index()].find(name);
  if (itr != named_map_[min_max->index()].end())
    return itr->second;
  else
    return nullptr;
}

PathGroup *
PathGroups::findPathGroup(const Clock *clock,
                          const MinMax *min_max) const
{
  auto itr = clk_map_[min_max->index()].find(clock);
  if (itr != clk_map_[min_max->index()].end())
    return itr->second;
  else
    return nullptr;
}

bool
PathGroups::reportGroup(const std::string &group_name,
                        StringSet &group_names) const
{
  return group_names.empty()
    || group_names.contains(group_name);
}

PathGroupSeq
PathGroups::pathGroups(const PathEnd *path_end) const
{
  PathGroupSeq path_groups;
  PathGroup *path_group = nullptr;
  ExceptionPathSeq group_paths = search_->groupPathsTo(path_end);
  const MinMax *min_max = path_end->minMax(this);
  size_t mm_index =  min_max->index();
  if (path_end->isUnconstrained())
    path_group = unconstrained_[mm_index];
  // GroupPaths have precedence.
  else if (!group_paths.empty()) {
    for (ExceptionPath *group_path : group_paths) {
      if (group_path->isDefault()) {
        if (path_delay_[mm_index])
          path_groups.push_back(path_delay_[mm_index]);
      }
      else {
        std::string group_name(group_path->name());
        PathGroup *group = findPathGroup(group_name, min_max);
        if (group)
          path_groups.push_back(group);
      }
    }
  }
  else if (path_end->isCheck() || path_end->isLatchCheck()) {
    const TimingRole *check_role = path_end->checkRole(this);
    const Clock *tgt_clk = path_end->targetClk(this);
    if (check_role == TimingRole::removal()
        || check_role == TimingRole::recovery())
      path_group = async_[mm_index];
    else
      path_group = findPathGroup(tgt_clk, min_max);
  }
  else if (path_end->isOutputDelay()
      || path_end->isDataCheck())
    path_group = findPathGroup(path_end->targetClk(this), min_max);
  else if (path_end->isGatedClock())
    path_group = gated_clk_[mm_index];
  else if (path_end->isPathDelay()) {
    // Path delays that end at timing checks are part of the target clk group
    // unless -ignore_clock_latency is true.
    PathDelay *path_delay = path_end->pathDelay();
    const Clock *tgt_clk = path_end->targetClk(this);
    if (tgt_clk
        && !path_delay->ignoreClkLatency())
      path_group = findPathGroup(tgt_clk, min_max);
    else
      path_group = path_delay_[mm_index];
  }
  if (path_group)
    path_groups.push_back(path_group);
  return path_groups;
}

// Mirrors PathGroups::pathGroup.
bool
PathGroups::inPathGroupNamed(const PathEnd *path_end,
                             std::string_view path_group_name,
                             const StaState *sta)
{
  const Search *search = sta->search();
  ExceptionPathSeq group_paths = search->groupPathsTo(path_end);
  if (path_end->isUnconstrained())
    return path_group_name == unconstrained_group_name_;
  else if (!group_paths.empty()) {
    // GroupPaths have precedence.
    for (ExceptionPath *group_path : group_paths) {
      std::string_view group_name = group_path->isDefault()
        ? path_delay_group_name_
        : group_path->name();
      if (path_group_name == group_name)
        return true;;
    }
  }
  else if (path_end->isCheck() || path_end->isLatchCheck()) {
    const TimingRole *check_role = path_end->checkRole(sta);
    const Clock *tgt_clk = path_end->targetClk(sta);
    if (check_role == TimingRole::removal()
        || check_role == TimingRole::recovery())
      return path_group_name == async_group_name_;
    else
      return path_group_name == tgt_clk->name();
  }
  else if (path_end->isOutputDelay()
           || path_end->isDataCheck()) {
    const Clock *tgt_clk = path_end->targetClk(sta);
    if (tgt_clk)
      return path_group_name == tgt_clk->name();
  }
  else if (path_end->isGatedClock())
    return path_group_name == gated_clk_group_name_;
  else if (path_end->isPathDelay()) {
    // Path delays that end at timing checks are part of the target clk group
    // unless -ignore_clock_latency is true.
    PathDelay *path_delay = path_end->pathDelay();
    const Clock *tgt_clk = path_end->targetClk(sta);
    if (tgt_clk
        && !path_delay->ignoreClkLatency())
      return path_group_name == tgt_clk->name();
    else
      return path_group_name == path_delay_group_name_;
  }
  return false;
}

GroupPath *
PathGroups::groupPathTo(const PathEnd *path_end,
                        const StaState *sta)
{
  const Path *path = path_end->path();
  const Pin *pin = path->pin(sta);
  ExceptionPath *exception = 
    sta->search()->exceptionTo(ExceptionPathType::group_path, path,
                               pin, path->transition(sta),
                               path_end->targetClkEdge(sta),
                               path->minMax(sta), false, false,
                               path->sdc(sta));
  return dynamic_cast<GroupPath*>(exception);
}

// OpenROAD fork: Return non-empty group count to skip a redundant sort.
size_t
PathGroups::pushEnds(PathEndSeq &path_ends)
{
  size_t group_count = 0;
  auto push_group = [&](PathGroup *group) {
    if (group) {
      size_t before = path_ends.size();
      group->pushEnds(path_ends);
      if (path_ends.size() > before)
        group_count++;
    }
  };
  for (const MinMax *min_max : MinMax::range()) {
    size_t mm_index = min_max->index();
    for (std::string &group_name : pathGroupNames())
      push_group(findPathGroup(group_name, min_max));
    push_group(async_[mm_index]);
    push_group(gated_clk_[mm_index]);
    push_group(path_delay_[mm_index]);
    const Sdc *sdc = mode_->sdc();
    ClockSeq clks = sdc->sortedClocks();
    for (Clock *clk : clks)
      push_group(findPathGroup(clk, min_max));
  }
  return group_count;
}

StringSeq
PathGroups::pathGroupNames()
{
  std::set<std::string> group_names1;
  const Sdc *sdc = mode_->sdc();
  for (const auto& [name, group] : sdc->groupPaths())
    group_names1.insert(name);
  StringSeq group_names2;
  for (const std::string &name : group_names1)
    group_names2.push_back(name);
  sort(group_names2);
  return group_names2;
}


void
PathGroups::pushUnconstrainedPathEnds(PathEndSeq &path_ends,
                                      const MinMaxAll *min_max)
{
  std::set<PathGroup *> groups;
  for (const MinMax *mm : min_max->range()) {
    size_t mm_index =  mm->index();
    PathGroup *group = unconstrained_[mm_index];
    if (group
        // For multiple scene path APs use the same group.
        // Only report it once.
        && !groups.contains(group)) {
      group->pushEnds(path_ends);
      groups.insert(group);
    }
  }
}

////////////////////////////////////////////////////////////////

using PathGroupEndMap = std::map<PathGroup*, PathEnd*>;
using PathGroupEndsMap = std::map<PathGroup*, PathEndSeq*>;
using PathEndNoCrprSet = std::set<PathEnd*, PathEndNoCrprLess>;

static bool
exceptionToEmpty(ExceptionTo *to);

void
PathGroups::makePathEnds(ExceptionTo *to,
                         const SceneSeq &scenes,
                         const MinMaxAll *min_max,
                         bool sort_by_slack,
                         bool unconstrained_paths,
                         // Return value.
                         PathEndSeq &path_ends)
{
  Stats stats(debug_, report_);
  makeGroupPathEnds(to, group_path_count_, endpoint_path_count_,
                    unique_pins_, unique_edges_, scenes, min_max);

  size_t initial_size = path_ends.size();
  size_t group_count = pushEnds(path_ends);
  if (sort_by_slack && (initial_size > 0 || group_count > 1))
    sortPathEnds(path_ends, true, this);

  if (unconstrained_paths
      && path_ends.empty())
    // No constrained paths, so report unconstrained paths.
    pushUnconstrainedPathEnds(path_ends, min_max);

  stats.report("Make path ends");
}

////////////////////////////////////////////////////////////////

// Visit each path end for a vertex and add the worst one in each
// path group to the group.
class MakePathEnds1 : public PathEndVisitor
{
public:
  MakePathEnds1(PathGroups *path_groups);
  MakePathEnds1(const MakePathEnds1&) = default;
  PathEndVisitor *copy() const override;
  void visit(PathEnd *path_end) override;
  void vertexEnd(Vertex *vertex) override;

private:
  void visitPathEnd(PathEnd *path_end,
                    PathGroup *group);

  PathGroups *path_groups_;
  PathGroupEndMap ends_;
  PathEndLess less_;
};

MakePathEnds1::MakePathEnds1(PathGroups *path_groups) :
  path_groups_(path_groups),
  less_(true, path_groups)
{
}

PathEndVisitor *
MakePathEnds1::copy() const
{
  return new MakePathEnds1(*this);
}

void
MakePathEnds1::visit(PathEnd *path_end)
{
  for (PathGroup *group : path_groups_->pathGroups(path_end))
    visitPathEnd(path_end, group);
}

void
MakePathEnds1::visitPathEnd(PathEnd *path_end,
                            PathGroup *group)
{
  if (group->saveable(path_end)) {
    // Only keep the path end with the smallest slack/latest arrival.
    PathEnd *worst_end = findKey(ends_, group);
    if (worst_end) {
      if (less_(path_end, worst_end)) {
        ends_[group] = path_end->copy();
        delete worst_end;
      }
    }
    else
      ends_[group] = path_end->copy();
  }
}

// Save the worst end for each path group.
void
MakePathEnds1::vertexEnd(Vertex *)
{
  for (auto [group, end] : ends_) {
    // visitPathEnd already confirmed slack is saveable.
    if (end) {
      group->insert(end);
      // Clear ends_ for next vertex.
      ends_[group] = nullptr;
    }
  }
}

////////////////////////////////////////////////////////////////

// Visit each path end and add it to the corresponding path group.
// After collecting the ends do parallel path enumeration to find the
// path ends for the group.
class MakePathEndsAll : public PathEndVisitor
{
public:
  MakePathEndsAll(size_t endpoint_path_count,
                  PathGroups *path_groups);
  MakePathEndsAll(const MakePathEndsAll&) = default;
  ~MakePathEndsAll() override;
  PathEndVisitor *copy() const override;
  void visit(PathEnd *path_end) override;
  void vertexEnd(Vertex *vertex) override;

private:
  void visitPathEnd(PathEnd *path_end,
                    PathGroup *group);

  size_t endpoint_path_count_;
  PathGroups *path_groups_;
  const StaState *sta_;
  PathGroupEndsMap ends_;
  PathEndSlackLess less_;
  PathEndNoCrprLess path_no_crpr_less_;
};

MakePathEndsAll::MakePathEndsAll(size_t endpoint_path_count,
                                 PathGroups *path_groups) :
  endpoint_path_count_(endpoint_path_count),
  path_groups_(path_groups),
  sta_(path_groups),
  less_(true, path_groups),
  path_no_crpr_less_(path_groups)
{
}


PathEndVisitor *
MakePathEndsAll::copy() const
{
  return new MakePathEndsAll(*this);
}

MakePathEndsAll::~MakePathEndsAll()
{
  deleteContents(ends_);
}

void
MakePathEndsAll::visit(PathEnd *path_end)
{
  for (PathGroup *group : path_groups_->pathGroups(path_end))
    visitPathEnd(path_end, group);
}

void
MakePathEndsAll::visitPathEnd(PathEnd *path_end,
                              PathGroup *group)
{
  PathEndSeq *ends = findKey(ends_, group);
  if (ends == nullptr) {
    ends = new PathEndSeq;
    ends_[group] = ends;
  }
  ends->push_back(path_end->copy());
}

void
MakePathEndsAll::vertexEnd(Vertex *)
{
  Debug *debug = sta_->debug();
  for (auto [group, ends] : ends_) {
    if (ends) {
      sort(ends, less_);
      PathEndNoCrprSet unique_ends(path_no_crpr_less_);
      auto end_iter = ends->begin();
      size_t n = 0;
      while (end_iter != ends->end()
             && n < endpoint_path_count_) {
        PathEnd *path_end = *end_iter++;
        // Only save the worst path end for each crpr tag.
        // PathEnum will peel the others.
        if (!unique_ends.contains(path_end)) {
          debugPrint(debug, "path_group", 2, "insert {} {} {} {}",
                     path_end->vertex(sta_)->to_string(sta_),
                     path_end->typeName(),
                     path_end->transition(sta_)->shortName(),
                     path_end->path()->tag(sta_)->index());
          // Give the group a copy of the path end because
          // it may delete it during pruning.
          if (group->saveable(path_end)
              || group->enumMinSlackUnderMin(path_end)) {
            group->insert(path_end->copy());
            unique_ends.insert(path_end);
            n++;
          }
        }
        else
          debugPrint(debug, "path_group", 3, "prune {} {} {} {}",
                     path_end->vertex(sta_)->to_string(sta_),
                     path_end->typeName(),
                     path_end->transition(sta_)->shortName(),
                     path_end->path()->tag(sta_)->index());
      }
      // Clear ends for next vertex.
      deleteContents(*ends);
    }
  }
}

////////////////////////////////////////////////////////////////

void
PathGroups::makeGroupPathEnds(ExceptionTo *to,
                              size_t group_path_count,
                              size_t endpoint_path_count,
                              bool unique_pins,
                              bool unique_edges,
                              const SceneSeq &scenes,
                              const MinMaxAll *min_max)
{
  if (endpoint_path_count == 1) {
    MakePathEnds1 make_path_ends(this);
    makeGroupPathEnds(to, scenes, min_max, &make_path_ends);
  }
  else {
    MakePathEndsAll make_path_ends(endpoint_path_count, this);
    makeGroupPathEnds(to, scenes, min_max, &make_path_ends);

    for (const MinMax *path_min_max : MinMax::range()) {
      size_t mm_index =  path_min_max->index();
      for (const Mode *mode : Scene::modes(scenes)) {
        const Sdc *sdc = mode->sdc();
        for (const auto& [name, groups] : sdc->groupPaths()) {
          PathGroup *group = findPathGroup(name, path_min_max);
          if (group)
            enumPathEnds(group, group_path_count, endpoint_path_count,
                         unique_pins, unique_edges, true);
        }
      }
      const Sdc *sdc = mode_->sdc();
      for (const Clock *clk : sdc->clocks()) {
        PathGroup *group = findPathGroup(clk, path_min_max);
        if (group)
          enumPathEnds(group, group_path_count, endpoint_path_count,
                       unique_pins, unique_edges, true);
      }
      PathGroup *group = unconstrained_[mm_index];
      if (group)
        enumPathEnds(group, group_path_count, endpoint_path_count,
                     unique_pins, unique_edges, false);
      group = path_delay_[mm_index];
      if (group)
        enumPathEnds(group, group_path_count, endpoint_path_count,
                     unique_pins, unique_edges, true);
      group = gated_clk_[mm_index];
      if (group)
        enumPathEnds(group, group_path_count, endpoint_path_count,
                     unique_pins, unique_edges, true);
      group = async_[mm_index];
      if (group)
        enumPathEnds(group, group_path_count, endpoint_path_count,
                     unique_pins, unique_edges, true);
    }
  }
}

void
PathGroups::enumPathEnds(PathGroup *group,
                         size_t group_path_count,
                         size_t endpoint_path_count,
                         bool unique_pins,
                         bool unique_edges,
                         bool cmp_slack)
{
  // Insert the worst max_path path ends in the group into a path
  // enumerator.
  PathEnum path_enum(group_path_count, endpoint_path_count,
                     unique_pins, unique_edges, cmp_slack, this);
  for (PathEnd *end : group->pathEnds()) {
    if (group->saveable(end)
        || group->enumMinSlackUnderMin(end))
      path_enum.insert(end);
  }
  group->clear();

  // Parallel path enumeratation to find the endpoint_path_count/max path ends.
  for (size_t n = 0; path_enum.hasNext() && n < group_path_count; n++) {
    PathEnd *end = path_enum.next();
    if (group->saveable(end))
      group->insert(end);
    else
      delete end;
  }
}

void
PathGroups::makeGroupPathEnds(ExceptionTo *to,
                              const SceneSeq &scenes,
                              const MinMaxAll *min_max,
                              PathEndVisitor *visitor)
{
  if (exceptionToEmpty(to))
    makeGroupPathEnds(search_->endpoints(), scenes, min_max, visitor);
  else {
    // Only visit -to filter pins.
    ModeSeq modes = Scene::modes(scenes);
    VertexSet endpoints(graph_);
    PinSet pins = to->allPins(network_);
    for (const Pin *pin : pins) {
      graph_->verticesApply(pin, [this, &modes, &endpoints] (Vertex *vertex) {
        if (search_->isEndpoint(vertex, modes))
          endpoints.insert(vertex);
      });
    }
    makeGroupPathEnds(endpoints, scenes, min_max, visitor);
  }
}

static bool
exceptionToEmpty(ExceptionTo *to)
{
  return to == nullptr
    || (to->pins() == nullptr
        && to->instances() == nullptr);
}

////////////////////////////////////////////////////////////////

class MakeEndpointPathEnds : public VertexVisitor
{
public:
  MakeEndpointPathEnds(PathEndVisitor *path_end_visitor,
                       const SceneSet &scenes,
                       const MinMaxAll *min_max,
                       const StaState *sta);
  MakeEndpointPathEnds(const MakeEndpointPathEnds &make_path_ends);
  ~MakeEndpointPathEnds() override;
  VertexVisitor *copy() const override;
  void visit(Vertex *vertex) override;

private:
  VisitPathEnds visit_path_ends_;
  PathEndVisitor *path_end_visitor_;
  const SceneSet scenes_;
  const MinMaxAll *min_max_;
  const StaState *sta_;
};

MakeEndpointPathEnds::MakeEndpointPathEnds(PathEndVisitor *path_end_visitor,
                                           const SceneSet &scenes,
                                           const MinMaxAll *min_max,
                                           const StaState *sta) :
  visit_path_ends_(sta),
  path_end_visitor_(path_end_visitor->copy()),
  scenes_(scenes),
  min_max_(min_max),
  sta_(sta)
{
}

MakeEndpointPathEnds::MakeEndpointPathEnds(const MakeEndpointPathEnds &make_path_ends) :
  visit_path_ends_(make_path_ends.sta_),
  path_end_visitor_(make_path_ends.path_end_visitor_->copy()),
  scenes_(make_path_ends.scenes_),
  min_max_(make_path_ends.min_max_),
  sta_(make_path_ends.sta_)
{
}

MakeEndpointPathEnds::~MakeEndpointPathEnds()
{
  delete path_end_visitor_;
}

VertexVisitor *
MakeEndpointPathEnds::copy() const
{
  return new MakeEndpointPathEnds(*this);
}

void
MakeEndpointPathEnds::visit(Vertex *vertex)
{
  visit_path_ends_.visitPathEnds(vertex, scenes_, min_max_,
                                 true, path_end_visitor_);
}

////////////////////////////////////////////////////////////////

void
PathGroups::makeGroupPathEnds(VertexSet &endpoints,
                              const SceneSeq &scenes,
                              const MinMaxAll *min_max,
                              PathEndVisitor *visitor)
{
  // ---- OpenROAD fork: chunked endpoint dispatch (begin) ----
  constexpr size_t min_parallel_endpoints = 256;
  const SceneSet scene_set = Scene::sceneSet(scenes);
  if (thread_count_ == 1 || endpoints.size() < min_parallel_endpoints) {
    MakeEndpointPathEnds end_visitor(visitor, scene_set, min_max, this);
    for (Vertex *endpoint : endpoints)
      end_visitor.visit(endpoint);
  }
  else {
    std::vector<Vertex *> endpoint_vec(endpoints.begin(), endpoints.end());
    const size_t num_endpoints = endpoint_vec.size();
    const size_t num_chunks = std::min(num_endpoints, thread_count_ * 8);
    std::vector<MakeEndpointPathEnds> visitors(
        thread_count_, MakeEndpointPathEnds(visitor, scene_set, min_max, this));
    for (size_t chunk = 0; chunk < num_chunks; ++chunk) {
      const size_t begin = chunk * num_endpoints / num_chunks;
      const size_t end = (chunk + 1) * num_endpoints / num_chunks;
      dispatch_queue_->dispatch(
          [&endpoint_vec, &visitors, begin, end](size_t i) {
            MakeEndpointPathEnds &end_visitor = visitors[i];
            for (size_t idx = begin; idx < end; ++idx)
              end_visitor.visit(endpoint_vec[idx]);
          });
    }
    dispatch_queue_->finishTasks();
  }
  // ---- OpenROAD fork: chunked endpoint dispatch (end) ----
}

} // namespace sta
