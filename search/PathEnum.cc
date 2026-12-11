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

#include "PathEnum.hh"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <utility>
#include <vector>

#include "ClkInfo.hh"
#include "Debug.hh"
#include "Delay.hh"
#include "Error.hh"
#include "Graph.hh"
#include "GraphClass.hh"
#include "Latches.hh"
#include "Mode.hh"
#include "Network.hh"
#include "Path.hh"
#include "PathEnd.hh"
#include "Sdc.hh"
#include "Search.hh"
#include "SearchClass.hh"
#include "Tag.hh"
#include "TimingArc.hh"
#include "TimingRole.hh"
#include "VertexVisitor.hh"

namespace sta {

// A diversion is an alternate path formed by changing the previous
// path/arc of before_div to after_div/div_arc in path.
//
//             div_arc
// after_div<--------+
//                   |
//      <--...--before_div<--...--path<---path_end
//
class Diversion
{
public:
  Diversion(PathEnd *path_end,
            Path *after_div,
            const StaState *sta);
  Diversion(PathEnd *parent_end,
            Path *before_div,
            Path *after_div,
            Edge *div_edge,
            TimingArc *div_arc,
            const Slack &slack);
  [[nodiscard]] PathEnd *pathEnd() const { return path_end_; }
  PathEnd *ensureMaterialized(PathEnum *path_enum);
  [[nodiscard]] Vertex *endpointVertex(const StaState *sta) const
  {
    return (path_end_ ? path_end_ : parent_end_)->vertex(sta);
  }
  [[nodiscard]] Path *divPath() const { return after_div_; }
  [[nodiscard]] bool isUnconstrained() const { return is_unconstrained_; }
  [[nodiscard]] const Slack &slack() const { return slack_; }

private:
  PathEnd *path_end_;
  PathEnd *parent_end_;
  Path *before_div_;
  Path *after_div_;
  Edge *div_edge_;
  TimingArc *div_arc_;
  Slack slack_;
  bool is_unconstrained_;
};

Diversion::Diversion(PathEnd *path_end,
                     Path *after_div,
                     const StaState *sta) :
  path_end_(path_end),
  parent_end_(nullptr),
  before_div_(nullptr),
  after_div_(after_div),
  div_edge_(nullptr),
  div_arc_(nullptr),
  slack_(path_end->isUnconstrained() ? Slack(0.0f) : path_end->slack(sta)),
  is_unconstrained_(path_end->isUnconstrained())
{
}

Diversion::Diversion(PathEnd *parent_end,
                     Path *before_div,
                     Path *after_div,
                     Edge *div_edge,
                     TimingArc *div_arc,
                     const Slack &slack) :
  path_end_(nullptr),
  parent_end_(parent_end),
  before_div_(before_div),
  after_div_(after_div),
  div_edge_(div_edge),
  div_arc_(div_arc),
  slack_(slack),
  is_unconstrained_(false)
{
}

PathEnd *
Diversion::ensureMaterialized(PathEnum *path_enum)
{
  if (path_end_ == nullptr) {
    Path *div_path = nullptr;
    Path *after_div_copy = nullptr;
    path_enum->makeDivertedPath(parent_end_->path(), before_div_, after_div_,
                                div_edge_, div_arc_, div_path, after_div_copy);
    path_end_ = parent_end_->copy();
    path_end_->setPath(div_path);
    after_div_ = after_div_copy;
  }
  return path_end_;
}

////////////////////////////////////////////////////////////////

DiversionGreater::DiversionGreater() :
  sta_(nullptr),
  path_enum_(nullptr)
{
}

DiversionGreater::DiversionGreater(const StaState *sta,
                                   PathEnum *path_enum) :
  sta_(sta),
  path_enum_(path_enum)
{
}

// It is important to break all ties in this comparison so that no two
// diversions are equal.  Otherwise only one of a set of paths with
// the same delay is kept in the queue.
bool
DiversionGreater::operator()(Diversion *div1,
                             Diversion *div2) const
{
  if (!div1->isUnconstrained() && !div2->isUnconstrained()) {
    const Slack &slack1 = div1->slack();
    const Slack &slack2 = div2->slack();
    if (!(delayZero(slack1, sta_) && delayZero(slack2, sta_))
        && !delayEqual(slack1, slack2, sta_))
      return !delayLess(slack1, slack2, sta_);
  }
  PathEnd *path_end1 = div1->ensureMaterialized(path_enum_);
  PathEnd *path_end2 = div2->ensureMaterialized(path_enum_);
  return PathEnd::cmp(path_end1, path_end2, true, sta_) > 0;
}

static void
deleteDiversionPathEnd(Diversion *div)
{
  PathEnd *div_end = div->pathEnd();
  // This does NOT delete the div_end->path() even if it is enum.
  // Search::deletePathss takes care of that.
  delete div_end;
  delete div;
}

////////////////////////////////////////////////////////////////

PathEnum::PathEnum(size_t group_path_count,
                   size_t endpoint_path_count,
                   bool unique_pins,
                   bool unique_edges,
                   bool cmp_slack,
                   const StaState *sta) :
  StaState(sta),
  cmp_slack_(cmp_slack),
  group_path_count_(group_path_count),
  endpoint_path_count_(endpoint_path_count),
  unique_pins_(unique_pins),
  unique_edges_(unique_edges),
  div_greater_(sta, this)
{
}

void
PathEnum::insert(PathEnd *path_end)
{
  debugPrint(debug_, "path_enum", 1, "insert {}",
             path_end->path()->to_string(this));
  debugPrint(debug_, "path_enum", 2, "diversion {} {} {}",
             path_end->path()->to_string(this),
             cmp_slack_ ? "slack" : "delay",
             delayAsString(cmp_slack_ ? path_end->slack(this)
                                      : path_end->dataArrivalTime(this),
                           this));
  Diversion *div = new Diversion(path_end, path_end->path(), this);
  div_queue_.push_back(div);
  std::ranges::push_heap(div_queue_, div_greater_);
  div_count_++;
}

PathEnum::~PathEnum()
{
  for (Diversion *div : div_queue_)
    deleteDiversionPathEnd(div);
  div_queue_.clear();
  for (PathEnd *parent_end : owned_parent_ends_)
    delete parent_end;
  owned_parent_ends_.clear();
  // PathEnd on deck may not have been consumed.
  delete next_;
}

PathEnd *
PathEnum::saveParentEnd(PathEnd *path_end)
{
  PathEnd *copy = path_end->copy();
  owned_parent_ends_.push_back(copy);
  return copy;
}

bool
PathEnum::hasNext()
{
  if (unique_pins_ && !inserts_pruned_) {
    pruneDiversionQueue();
    inserts_pruned_ = true;
  }
  if (next_ == nullptr && !div_queue_.empty())
    findNext();
  return next_ != nullptr;
}

PathEnd *
PathEnum::next()
{
  PathEnd *next = next_;
  findNext();
  return next;
}

void
PathEnum::findNext()
{
  next_ = nullptr;
  // Pop the next slowest path off the queue.
  while (!div_queue_.empty()) {
    std::ranges::pop_heap(div_queue_, div_greater_);
    Diversion *div = div_queue_.back();
    div_queue_.pop_back();
    Vertex *vertex = div->endpointVertex(this);
    path_counts_[vertex]++;

    if (path_counts_[vertex] <= endpoint_path_count_) {
      PathEnd *path_end = div->ensureMaterialized(this);
      if (debug_->check("path_enum", 2)) {
        Path *path = path_end->path();
        report_->report("path_enum: next path {} {} delay {} slack {}",
                        path_counts_[vertex], path->to_string(this),
                        delayAsString(path_end->dataArrivalTime(this), this),
                        delayAsString(path_end->slack(this), this));
        reportDiversionPath(div);
      }
      // Add diversions for all arcs converging on the path up to the
      // diversion.
      makeDiversions(path_end, div->divPath());
      // Caller owns the path end now, so don't delete it.
      next_ = path_end;
      delete div;
      break;
    }
    else {
      // We have endpoint_path_count paths for this endpoint,
      // so we are done with it. Only materialize when debug logging needs it.
      if (debug_->check("path_enum", 2)) {
        PathEnd *path_end = div->ensureMaterialized(this);
        Path *path = path_end->path();
        report_->report("path_enum: next path {} {} delay {} slack {}",
                        path_counts_[vertex], path->to_string(this),
                        delayAsString(path_end->dataArrivalTime(this), this),
                        delayAsString(path_end->slack(this), this));
        reportDiversionPath(div);
      }
      debugPrint(debug_, "path_enum", 1, "endpoint_path_count reached for {}",
                 vertex->to_string(this));
      deleteDiversionPathEnd(div);
    }
  }
}

void
PathEnum::reportDiversionPath(Diversion *div)
{
  PathEnd *path_end = div->pathEnd();
  Path *path = path_end->path();
  Path *p = path_end->path();
  Path *after_div = div->divPath();
  while (p) {
    report_->report("path_enum:  {} {}{}", p->to_string(this),
                    delayAsString(p->arrival(), this),
                    Path::equal(p, after_div, this) ? " <-after diversion" : "");
    if (p != path && network_->isLatchData(p->pin(this)))
      break;
    p = p->prevPath();
  }
}

////////////////////////////////////////////////////////////////

using VisitedFanins = std::set<std::pair<const Vertex *, const TimingArc *>>;
using VertexEdge = std::pair<const Vertex *, const RiseFall *>;

class EnumPred : public EvalPred
{
public:
  EnumPred(const StaState *sta);
  bool searchThru(Edge *edge,
                  const Mode *mode) const override;
};

EnumPred::EnumPred(const StaState *sta) :
  EvalPred(sta)
{
}

bool
EnumPred::searchThru(Edge *edge,
                     const Mode *mode) const
{
  // Do not enum paths across disabled loop edges.
  return EvalPred::searchThru(edge, mode)
    && !edge->isDisabledLoop();
}

class PathEnumFaninVisitor : public PathVisitor
{
public:
  PathEnumFaninVisitor(PathEnd *path_end,
                       Path *before_div,
                       bool unique_pins,
                       bool unique_edges,
                       bool can_lazy_end,
                       SearchPred *pred,
                       PathEnum *path_enum);
  PathEnumFaninVisitor(const PathEnumFaninVisitor &visitor);
  ~PathEnumFaninVisitor() override = default;
  VertexVisitor *copy() const override;
  void visitFaninPathsThru(Path *before_div,
                           Vertex *prev_vertex,
                           TimingArc *prev_arc,
                           bool can_lazy_head);
  bool visitFromToPath(const Pin *from_pin,
                       Vertex *from_vertex,
                       const RiseFall *from_rf,
                       Tag *from_tag,
                       Path *from_path,
                       const Arrival &from_arrival,
                       Edge *edge,
                       TimingArc *arc,
                       ArcDelay arc_delay,
                       Vertex *to_vertex,
                       const RiseFall *to_rf,
                       Tag *to_tag,
                       Arrival &to_arrival,
                       const MinMax *min_max) override;

