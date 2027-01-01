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

#pragma once

#include <stack>
#include <unordered_map>
#include <utility>
#include <vector>

#include "Graph.hh"
#include "StaState.hh"
#include "sta/LevelizeObserver.hh"

namespace sta {

class SearchPred;
class GraphLoop;

using VertexEdgeIterPair = std::pair<Vertex*,VertexOutEdgeIterator*>;
using FindBackEdgesStack = std::stack<VertexEdgeIterPair>;
using GraphLoopSeq = std::vector<GraphLoop*>;

class Levelize : public StaState
{
public:
  Levelize(StaState *sta);
  ~Levelize() override;
  // Space between initially assigned levels that is filled in by
  // incremental levelization.  Set level space before levelization.
  void setLevelSpace(Level space);
  bool levelized() { return levels_valid_; }
  void ensureLevelized();
  void invalid();
  // Levels downstream from vertex are invalid.
  void relevelizeFrom(Vertex *vertex);
  void deleteVertexBefore(Vertex *vertex);
  void deleteEdgeBefore(Edge *edge);
  int maxLevel() const { return max_level_; }
  // Vertices with no fanin edges.
  void ensureRoots();
  const VertexSet &roots() const { return roots_; }
  bool isRoot(Vertex *vertex);
  bool hasFanout(Vertex *vertex);
  bool searchThru(Edge *edge);
  // Reset to virgin state.
  void clear();
  void ensureBackEdges();
  // Edge is disabled to break combinational loops.
  bool isDisabledLoop(Edge *edge) const;
  // Only valid when levels are valid.
  GraphLoopSeq &loops() { return loops_; }
  // Set the observer for level changes.
  void setObserver(LevelizeObserver *observer);
  void checkLevels();
  // Public for regression testing.
  void findLevels();

protected:
  VertexSeq sortedRootsWithFanout();
  VertexSeq findTopologicalOrder();
  void assignLevels(VertexSeq &topo_sorted);
  void findBackEdges();
  void recordLoop(Edge *edge,
                  EdgeSeq &path);
  EdgeSeq *loopEdges(EdgeSeq &path,
                     Edge *closing_edge);
  EdgeSet findBackEdges(EdgeSeq &path,
                        FindBackEdgesStack &stack);
  void findCycleBackEdges();
  VertexSeq findUnvisitedVertices();
  void relevelize();
  void visit(Vertex *vertex,
             Edge *from,
             Level level,
             Level level_space,
             EdgeSeq &path);
  void setLevel(Vertex  *vertex,
                Level level);
  void setLevelIncr(Vertex  *vertex,
                    Level level);
  void clearLoopEdges();
  void addLoop(GraphLoop *loop,
               bool cut_changed,
               const EdgeSet *deleted_edges,
               Vertex *deleted_vertex);
  void removeLoop(GraphLoop *loop);
  void removeLoopsForEdges(const EdgeSet &deleted_edges,
                           Vertex *deleted_vertex);
  bool findLoopPath(Vertex *start,
                    Vertex *target,
                    const EdgeSet &deleted_edges,
                    Edge *single_deleted_edge,
                    Vertex *deleted_vertex,
                    EdgeSeq &path);
  // Invalidate arrivals/requireds across a loop edge when its cut changes.
  void loopEdgeChanged(Edge *edge);
  void deleteLoops();
  void reportPath(EdgeSeq &path) const;

  bool levelized_{false};
  bool levels_valid_{false};
  bool batch_invalidate_pending_{false};
  bool batch_invalidated_{false};
  Level max_level_{0};
  Level level_space_{10};
  VertexSet roots_;
  VertexSet relevelize_from_;
  bool back_edges_valid_{false};
  GraphLoopSeq loops_;
  std::unordered_map<Edge*, GraphLoopSeq> edge_loops_;
  std::unordered_map<Edge*, GraphLoopSeq> cut_loops_;
  EdgeSet disabled_loop_edges_;
  std::vector<Vertex*> loop_path_queue_;
  std::vector<Edge*> loop_path_parent_;
  std::vector<unsigned> loop_path_stamp_;
  unsigned loop_path_stamp_next_{1};
  LevelizeObserver *observer_{nullptr};
};

// Loops broken by levelization may not necessarily be combinational.
// For example, a register/latch output can feed back to a gated clock
// enable on the register/latch clock.
class GraphLoop
{
public:
  GraphLoop(EdgeSeq *edges);
  ~GraphLoop();
  EdgeSeq *edges() { return edges_; }
  bool isCombinational() const;
  void report(const StaState *sta) const;

private:
  friend class Levelize;
  GraphLoop(EdgeSeq *edges,
            Edge *cut);
  Edge *cut() const { return cut_; }
  EdgeSeq *edges_;
  Edge *cut_;
};

} // namespace sta
