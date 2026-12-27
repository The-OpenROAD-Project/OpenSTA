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

#include "Levelize.hh"

#include <algorithm>
#include <cmath>
#include <deque>
#include <limits>

#include "ContainerHelpers.hh"
#include "Debug.hh"
#include "Graph.hh"
#include "GraphCmp.hh"
#include "GraphDelayCalc.hh"
#include "Mode.hh"
#include "Network.hh"
#include "PortDirection.hh"
#include "Report.hh"
#include "Sdc.hh"
#include "Stats.hh"
#include "TimingRole.hh"
#include "Variables.hh"

namespace sta {

Levelize::Levelize(StaState *sta) :
  StaState(sta),
  roots_(graph_),
  relevelize_from_(graph_)
{
}

Levelize::~Levelize()
{
  delete observer_;
  for (auto loop : loops_)
    delete loop;
}

void
Levelize::setLevelSpace(Level space)
{
  level_space_ = space;
}

void
Levelize::setObserver(LevelizeObserver *observer)
{
  delete observer_;
  observer_ = observer;
}

void
Levelize::clear()
{
  levelized_ = false;
  levels_valid_ = false;
  batch_invalidate_pending_ = false;
  batch_invalidated_ = false;
  max_level_ = 0;
  roots_.clear();
  relevelize_from_.clear();
  clearLoopEdges();
}

void
Levelize::clearLoopEdges()
{
  for (Edge *edge : disabled_loop_edges_)
    edge->setIsDisabledLoop(false);
  disabled_loop_edges_.clear();

  for (GraphLoop *loop : loops_) {
    for (Mode *mode : modes_)
      mode->sdc()->deleteLoopExceptions(loop);
    delete loop;
  }
  loops_.clear();
  edge_loops_.clear();
  cut_loops_.clear();
  back_edges_valid_ = false;
}

void
Levelize::ensureLevelized()
{
  if (!levels_valid_) {
    if (levelized_)
      relevelize();
    else
      findLevels();
  }
}

#define onPath() visited2()
#define setOnPath(on_path) setVisited2(on_path)

void
Levelize::findLevels()
{
  Stats stats(debug_, report_);
  debugPrint(debug_, "levelize", 1, "levelize");
  for (Edge *edge : disabled_loop_edges_)
    loopEdgeChanged(edge);
  clear();
  if (observer_)
    observer_->levelsChangedBefore();

  ensureBackEdges();
  VertexSeq topo_sorted = findTopologicalOrder();
  assignLevels(topo_sorted);

  // Set level of stranded vertices (constants) to zero.
  VertexIterator vertex_iter(graph_);
  while (vertex_iter.hasNext()) {
    Vertex *vertex = vertex_iter.next();
    if (vertex->level() == -1)
      setLevel(vertex, 0);
    // cleanup
    vertex->setVisited(false);
    vertex->setOnPath(false);
  }
  relevelize_from_.clear();
  levelized_ = true;
  levels_valid_ = true;
  stats.report("Levelize");
}

void
Levelize::ensureRoots()
{
  if (roots_.empty()) {
    for (const Mode *mode : modes_)
      mode->sdc()->ensureInputDelayRefPinEdges();

    roots_.clear();
    VertexIterator vertex_iter(graph_);
    while (vertex_iter.hasNext()) {
      Vertex *vertex = vertex_iter.next();
      if (isRoot(vertex)) {
        debugPrint(debug_, "levelize", 2, "root {}{}", vertex->to_string(this),
                   hasFanout(vertex) ? " fanout" : "");
        roots_.insert(vertex);
      }
    }
    if (debug_->check("levelize", 1)) {
      size_t fanout_roots = 0;
      for (Vertex *root : roots_) {
        if (hasFanout(root))
          fanout_roots++;
      }
      debugPrint(debug_, "levelize", 1, "Found {} roots {} with fanout",
                 roots_.size(), fanout_roots);
    }
  }
}

// Root vertices have at no non-disabled edges entering them
// and are not disabled and have non-disabled fanout edges.
bool
Levelize::isRoot(Vertex *vertex)
{
  VertexInEdgeIterator edge_iter1(vertex, graph_);
  while (edge_iter1.hasNext()) {
    Edge *edge = edge_iter1.next();
    if (searchThru(edge))
      return false;
  }
  return true;
}

bool
Levelize::searchThru(Edge *edge)
{
  const TimingRole *role = edge->role();
  return !(role->isTimingCheck()
           || role == TimingRole::latchDtoQ()
           || edge->isDisabledLoop()
           // Register/latch preset/clr edges are disabled by default.
           || (role == TimingRole::regSetClr()
               && !variables_->presetClrArcsEnabled())
           || isDisabledBidirectInstPath(edge));
}

bool
Levelize::hasFanout(Vertex *vertex)
{
  bool has_fanout = false;
  VertexOutEdgeIterator edge_iter2(vertex, graph_);
  while (edge_iter2.hasNext()) {
    Edge *edge = edge_iter2.next();
    if (searchThru(edge)) {
      has_fanout = true;
      break;
    }
  }
  // Levelize bidirect driver as if it was a fanout of the bidirect load.
  if (graph_delay_calc_->bidirectDrvrSlewFromLoad(vertex->pin())
      && !vertex->isBidirectDriver())
    has_fanout = true;
  return has_fanout;
}

void
Levelize::ensureBackEdges()
{
  if (!back_edges_valid_) {
    ensureRoots();
    findBackEdges();
    back_edges_valid_ = true;
  }
}

// Non-recursive DFS to find back edges so the graph is acyclic.
void
Levelize::findBackEdges()
{
  Stats stats(debug_, report_);
  VertexIterator vertex_iter(graph_);
  while (vertex_iter.hasNext()) {
    Vertex *vertex = vertex_iter.next();
    // findBackEdges() init
    vertex->setVisited(false);
    vertex->setOnPath(false);
    // assignLevels init
    vertex->setLevel(-1);
  }

  EdgeSeq path;
  FindBackEdgesStack stack;
  VertexSeq roots = sortedRootsWithFanout();
  for (Vertex *vertex : roots) {
    vertex->setVisited(true);
    vertex->setOnPath(true);
    stack.emplace(vertex, new VertexOutEdgeIterator(vertex, graph_));
  }

  findBackEdges(path, stack);
  findCycleBackEdges();
  stats.report("Levelize find back edges");
}

VertexSeq
Levelize::sortedRootsWithFanout()
{
  VertexSeq roots;
  for (Vertex *root : roots_) {
    if (hasFanout(root))
      roots.push_back(root);
  }
  // Sort the roots so that loop breaking is stable in regressions.
  // Skip sorting if it will take a long time.
  if (roots.size() < 100)
    sort(roots, VertexNameLess(network_));
  return roots;
}

EdgeSet
Levelize::findBackEdges(EdgeSeq &path,
                        FindBackEdgesStack &stack)
{
  EdgeSet back_edges;
  while (!stack.empty()) {
    VertexEdgeIterPair vertex_iter = stack.top();
    const auto &[vertex, edge_iter] = vertex_iter;
    if (edge_iter->hasNext()) {
      Edge *edge = edge_iter->next();
      if (searchThru(edge)) {
        Vertex *to_vertex = edge->to(graph_);
        if (!to_vertex->visited()) {
          to_vertex->setVisited(true);
          to_vertex->setOnPath(true);
          path.push_back(edge);
          stack.emplace(to_vertex, new VertexOutEdgeIterator(to_vertex, graph_));
        }
        else if (to_vertex->onPath()) {
          // Found a back edge (loop).
          recordLoop(edge, path);
          back_edges.insert(edge);
        }
      }
    }
    else {
      delete edge_iter;
      stack.pop();
      vertex->setOnPath(false);
      if (!path.empty())
        path.pop_back();
    }
  }
  return back_edges;
}

// Find back edges in cycles that are were not accessible from roots.
// Add roots for the disabled back edges so they are become accessible.
void
Levelize::findCycleBackEdges()
{
  // Search root-less cycles for back edges.
  VertexSeq unvisited = findUnvisitedVertices();
  // Sort cycle vertices so results are stable.
  // Skip sorting if it will take a long time.
  if (unvisited.size() < 100)
    sort(unvisited, VertexNameLess(network_));
  size_t back_edge_count = 0;
  VertexSet visited(graph_);
  for (Vertex *vertex : unvisited) {
    if (!visited.contains(vertex)) {
      VertexSet path_vertices(graph_);
      EdgeSeq path;
      FindBackEdgesStack stack;
      visited.insert(vertex);
      path_vertices.insert(vertex);
      stack.emplace(vertex, new VertexOutEdgeIterator(vertex, graph_));
      EdgeSet back_edges = findBackEdges(path, stack);
      for (Edge *back_edge : back_edges)
        roots_.insert(back_edge->to(graph_));
      back_edge_count += back_edges.size();
    }
  }
  debugPrint(debug_, "levelize", 1, "Found {} cycle back edges", back_edge_count);
}

// Find vertices in cycles that are were not accessible from roots.
VertexSeq
Levelize::findUnvisitedVertices()
{
  VertexSeq unvisited;
  VertexIterator vertex_iter(graph_);
  while (vertex_iter.hasNext()) {
    Vertex *vertex = vertex_iter.next();
    if (!vertex->visited())
      unvisited.push_back(vertex);
  }
  return unvisited;
}

////////////////////////////////////////////////////////////////

VertexSeq
Levelize::findTopologicalOrder()
{
  Stats stats(debug_, report_);
  std::map<Vertex *, int> in_degree;

  VertexIterator vertex_iter(graph_);
  while (vertex_iter.hasNext()) {
    Vertex *vertex = vertex_iter.next();
    VertexOutEdgeIterator edge_iter(vertex, graph_);
    while (edge_iter.hasNext()) {
      Edge *edge = edge_iter.next();
      Vertex *to_vertex = edge->to(graph_);
      if (searchThru(edge))
        in_degree[to_vertex] += 1;
    }
  }

  std::deque<Vertex *> queue;
  for (Vertex *root : roots_)
    queue.push_back(root);

  VertexSeq topo_order;
  while (!queue.empty()) {
    Vertex *vertex = queue.front();
    queue.pop_front();
    topo_order.push_back(vertex);
    VertexOutEdgeIterator edge_iter(vertex, graph_);
    while (edge_iter.hasNext()) {
      Edge *edge = edge_iter.next();
      Vertex *to_vertex = edge->to(graph_);
      if (searchThru(edge)) {
        const auto &to_degree_itr = in_degree.find(to_vertex);
        int &to_in_degree = to_degree_itr->second;
        to_in_degree -= 1;
        if (to_in_degree == 0)
          queue.push_back(to_vertex);
      }
    }
    // Levelize bidirect driver as if it was a fanout of the bidirect load.
    const Pin *pin = vertex->pin();
    if (graph_delay_calc_->bidirectDrvrSlewFromLoad(pin)
        && !vertex->isBidirectDriver()) {
      Vertex *to_vertex = graph_->pinDrvrVertex(pin);
      const auto &degree_itr = in_degree.find(to_vertex);
      int &in_degree = degree_itr->second;
      in_degree -= 1;
      if (in_degree == 0)
        queue.push_back(to_vertex);
    }
  }

  if (debug_->check("levelize", 1)) {
    VertexIterator vertex_iter(graph_);
    while (vertex_iter.hasNext()) {
      Vertex *vertex = vertex_iter.next();
      if (in_degree[vertex] != 0)
        debugPrint(debug_, "levelize", 2, "topological sort missing {}",
                   vertex->to_string(this));
    }
  }
  if (debug_->check("levelize", 3)) {
    report_->report("Topological sort");
    for (Vertex *vertex : topo_order)
      report_->report("{}", vertex->to_string(this));
  }
  stats.report("Levelize topological sort");
  return topo_order;
}

void
Levelize::recordLoop(Edge *edge,
                     EdgeSeq &path)
{
  debugPrint(debug_, "levelize", 2, "Loop edge {} ({})",
             edge->to_string(this), edge->role()->to_string());
  EdgeSeq *loop_edges = loopEdges(path, edge);
  GraphLoop *loop = new GraphLoop(loop_edges, edge);
  addLoop(loop, true, nullptr, nullptr);
}

void
Levelize::addLoop(GraphLoop *loop,
                  bool cut_changed,
                  const EdgeSet *deleted_edges,
                  Vertex *deleted_vertex)
{
  loops_.push_back(loop);
  for (Edge *edge : *loop->edges()) {
    auto itr = edge_loops_.find(edge);
    if (itr == edge_loops_.end())
      edge_loops_.emplace(edge, GraphLoopSeq{loop});
    else
      itr->second.push_back(loop);
  }
  Edge *cut = loop->cut();
  if (cut) {
    auto itr = cut_loops_.find(cut);
    if (itr == cut_loops_.end())
      cut_loops_.emplace(cut, GraphLoopSeq{loop});
    else
      itr->second.push_back(loop);
    // Record disabled loop edges so they can be cleared without
    // traversing the entire graph to find them.
    disabled_loop_edges_.insert(cut);
    cut->setIsDisabledLoop(true);
    if (isRoot(cut->to(graph_)))
      roots_.insert(cut->to(graph_));
  }
  for (Edge *edge : *loop->edges()) {
    Vertex *to_vertex = edge->to(graph_);
    if (roots_.contains(to_vertex) && !isRoot(to_vertex))
      roots_.erase(to_vertex);
  }
  if (variables_->dynamicLoopBreaking()) {
    for (Mode *mode : modes_) {
      mode->sdc()->makeLoopExceptions(loop, deleted_edges, deleted_vertex);
    }
  }
  if (cut && cut_changed)
    loopEdgeChanged(cut);
}

void
Levelize::removeLoop(GraphLoop *loop)
{
  auto loop_itr = std::find(loops_.begin(), loops_.end(), loop);
  if (loop_itr != loops_.end())
    loops_.erase(loop_itr);
  for (Edge *edge : *loop->edges()) {
    auto itr = edge_loops_.find(edge);
    if (itr != edge_loops_.end()) {
      GraphLoopSeq &edge_loops = itr->second;
      edge_loops.erase(std::remove(edge_loops.begin(), edge_loops.end(), loop),
                       edge_loops.end());
      if (edge_loops.empty())
        edge_loops_.erase(itr);
    }
  }
  Edge *cut = loop->cut();
  if (cut) {
    auto itr = cut_loops_.find(cut);
    if (itr != cut_loops_.end()) {
      GraphLoopSeq &cut_loops = itr->second;
      cut_loops.erase(std::remove(cut_loops.begin(), cut_loops.end(), loop),
                      cut_loops.end());
      if (cut_loops.empty())
        cut_loops_.erase(itr);
    }
  }
  for (Mode *mode : modes_)
    mode->sdc()->deleteLoopExceptions(loop);
  delete loop;
}

void
Levelize::loopEdgeChanged(Edge *edge)
{
  if (observer_) {
    observer_->levelChangedBefore(edge->from(graph_));
    observer_->levelChangedBefore(edge->to(graph_));
  }
}

EdgeSeq *
Levelize::loopEdges(EdgeSeq &path,
                    Edge *closing_edge)
{
  debugPrint(debug_, "loop", 2, "Loop");
  EdgeSeq *loop_edges = new EdgeSeq;
  // Skip the "head" of the path up to where closing_edge closes the loop.
  Pin *loop_pin = closing_edge->to(graph_)->pin();
  bool copy = false;
  for (Edge *edge : path) {
    Pin *from_pin = edge->from(graph_)->pin();
    if (from_pin == loop_pin)
      copy = true;
    if (copy) {
      debugPrint(debug_, "loop", 2, " {}", edge->to_string(this));
      loop_edges->push_back(edge);
    }
  }
  debugPrint(debug_, "loop", 2, " {}", closing_edge->to_string(this));
  loop_edges->push_back(closing_edge);
  return loop_edges;
}

void
Levelize::reportPath(EdgeSeq &path) const
{
  bool first_edge = true;
  for (Edge *edge : path) {
    if (first_edge)
      report_->report(" {}", edge->from(graph_)->to_string(this));
    report_->report(" {}", edge->to(graph_)->to_string(this));
    first_edge = false;
  }
}

////////////////////////////////////////////////////////////////

void
Levelize::assignLevels(VertexSeq &topo_sorted)
{
  for (Vertex *root : roots_)
    setLevel(root, 0);
  for (Vertex *vertex : topo_sorted) {
    if (vertex->level() != -1) {
      VertexOutEdgeIterator edge_iter(vertex, graph_);
      while (edge_iter.hasNext()) {
        Edge *edge = edge_iter.next();
        Vertex *to_vertex = edge->to(graph_);
        if (searchThru(edge))
          setLevel(to_vertex,
                   std::max(to_vertex->level(), vertex->level() + level_space_));
      }
      // Levelize bidirect driver as if it was a fanout of the bidirect load.
      const Pin *pin = vertex->pin();
      if (graph_delay_calc_->bidirectDrvrSlewFromLoad(pin)
          && !vertex->isBidirectDriver()) {
        Vertex *to_vertex = graph_->pinDrvrVertex(pin);
        setLevel(to_vertex,
                 std::max(to_vertex->level(), vertex->level() + level_space_));
      }
    }
  }
}

////////////////////////////////////////////////////////////////

void
Levelize::setLevel(Vertex *vertex,
                   Level level)
{
  debugPrint(debug_, "levelize", 3, "set level {} {}",
             vertex->to_string(this), level);
  vertex->setLevel(level);
  max_level_ = std::max(level, max_level_);
  if (level >= Graph::vertex_level_max)
    report_->critical(616, "maximum logic level exceeded");
}

void
Levelize::invalid()
{
  if (levelized_) {
    debugPrint(debug_, "levelize", 1, "levels invalid");
    levelized_ = false;
    levels_valid_ = false;
  }
}

void
Levelize::deleteVertexBefore(Vertex *vertex)
{
  roots_.erase(vertex);
  relevelize_from_.erase(vertex);
  if (!edge_loops_.empty() || !disabled_loop_edges_.empty()) {
    EdgeSet incident_edges;
    VertexInEdgeIterator in_edge_iter(vertex, graph_);
    while (in_edge_iter.hasNext())
      incident_edges.insert(in_edge_iter.next());
    VertexOutEdgeIterator out_edge_iter(vertex, graph_);
    while (out_edge_iter.hasNext())
      incident_edges.insert(out_edge_iter.next());
    removeLoopsForEdges(incident_edges, vertex);
  }
}

void
Levelize::relevelizeFrom(Vertex *vertex)
{
  if (levelized_) {
    debugPrint(debug_, "levelize", 1, "level invalid from {}",
               vertex->to_string(this));
    relevelize_from_.insert(vertex);
    levels_valid_ = false;
  }
}

void
Levelize::deleteEdgeBefore(Edge *edge)
{
  if (edge_loops_.contains(edge) || disabled_loop_edges_.contains(edge)) {
    EdgeSet deleted_edges;
    deleted_edges.insert(edge);
    removeLoopsForEdges(deleted_edges, nullptr);
  }
}

void
Levelize::removeLoopsForEdges(const EdgeSet &deleted_edges,
                              Vertex *deleted_vertex)
{
  if (levelized_) {
    for (Edge *edge : deleted_edges) {
      if (edge_loops_.contains(edge))
        debugPrint(debug_, "levelize", 2, "delete loop edge {}",
                   edge->to_string(this));
    }
  }

  GraphLoopSeq affected;
  for (Edge *edge : deleted_edges) {
    auto itr = edge_loops_.find(edge);
    if (itr != edge_loops_.end()) {
      for (GraphLoop *loop : itr->second) {
        if (std::find(affected.begin(), affected.end(), loop) == affected.end())
          affected.push_back(loop);
      }
    }
  }
  if (!affected.empty()) {
    GraphLoopSeq ordered;
    for (GraphLoop *loop : loops_) {
      if (std::find(affected.begin(), affected.end(), loop) != affected.end())
        ordered.push_back(loop);
    }
    affected.swap(ordered);
  }

  EdgeSet candidate_cuts;
  EdgeSeq candidate_cut_order;
  for (GraphLoop *loop : affected) {
    Edge *cut = loop->cut();
    removeLoop(loop);
    if (cut && !deleted_edges.contains(cut)) {
      if (candidate_cuts.insert(cut).second)
        candidate_cut_order.push_back(cut);
    }
  }

  if (!levelized_) {
    for (Edge *cut : candidate_cut_order) {
      disabled_loop_edges_.erase(cut);
      cut->setIsDisabledLoop(false);
    }
  }
  else {
    Edge *single_deleted_edge =
      (deleted_edges.size() == 1) ? *deleted_edges.begin() : nullptr;
    for (Edge *cut : candidate_cut_order) {
      if (!cut_loops_.contains(cut)) {
        EdgeSeq path;
        if (findLoopPath(cut->to(graph_), cut->from(graph_), deleted_edges,
                         single_deleted_edge, deleted_vertex, path)) {
          path.push_back(cut);
          EdgeSeq *loop_edges = new EdgeSeq(path);
          GraphLoop *loop = new GraphLoop(loop_edges, cut);
          addLoop(loop, false, &deleted_edges, deleted_vertex);
        }
        else {
          disabled_loop_edges_.erase(cut);
          cut->setIsDisabledLoop(false);
          Vertex *to_vertex = cut->to(graph_);
          if (roots_.contains(to_vertex) && !isRoot(to_vertex))
            roots_.erase(to_vertex);
          loopEdgeChanged(cut);
          batch_invalidate_pending_ = true;
          relevelizeFrom(cut->from(graph_));
        }
      }
    }
  }

  for (Edge *edge : deleted_edges) {
    disabled_loop_edges_.erase(edge);
    edge->setIsDisabledLoop(false);
  }
}

bool
Levelize::findLoopPath(Vertex *start,
                       Vertex *target,
                       const EdgeSet &deleted_edges,
                       Edge *single_deleted_edge,
                       Vertex *deleted_vertex,
                       EdgeSeq &path)
{
  bool found = false;
  path.clear();
  if (start == target)
    found = start != deleted_vertex;
  else if (start != deleted_vertex && target != deleted_vertex) {
    if (loop_path_stamp_next_ == 0) {
      std::fill(loop_path_stamp_.begin(), loop_path_stamp_.end(), 0);
      loop_path_stamp_next_ = 1;
    }
    unsigned stamp = loop_path_stamp_next_++;
    auto ensureSize = [&](Vertex *vertex) {
      unsigned id = graph_->id(vertex);
      if (id >= loop_path_stamp_.size()) {
        size_t new_size = std::max<size_t>(id + 1,
                                           loop_path_stamp_.size() * 2);
        loop_path_stamp_.resize(new_size, 0);
        loop_path_parent_.resize(new_size, nullptr);
      }
      return id;
    };
    loop_path_queue_.clear();
    unsigned start_id = ensureSize(start);
    loop_path_stamp_[start_id] = stamp;
    loop_path_parent_[start_id] = nullptr;
    loop_path_queue_.push_back(start);
    size_t head = 0;
    while (head < loop_path_queue_.size() && !found) {
      Vertex *vertex = loop_path_queue_[head++];
      VertexOutEdgeIterator edge_iter(vertex, graph_);
      while (edge_iter.hasNext() && !found) {
        Edge *edge = edge_iter.next();
        Vertex *to_vertex = edge->to(graph_);
        if (edge != single_deleted_edge
            && (single_deleted_edge || !deleted_edges.contains(edge))
            && to_vertex != deleted_vertex
            && searchThru(edge)) {
          unsigned to_id = ensureSize(to_vertex);
          if (loop_path_stamp_[to_id] != stamp) {
            loop_path_stamp_[to_id] = stamp;
            loop_path_parent_[to_id] = edge;
            if (to_vertex == target) {
              found = true;
              Vertex *v = target;
              while (v != start) {
                unsigned v_id = graph_->id(v);
                Edge *path_edge = loop_path_parent_[v_id];
                path.push_back(path_edge);
                v = path_edge->from(graph_);
              }
              std::reverse(path.begin(), path.end());
            }
            else
              loop_path_queue_.push_back(to_vertex);
          }
        }
      }
    }
  }
  return found;
}

// Incremental relevelization.
// Note that if vertices or edges are removed from the graph the
// downstream levels will NOT be reduced to the "correct" level (the
// search will immediately terminate without visiting downstream
// vertices because the new level is less than the existing level).
// This is acceptable because the BFS search that depends on the
// levels only requires that a vertex level be greater than that of
// its predecessors.
void
Levelize::relevelize()
{
  batch_invalidated_ = batch_invalidate_pending_;
  batch_invalidate_pending_ = false;
  if (batch_invalidated_ && observer_)
    observer_->levelsChangedBefore();
  for (const Mode *mode : modes_)
    mode->sdc()->ensureInputDelayRefPinEdges();
  for (Vertex *vertex : relevelize_from_) {
    debugPrint(debug_, "levelize", 2, "relevelize from {}",
               vertex->to_string(this));
    if (isRoot(vertex))
      roots_.insert(vertex);
    else if (roots_.contains(vertex))
      roots_.erase(vertex);
    EdgeSeq path;
    visit(vertex, nullptr, vertex->level(), 1, path);
  }
  levels_valid_ = true;
  relevelize_from_.clear();
  batch_invalidated_ = false;
}

void
Levelize::visit(Vertex *vertex,
                Edge *from,
                Level level,
                Level level_space,
                EdgeSeq &path)
{
  Pin *from_pin = vertex->pin();
  setLevelIncr(vertex, level);
  bool was_on_path = vertex->onPath();
  vertex->setOnPath(true);
  if (from)
    path.push_back(from);

  VertexOutEdgeIterator edge_iter(vertex, graph_);
  while (edge_iter.hasNext()) {
    Edge *edge = edge_iter.next();
    Vertex *to_vertex = edge->to(graph_);
    if (searchThru(edge)) {
      if (to_vertex->onPath())
        // Back edges form feedback loops.
        recordLoop(edge, path);
      else if (to_vertex->level() <= level)
        visit(to_vertex, edge, level + level_space, level_space, path);
    }
  }

  // Levelize bidirect driver as if it was a fanout of the bidirect load.
  if (graph_delay_calc_->bidirectDrvrSlewFromLoad(from_pin)
      && !vertex->isBidirectDriver()) {
    Vertex *to_vertex = graph_->pinDrvrVertex(from_pin);
    if (to_vertex->level() <= level)
      visit(to_vertex, nullptr, level + level_space, level_space, path);
  }
  if (from)
    path.pop_back();
  vertex->setOnPath(was_on_path);
}

bool
Levelize::isDisabledLoop(Edge *edge) const
{
  return disabled_loop_edges_.contains(edge);
}

void
Levelize::setLevelIncr(Vertex *vertex,
                       Level level)
{
  debugPrint(debug_, "levelize", 2, "set level {} {}",
             vertex->to_string(this), level);
  if (vertex->level() != level) {
    if (observer_ && !batch_invalidated_)
      observer_->levelChangedBefore(vertex);
    vertex->setLevel(level);
  }
  max_level_ = std::max(level, max_level_);
  if (level >= Graph::vertex_level_max)
    criticalError(618, "maximum logic level exceeded");
}

void
Levelize::checkLevels()
{
  VertexIterator vertex_iter(graph_);
  while (vertex_iter.hasNext()) {
    Vertex *vertex = vertex_iter.next();
    Level level = vertex->level();
    VertexInEdgeIterator edge_iter1(vertex, graph_);
    while (edge_iter1.hasNext()) {
      Edge *edge = edge_iter1.next();
      Vertex *from_vertex = edge->from(graph_);
      Level from_level = from_vertex->level();
      if (searchThru(edge)
          && from_level >= level
          // Loops with no entry edges are all level zero.
          && !(from_level == 0 && level == 0))
        report_->warn(617, "level check failed {} {} -> {} {}",
                      from_vertex->name(network_), from_vertex->level(),
                      vertex->name(network_), level);
    }
  }
}

////////////////////////////////////////////////////////////////

GraphLoop::GraphLoop(EdgeSeq *edges) :
  edges_(edges),
  cut_(nullptr)
{
}

GraphLoop::GraphLoop(EdgeSeq *edges,
                     Edge *cut) :
  edges_(edges),
  cut_(cut)
{
}

GraphLoop::~GraphLoop() { delete edges_; }

bool
GraphLoop::isCombinational() const
{
  for (Edge *edge : *edges_) {
    const TimingRole *role = edge->role();
    if (!(role == TimingRole::wire() || role == TimingRole::combinational()
          || role == TimingRole::tristateEnable()
          || role == TimingRole::tristateDisable()))
      return false;
  }
  return true;
}

void
GraphLoop::report(const StaState *sta) const
{
  Graph *graph = sta->graph();
  Report *report = sta->report();
  bool first_edge = true;
  for (Edge *edge : *edges_) {
    if (first_edge)
      report->report(" {}", edge->from(graph)->to_string(sta));
    report->report(" {}", edge->to(graph)->to_string(sta));
    first_edge = false;
  }
}

}  // namespace sta