  void visit(Vertex *) override {}  // Not used.

protected:
  bool visitEdge(const Pin *from_pin,
                 Vertex *from_vertex,
                 Edge *edge,
                 const Pin *to_pin,
                 Vertex *to_vertex) override;

private:
  void makeDivertedPathEnd(Path *after_div,
                           Edge *div_edge,
                           TimingArc *div_arc,
                           // Return values.
                           PathEnd *&div_end,
                           Path *&after_div_copy);
  void insertUniqueEdgeDiv(Diversion *div);
  void reportDiversion(const Edge *edge,
                       const TimingArc *div_arc,
                       Path *after_div);

  PathEnd *path_end_{nullptr};
  PathEnd *owned_parent_end_{nullptr};
  Path *before_div_{nullptr};
  bool unique_pins_{false};
  bool unique_edges_{false};
  bool can_lazy_end_{false};
  bool can_lazy_head_{false};
  bool is_setup_{false};
  PathEnum *path_enum_{nullptr};

  Required parent_required_{0.0f};
  const ClkInfo *parent_clk_info_{nullptr};
  Tag *before_div_tag_{nullptr};
  size_t before_div_rf_index_{0};
  Scene *scene_{nullptr};
  const MinMax *min_max_{nullptr};
  Arrival before_div_arrival_;
  TimingArc *prev_arc_{nullptr};
  Vertex *prev_vertex_{nullptr};
  bool crpr_active_{false};
  VisitedFanins visited_fanins_;
  std::map<VertexEdge, Diversion *> unique_edge_divs_;
};

PathEnumFaninVisitor::PathEnumFaninVisitor(PathEnd *path_end,
                                           Path *before_div,
                                           bool unique_pins,
                                           bool unique_edges,
                                           bool can_lazy_end,
                                           SearchPred *pred,
                                           PathEnum *path_enum) :
  PathVisitor(pred, false, path_enum),
  path_end_(path_end),
  before_div_(before_div),
  unique_pins_(unique_pins),
  unique_edges_(unique_edges),
  can_lazy_end_(can_lazy_end),
  path_enum_(path_enum),

  before_div_tag_(before_div_->tag(this)),
  before_div_rf_index_(before_div_tag_->rfIndex()),
  scene_(before_div_->scene(this)),
  min_max_(before_div_->minMax(this)),
  before_div_arrival_(before_div_->arrival()),
  crpr_active_(crprActive(path_end->path()->mode(this)))
{
  if (can_lazy_end_) {
    parent_required_ = path_end_->requiredTime(this);
    is_setup_ = (path_end_->checkGenericRole(this) == TimingRole::setup());
    parent_clk_info_ = path_end_->path()->tag(this)->clkInfo();
  }
}

PathEnumFaninVisitor::PathEnumFaninVisitor(const PathEnumFaninVisitor &visitor) :
  PathEnumFaninVisitor(visitor.path_end_, visitor.before_div_, visitor.unique_pins_,
                       visitor.unique_edges_, visitor.can_lazy_end_, visitor.pred_,
                       visitor.path_enum_)
{
}

VertexVisitor *
PathEnumFaninVisitor::copy() const
{
  return new PathEnumFaninVisitor(*this);
}

void
PathEnumFaninVisitor::visitFaninPathsThru(Path *before_div,
                                          Vertex *prev_vertex,
                                          TimingArc *prev_arc,
                                          bool can_lazy_head)
{
  before_div_ = before_div;
  before_div_tag_ = before_div_->tag(this);
  before_div_arrival_ = before_div_->arrival();
  before_div_rf_index_ = before_div_tag_->rfIndex();
  scene_ = before_div->scene(this);
  min_max_ = before_div->minMax(this);
  can_lazy_head_ = can_lazy_end_ && can_lazy_head;

  prev_arc_ = prev_arc;
  prev_vertex_ = prev_vertex;
  visited_fanins_.clear();
  unique_edge_divs_.clear();
  visitFaninPaths(before_div_->vertex(this), true);

  if (unique_edges_) {
    for (auto [vertex_edge, div] : unique_edge_divs_)
      path_enum_->insert(div);
  }
}

// Specialize PathVisitor::visitEdge to filter paths/arcs to
// reduce tag mutations.
bool
PathEnumFaninVisitor::visitEdge(const Pin *from_pin,
                                Vertex *from_vertex,
                                Edge *edge,
                                const Pin *to_pin,
                                Vertex *to_vertex)
{
  const bool debug_pe3 = debug_->check("path_enum", 3);
  if (!unique_pins_ || from_vertex != prev_vertex_ || debug_pe3) {
    TagGroup *from_tag_group = search_->tagGroup(from_vertex);
    if (from_tag_group) {
      TimingArcSet *arc_set = edge->timingArcSet();
      VertexPathIterator from_iter(from_vertex, scene_, min_max_, nullptr, search_);
      while (from_iter.hasNext()) {
        Path *from_path = from_iter.next();
        const Mode *mode = from_path->mode(this);
        const Sdc *sdc = mode->sdc();
        if (pred_->searchFrom(from_vertex, mode)
            && pred_->searchThru(edge, mode)
            && pred_->searchTo(to_vertex, mode)
            // Fanin paths are broken by path delay internal pin startpoints.
            && !sdc->isPathDelayInternalFromBreak(to_pin)) {
          const RiseFall *from_rf = from_path->transition(this);
          // prev_arc_ is guaranteed non-null: visitFaninPathsThru is only called
          // from PathEnum::makeDiversions while prev_path is non-null.
          if (debug_pe3
              || !unique_edges_
              || from_vertex != prev_vertex_
              || from_rf != prev_arc_->fromEdge()->asRiseFall()) {
            TimingArc *arc1, *arc2;
            arc_set->arcsFrom(from_rf, arc1, arc2);
            // Filter arcs by to edge.
            if (arc1
                && (arc1 != prev_arc_ || debug_pe3)
                && arc1->toEdge()->asRiseFall()->index() == before_div_rf_index_
                && !visitArc(from_pin, from_vertex, from_rf, from_path, edge, arc1,
                             to_pin, to_vertex, min_max_, mode))
              return false;
            if (arc2
                && (arc2 != prev_arc_ || debug_pe3)
                && arc2->toEdge()->asRiseFall()->index() == before_div_rf_index_
                && !visitArc(from_pin, from_vertex, from_rf, from_path, edge, arc2,
                             to_pin, to_vertex, min_max_, mode))
              return false;
          }
        }
      }
    }
  }
  return true;
}

bool
PathEnumFaninVisitor::visitFromToPath(const Pin *,
                                      Vertex *from_vertex,
                                      const RiseFall *from_rf,
                                      Tag *,
                                      Path *from_path,
                                      const Arrival &,
                                      Edge *edge,
                                      TimingArc *arc,
                                      ArcDelay,
                                      Vertex *to_vertex,
                                      const RiseFall *to_rf,
                                      Tag *to_tag,
                                      Arrival & /* to_arrival */,
                                      const MinMax *)
{
    debugPrint(debug_, "path_enum", 3, "visit fanin {} -> {} {} {}",
               from_path->to_string(this),
               to_vertex->to_string(this), to_rf->shortName(),
               delayAsString(
                   search_->deratedDelay(
                       from_vertex, arc, edge, false, from_path->minMax(this),
                       from_path->dcalcAnalysisPtIndex(this), from_path->sdc(this)),
                   this));
  // These paths fanin to before_div_ so we know to_vertex matches.
  if ((!unique_pins_ || from_vertex != prev_vertex_)
      && (!unique_edges_ || from_vertex != prev_vertex_
          || from_rf != prev_arc_->fromEdge()->asRiseFall())
      && arc != prev_arc_
      && Tag::matchNoCrpr(to_tag, before_div_tag_)
      // Ignore paths that only differ by crpr from same vertex/edge.
      && (!crpr_active_ || !visited_fanins_.contains({from_vertex, arc}))) {
    debugPrint(debug_, "path_enum", 3, "visit fanin {} -> {} {} {}",
               from_path->to_string(this),
               to_vertex->to_string(this), to_rf->shortName(),
               delayAsString(
                   search_->deratedDelay(
                       from_vertex, arc, edge, false, from_path->minMax(this),
                       from_path->dcalcAnalysisPtIndex(this), from_path->sdc(this)),
                   this));
    const ClkInfo *after_clk_info =
        can_lazy_head_ ? from_path->tag(this)->clkInfo() : nullptr;
    const bool use_lazy =
        can_lazy_head_
        && !edge->role()->isLatchDtoQ()
        && (after_clk_info == parent_clk_info_
            || (after_clk_info->clkEdge() == parent_clk_info_->clkEdge()
                && (!crpr_active_
                    || (!parent_clk_info_->isPropagated()
                        && !after_clk_info->isPropagated()))));
    if (use_lazy) {
      ArcDelay div_delay = search_->deratedDelay(
          from_vertex, arc, edge, false,
          before_div_->minMax(this),
          before_div_->dcalcAnalysisPtIndex(this),
          before_div_->sdc(this));
      Arrival arrival = delaySum(search_->clkPathArrival(from_path),
                                 div_delay, this);
      const std::vector<ArcDelay> &head_delays = path_enum_->headArcDelays();
      for (int i = static_cast<int>(head_delays.size()) - 1; i >= 0; --i)
        arrival = delaySum(arrival, head_delays[i], this);
      Slack div_slack = is_setup_
          ? delayDiff(parent_required_, arrival, this)
          : delayDiff(arrival, parent_required_, this);
      if (owned_parent_end_ == nullptr)
        owned_parent_end_ = path_enum_->saveParentEnd(path_end_);
      Diversion *div = new Diversion(owned_parent_end_, before_div_,
                                     from_path, edge, arc, div_slack);
      path_enum_->insert(div);
    }
    else {
      PathEnd *div_end;
      Path *after_div_copy;
      // Make the diverted path end to check slack with from_path crpr.
      makeDivertedPathEnd(from_path, edge, arc, div_end, after_div_copy);
      reportDiversion(edge, arc, from_path);
      Diversion *div = new Diversion(div_end, after_div_copy, this);
      if (unique_edges_)
        insertUniqueEdgeDiv(div);
      else
        path_enum_->insert(div);
    }
    if (crpr_active_)
      visited_fanins_.emplace(from_vertex, arc);
  }
  else {
    if (debug_->check("path_enum", 3)) {
      bool unique_pins = !(!unique_pins_ || from_vertex != prev_vertex_);
      bool unique_edges =
          !(!unique_edges_ || from_rf != prev_arc_->fromEdge()->asRiseFall());
      bool same_arc = !(arc != prev_arc_);
      bool tag_march = !Tag::matchNoCrpr(to_tag, before_div_tag_);
      bool crpr =
          !(!crpr_active_
            || !visited_fanins_.contains({from_vertex, arc}));
      debugPrint(debug_, "path_enum", 3, "      pruned {}{}{}{}{} {} {}",
                 unique_pins ? "unique_pins " : "",
                 unique_edges ? "unique_edges " : "", same_arc ? "same_arc " : "",
                 tag_march ? "tag_march " : "", crpr ? "crpr " : "",
                 edge->to_string(this), arc->to_string());
    }
  }
  return true;
}

void
PathEnumFaninVisitor::insertUniqueEdgeDiv(Diversion *div)
{
  Slack div_slack = div->pathEnd()->slack(this);
  const Path *div_path = div->divPath();
  const Vertex *div_vertex = div_path->vertex(this);
  const RiseFall *div_rf = div_path->transition(this);
  auto itr = unique_edge_divs_.find({div_vertex, div_rf});
  if (itr == unique_edge_divs_.end())
    unique_edge_divs_[{div_vertex, div_rf}] = div;
  else if (delayGreater(div_slack, itr->second->pathEnd()->slack(this), this)) {
    deleteDiversionPathEnd(itr->second);
    itr->second = div;
  }
  else
    deleteDiversionPathEnd(div);
}

void
PathEnumFaninVisitor::makeDivertedPathEnd(Path *after_div,
                                          Edge *div_edge,
                                          TimingArc *div_arc,
                                          // Return values.
                                          PathEnd *&div_end,
                                          Path *&after_div_copy)
{
  Path *div_path;
  path_enum_->makeDivertedPath(path_end_->path(), before_div_, after_div, div_edge,
                               div_arc, div_path, after_div_copy);
  div_end = path_end_->copy();
  div_end->setPath(div_path);
}

void
PathEnumFaninVisitor::reportDiversion(const Edge *div_edge,
                                      const TimingArc *div_arc,
                                      Path *after_div)
{
  if (debug_->check("path_enum", 3)) {
    Path *path = path_end_->path();
    Arrival path_delay = path_enum_->cmp_slack_
      ? path_end_->slack(this)
      : path_end_->dataArrivalTime(this);
    Arrival div_delay = delayDiff(path_delay,
                                  path_enum_->divSlack(before_div_,
                                                       after_div, div_edge,
                                                       div_arc),
                                  this);
    Path *div_prev = before_div_->prevPath();
    report_->report("path_enum: diversion {} {} {} -> {}", path->to_string(this),
                    path_enum_->cmp_slack_ ? "slack" : "delay",
                    delayAsString(path_delay, this), delayAsString(div_delay, this));
    report_->report("path_enum:  from {} -> {}", div_prev->to_string(this),
                    before_div_->to_string(this));
    report_->report("path_enum:    to {}", after_div->to_string(this));
  }
}

void
PathEnum::insert(Diversion *div)
{
  div_queue_.push_back(div);
  std::ranges::push_heap(div_queue_, div_greater_);
  div_count_++;
  if (div_queue_.size() > group_path_count_ * 2)
    // We have more potenial paths than we will need.
    pruneDiversionQueue();
}

void
PathEnum::pruneDiversionQueue()
{
  debugPrint(debug_, "path_enum", 2, "prune queue");
  if (prune_counts_.size() <= graph_->vertexCount())
    prune_counts_.resize(graph_->vertexCount() + 1, 0);
  size_t end_count = 0;
  // Collect endpoint_path_count diversions per vertex in heap pop order.
  DiversionSeq divs;
  divs.reserve(std::min(group_path_count_, div_queue_.size()));
  while (!div_queue_.empty() && end_count < group_path_count_) {
    std::ranges::pop_heap(div_queue_, div_greater_);
    Diversion *div = div_queue_.back();
    div_queue_.pop_back();
    Vertex *vertex = div->endpointVertex(this);
    const VertexId vid = graph_->id(vertex);
    if (vid >= prune_counts_.size())
      prune_counts_.resize(vid + 1, 0);
    uint32_t &count = prune_counts_[vid];
    if ((unique_pins_ && count == 0)
        || (!unique_pins_ && count < endpoint_path_count_)) {
      if (count == 0)
        prune_touched_.push_back(vid);
      divs.push_back(div);
      count++;
      end_count++;
    }
    else
      deleteDiversionPathEnd(div);
  }
  for (Diversion *div : div_queue_)
    deleteDiversionPathEnd(div);
  div_queue_.clear();
  for (VertexId vid : prune_touched_)
    prune_counts_[vid] = 0;
  prune_touched_.clear();

  // Add the top diversions back.
  for (Diversion *div : divs) {
    div_queue_.push_back(div);
    std::ranges::push_heap(div_queue_, div_greater_);
  }
}

Arrival
PathEnum::divSlack(Path *before_div,
                   Path *after_div,
                   const Edge *div_edge,
                   const TimingArc *div_arc)
{
  Arrival before_div_arrival = before_div->arrival();
  if (div_edge) {
    if (div_edge->role()->isLatchDtoQ()) {
      Arrival div_arrival;
      ArcDelay div_delay;
      Tag *q_tag;
      latches_->latchOutArrival(after_div, div_arc, div_edge,
                                q_tag, div_delay, div_arrival);
      return delayDiff(div_arrival, before_div_arrival, this);
    }
    else {
      DcalcAPIndex dcalc_ap = before_div->dcalcAnalysisPtIndex(this);
      ArcDelay div_delay = search_->deratedDelay(div_edge->from(graph_),
                                                 div_arc, div_edge,
                                                 false, before_div->minMax(this),
                                                 dcalc_ap,
                                                 before_div->sdc(this));
      Arrival div_arrival = delaySum(search_->clkPathArrival(after_div), div_delay, this);
      return delayDiff(div_arrival, before_div_arrival, this);
    }
  }
  else {
    report_->error(1370, "path diversion missing edge.");
    return 0.0;
  }
}

// Make diversions for all arcs that merge into path for paths
// starting at "before" to the beginning of the path.
void
PathEnum::makeDiversions(PathEnd *path_end,
                         Path *before)
{
  Path *path = before;
  Path *prev_path = path->prevPath();
  if (prev_path) {
    TimingArc *prev_arc = path->prevArc(this);
    const bool can_lazy_end =
        !unique_edges_
        && !debug_->check("path_enum", 3)
        && !path_end->path()->tag(this)->isClock()
        && ((path_end->isCheck() && !path_end->isLatchCheck())
            || path_end->isOutputDelay()
            || path_end->isGatedClock());
    bool can_lazy_head = can_lazy_end;
    head_arc_delays_.clear();
    if (can_lazy_head) {
      Path *p = path_end->path();
      while (p && p != before && can_lazy_head) {
        Edge *edge = p->prevEdge(this);
        TimingArc *arc = p->prevArc(this);
        if (edge == nullptr || edge->role()->isLatchDtoQ())
          can_lazy_head = false;
        else {
          head_arc_delays_.push_back(search_->deratedDelay(
              edge->from(graph_), arc, edge, false,
              p->minMax(this), p->dcalcAnalysisPtIndex(this), p->sdc(this)));
          p = p->prevPath();
        }
      }
      if (p != before)
        can_lazy_head = false;
    }
    // Non-owning predicate on stack outlives fanin_visitor and any copies.
    EnumPred enum_pred(this);
    PathEnumFaninVisitor fanin_visitor(path_end, path, unique_pins_, unique_edges_,
                                       can_lazy_end, &enum_pred, this);
    while (prev_path) {
      // Fanin visitor does all the work.
      // While visiting the fanins the fanin_visitor finds the
      // previous path and arc as well as diversions.
      fanin_visitor.visitFaninPathsThru(path, prev_path->vertex(this), prev_arc,
                                        can_lazy_head);
      // Do not enumerate beyond latch D to Q edges.
      // This breaks latch loop paths.
      const TimingRole *prev_role = prev_arc->role();
      if (prev_role == TimingRole::latchDtoQ() || prev_role == TimingRole::regClkToQ())
        break;
      if (can_lazy_head) {
        Edge *edge = path->prevEdge(this);
        if (edge == nullptr || edge->role()->isLatchDtoQ())
          can_lazy_head = false;
        else
          head_arc_delays_.push_back(search_->deratedDelay(
              edge->from(graph_), prev_arc, edge, false,
              path->minMax(this), path->dcalcAnalysisPtIndex(this), path->sdc(this)));
      }
      path = prev_path;
      prev_path = path->prevPath();
      prev_arc = path->prevArc(this);
    }
  }
}

void
PathEnum::makeDivertedPath(Path *path,
                           Path *before_div,
                           Path *after_div,
                           Edge *div_edge,
                           TimingArc *div_arc,
                           // Returned values.
                           Path *&div_path,
                           Path *&after_div_copy)
{
  div_path = nullptr;
  after_div_copy = nullptr;
  // Copy the diversion path.
  bool found_div = false;
  PathSeq copies;
  Path *p = path;
  bool first = true;
  Path *prev_copy = nullptr;
  while (p) {
    // prev_path made in next pass.
    Path *copy = new Path(p->vertex(this), p->tag(this), p->arrival(),
                          // Replaced on next pass.
                          p->prevPath(), p->prevEdge(this), p->prevArc(this),
                          true, this);
    search_->saveEnumPath(copy);
    if (prev_copy)
      prev_copy->setPrevPath(copy);
    copies.push_back(copy);

    if (p == after_div)
      after_div_copy = copy;
    if (first)
      div_path = copy;
    else if (found_div && network_->isLatchData(p->pin(this)))
      break;
    if (p == before_div) {
      // Replaced on next pass.
      copy->setPrevPath(after_div);
      copy->setPrevEdgeArc(div_edge, div_arc, this);
      // Update the delays forward from before_div to the end of the path.
      updatePathHeadDelays(copies, after_div);
      p = after_div;
      found_div = true;
    }
    else
      p = p->prevPath();

    prev_copy = copy;
    first = false;
  }
  if (!found_div)
    criticalError(280, "diversion path not found");
}

void
PathEnum::updatePathHeadDelays(PathSeq &paths,
                               Path *after_div)
{
  Tag *prev_tag = after_div->tag(this);
  const ClkInfo *prev_clk_info = prev_tag->clkInfo();
  Arrival prev_arrival = search_->clkPathArrival(after_div);
  int path_idx_max = paths.size() - 1;
  // paths[0] is the path endpoint
  for (int i = path_idx_max; i >= 0; i--) {
    Path *path = paths[i];
    TimingArc *arc = path->prevArc(this);
    Edge *edge = path->prevEdge(this);
    if (edge) {
      Arrival arrival;
      const MinMax *min_max = path->minMax(this);
      if (i == path_idx_max && edge->role()->isLatchDtoQ()
          && min_max == MinMax::max()) {
        ArcDelay arc_delay;
        Tag *q_tag;
        latches_->latchOutArrival(after_div, arc, edge, q_tag, arc_delay, arrival);
        path->setArrival(arrival);
        path->setTag(q_tag);
        prev_clk_info = q_tag->clkInfo();
      }
      else {
        ArcDelay arc_delay = search_->deratedDelay(edge->from(graph_),
                                                   arc, edge, false,
                                                   path->minMax(this),
                                                   path->dcalcAnalysisPtIndex(this),
                                                   path->sdc(this));
        arrival = delaySum(prev_arrival, arc_delay, this);
        path->setArrival(arrival);
        const Tag *tag = path->tag(this);
        const ClkInfo *clk_info = tag->clkInfo();
        if (crprActive(path->mode(this))
            && clk_info != prev_clk_info
            // D->Q paths use the EN->Q clk info so no need to update.
            && arc->role() != TimingRole::latchDtoQ()) {
          // When crpr is enabled the diverion may be from another crpr clk pin,
          // so update the tags to use the corresponding ClkInfo.
          Tag *updated_tag = search_->findTag(
              path->scene(this), path->transition(this), path->minMax(this),
              prev_clk_info, tag->isClock(), tag->inputDelay(),
              tag->isSegmentStart(), tag->states(), false, nullptr);
          path->setTag(updated_tag);
        }
        debugPrint(debug_, "path_enum", 5, "update arrival {} {} {} -> {}",
                   path->vertex(this)->to_string(this),
                   path->tag(this)->to_string(this),
                   delayAsString(path->arrival(), this),
                   delayAsString(arrival, this));
      }
      prev_arrival = arrival;
    }
  }
}

}  // namespace sta
