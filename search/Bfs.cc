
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

#include "Bfs.hh"

#include <algorithm>
#include <atomic>
#include <cstddef>

#include "Debug.hh"
#include "DispatchQueue.hh"
#include "Graph.hh"
#include "Levelize.hh"
#include "Mutex.hh"
#include "Network.hh"
#include "Report.hh"
#include "Sdc.hh"
#include "SearchPred.hh"

namespace sta {

namespace {
// Chunk size vs. runtime is U-shaped; 8 is the smallest size at the
// bottom of the curve. Run levels below two chunks serially rather than
// scaling the serial cutoff with thread_count, which serializes narrow
// levels (e.g., 16-63 vertices) at high thread counts.
constexpr size_t bfs_chunk_size = 8;
constexpr size_t bfs_serial_threshold = 2 * bfs_chunk_size;
}  // namespace

BfsIterator::BfsIterator(BfsIndex bfs_index,
                         Level level_min,
                         Level level_max,
                         SearchPred *search_pred,
                         StaState *sta) :
  StaState(sta),
  bfs_index_(bfs_index),
  level_min_(level_min),
  level_max_(level_max),
  search_pred_(search_pred)
{
  init();
}

void
BfsIterator::init()
{
  first_level_ = level_max_;
  last_level_ = level_min_;
  ensureSize();
}

void
BfsIterator::ensureSize()
{
  if (levelize_->levelized()) {
    unsigned max_level_1 = levelize_->maxLevel() + 1;
    if (queue_.size() < max_level_1)
      queue_.resize(max_level_1);
  }
}

void
BfsIterator::clear()
{
  clear([] (Vertex *) {});
}

void
BfsIterator::clear(const VertexFn &fn)
{
  Level level = first_level_;
  while (levelLessOrEqual(level, last_level_)) {
    VertexSeq &level_vertices = queue_[level];
    for (Vertex *vertex : level_vertices) {
      if (vertex) {
        vertex->setBfsInQueue(bfs_index_, false);
        fn(vertex);
      }
    }
    level_vertices.clear();
    incrLevel(level);
  }
  init();
}

void
BfsIterator::reportEntries() const
{
  for (Level level = first_level_; levelLessOrEqual(level, last_level_);
       incrLevel(level)) {
    const VertexSeq &level_vertices = queue_[level];
    if (!level_vertices.empty()) {
      report_->report("Level {}", level);
      for (Vertex *vertex : level_vertices)
        report_->report(" {}", vertex ? vertex->to_string(this) : "NULL");
    }
  }
}

void
BfsIterator::deleteEntries(Level level)
{
  VertexSeq &level_vertices = queue_[level];
  for (Vertex *vertex : level_vertices) {
    if (vertex)
      vertex->setBfsInQueue(bfs_index_, false);
  }
  level_vertices.clear();
}

bool
BfsIterator::empty() const
{
  return levelLess(last_level_, first_level_);
}

int
BfsIterator::visit(Level to_level,
                   VertexVisitor *visitor)
{
  int visit_count = 0;
  while (levelLessOrEqual(first_level_, last_level_)
         && levelLessOrEqual(first_level_, to_level)) {
    Level level = first_level_;
    VertexSeq &level_vertices = queue_[level];
    incrLevel(first_level_);
    // Note that ArrivalVisitor::enqueueRefPinInputDelays may enqueue
    // vertices at this level so range iteration fails if the vector grows.
    while (!level_vertices.empty()) {
      Vertex *vertex = level_vertices.back();
      level_vertices.pop_back();
      if (vertex) {
        checkLevel(vertex, level);
        vertex->setBfsInQueue(bfs_index_, false);
        visitor->visit(vertex);
        visit_count++;
      }
    }
    level_vertices.clear();
  }
  return visit_count;
}

int
BfsIterator::visitParallel(Level to_level,
                           VertexVisitor *visitor)
{
  size_t thread_count = thread_count_;
  int visit_count = 0;
  if (!empty()) {
    if (thread_count <= 1)
      visit_count = visit(to_level, visitor);
    else {
      std::vector<VertexVisitor *> visitors;
      while (levelLessOrEqual(first_level_, last_level_)
             && levelLessOrEqual(first_level_, to_level)) {
        VertexSeq &level_vertices = queue_[first_level_];
        Level level = first_level_;
        incrLevel(first_level_);
        if (!level_vertices.empty()) {
          size_t vertex_count = level_vertices.size();
          if (vertex_count < bfs_serial_threshold) {
            for (Vertex *vertex : level_vertices) {
              if (vertex) {
                checkLevel(vertex, level);
                vertex->setBfsInQueue(bfs_index_, false);
                visitor->visit(vertex);
              }
            }
          }
          else {
            if (visitors.empty()) {
              visitors.reserve(thread_count);
              for (size_t k = 0; k < thread_count; k++) {
                VertexVisitor *copy = visitor->copy();
                copy->setWorkerId(static_cast<int>(k));
                visitors.push_back(copy);
              }
            }
            // ---- OpenROAD fork: BFS chunked dispatch (begin) ----
            visitLevelChunked(level_vertices, level, visitors);
            // ---- OpenROAD fork: BFS chunked dispatch (end) ----
          }
          level_vertices.clear();
          visit_count += vertex_count;
        }
      }
      for (VertexVisitor *visitor : visitors)
        delete visitor;
    }
  }
  return visit_count;
}

// ---- OpenROAD fork: BFS per-worker enqueue buffering (begin) ----
void
BfsIterator::enqueue(Vertex *vertex,
                     int worker_id)
{
  if (worker_id >= 0 && worker_id < active_worker_count_) {
    debugPrint(debug_, "bfs", 2, "enqueue {}", vertex->to_string(this));
    if (!vertex->bfsInQueue(bfs_index_)
        && vertex->trySetBfsInQueue(bfs_index_))
      worker_enqueues_[worker_id].vertices.push_back(
          {.vertex = vertex, .level = vertex->level()});
  }
  else
    enqueue(vertex);
}
// ---- OpenROAD fork: BFS per-worker enqueue buffering (end) ----

void
BfsIterator::enqueue(Vertex *vertex)
{
  debugPrint(debug_, "bfs", 2, "enqueue {}", vertex->to_string(this));
  if (!vertex->bfsInQueue(bfs_index_)
      && vertex->trySetBfsInQueue(bfs_index_)) {
    Level level = vertex->level();
    LockGuard lock(queue_lock_);
    queue_[level].push_back(vertex);

    if (levelLess(last_level_, level))
      last_level_ = level;
    if (levelLess(level, first_level_))
      first_level_ = level;
  }
}

bool
BfsIterator::inQueue(Vertex *vertex)
{
  // checkInQueue(vertex);
  return vertex->bfsInQueue(bfs_index_);
}

void
BfsIterator::checkInQueue(Vertex *vertex)
{
  Level level = vertex->level();
  if (std::cmp_greater(queue_.size(), level)) {
    for (Vertex *v : queue_[level]) {
      if (v == vertex) {
        if (vertex->bfsInQueue(bfs_index_))
          return;
        else
          debugPrint(debug_, "bfs", 1, "extra {}", vertex->to_string(this));
      }
    }
  }
  if (vertex->bfsInQueue(bfs_index_))
    debugPrint(debug_, "brs", 1, "missing {}", vertex->to_string(this));
}

void
BfsIterator::checkLevel(Vertex *vertex,
                        Level level)
{
  if (vertex->level() != level)
    report_->error(2300, "vertex {} level {} != bfs level {}",
                   vertex->to_string(this), vertex->level(), level);
}

void
BfsIterator::deleteVertexBefore(Vertex *vertex)
{
  remove(vertex);
}

// Remove by inserting null vertex pointer.
void
BfsIterator::remove(Vertex *vertex)
{
  // If the iterator has not been inited the queue will be empty.
  Level level = vertex->level();
  if (vertex->bfsInQueue(bfs_index_) && std::cmp_greater(queue_.size(), level)) {
    debugPrint(debug_, "bfs", 2, "remove {}", vertex->to_string(this));
    for (Vertex *&v : queue_[level]) {
      if (v == vertex) {
        v = nullptr;
        vertex->setBfsInQueue(bfs_index_, false);
        break;
      }
    }
  }
}

////////////////////////////////////////////////////////////////

bool
BfsIterator::hasNext()
{
  return hasNext(last_level_);
}

bool
BfsIterator::hasNext(Level to_level)
{
  findNext(to_level);
  return levelLessOrEqual(first_level_, last_level_)
      && !queue_[first_level_].empty();
}

Vertex *
BfsIterator::next()
{
  VertexSeq &level_vertices = queue_[first_level_];
  Vertex *vertex = level_vertices.back();
  level_vertices.pop_back();
  vertex->setBfsInQueue(bfs_index_, false);
  return vertex;
}

void
BfsIterator::findNext(Level to_level)
{
  while (levelLessOrEqual(first_level_, last_level_)
         && levelLessOrEqual(first_level_, to_level)) {
    VertexSeq &level_vertices = queue_[first_level_];
    // Skip null entries from deleted vertices.
    while (!level_vertices.empty()) {
      Vertex *vertex = level_vertices.back();
      if (vertex == nullptr)
        level_vertices.pop_back();
      else {
        checkLevel(vertex, first_level_);
        return;
      }
    }
    incrLevel(first_level_);
  }
}

// ---- OpenROAD fork: BFS chunked dispatch (begin) ----
void
BfsIterator::visitLevelChunked(VertexSeq &level_vertices,
                               Level level,
                               std::vector<VertexVisitor *> &visitors)
{
  // Tasks read level_vertices in place and unlocked. This relies on
  // visitors never enqueuing at the current level (they only enqueue
  // fanout/fanin, which levelize places at a higher/lower level).
  // Fan out to min(workers, vertex_count / bfs_chunk_size) tasks so narrow
  // levels wake only as many workers as needed while wide levels bound
  // queue lock acquisitions to one per worker. Each task claims chunks
  // atomically to keep fine-grained load balance across uneven vertices.
  size_t vertex_count = level_vertices.size();
  size_t num_workers = visitors.size();
  if (worker_enqueues_.size() < num_workers)
    worker_enqueues_.resize(num_workers);
  active_worker_count_ = static_cast<int>(num_workers);
  size_t num_tasks = std::min(
      num_workers, std::max<size_t>(1, vertex_count / bfs_chunk_size));
  std::atomic<size_t> next_index{0};
  BfsIndex bfs_index = bfs_index_;
  for (size_t t = 0; t < num_tasks; t++) {
    dispatch_queue_->dispatch([this, &level_vertices, vertex_count, level,
                               bfs_index, &visitors,
                               &next_index](int thread_id) {
      VertexVisitor *thread_visitor = visitors[thread_id];
      for (size_t from = next_index.fetch_add(bfs_chunk_size,
                                              std::memory_order_relaxed);
           from < vertex_count;
           from = next_index.fetch_add(bfs_chunk_size,
                                       std::memory_order_relaxed)) {
        size_t to = std::min(from + bfs_chunk_size, vertex_count);
        for (size_t i = from; i < to; i++) {
          Vertex *vertex = level_vertices[i];
          if (vertex) {
            checkLevel(vertex, level);
            vertex->setBfsInQueue(bfs_index, false);
            thread_visitor->visit(vertex);
          }
        }
      }
    });
  }
  dispatch_queue_->finishTasks();
  active_worker_count_ = 0;
  for (size_t w = 0; w < num_workers; w++) {
    std::vector<BfsEnqueuedVertex> &enq = worker_enqueues_[w].vertices;
    if (!enq.empty()) {
      for (const BfsEnqueuedVertex &ev : enq) {
        queue_[ev.level].push_back(ev.vertex);
        if (levelLess(last_level_, ev.level))
          last_level_ = ev.level;
        if (levelLess(ev.level, first_level_))
          first_level_ = ev.level;
      }
      enq.clear();
    }
  }
}
// ---- OpenROAD fork: BFS chunked dispatch (end) ----

////////////////////////////////////////////////////////////////

BfsFwdIterator::BfsFwdIterator(BfsIndex bfs_index,
                               SearchPred *search_pred,
                               StaState *sta) :
  BfsIterator(bfs_index, 0, Graph::vertex_level_max, search_pred, sta)
{
}

// clear() without saving lists to list_free_.
BfsFwdIterator::~BfsFwdIterator()
{
  for (Level level = first_level_; level <= last_level_; level++)
    deleteEntries(level);
}

void
BfsFwdIterator::incrLevel(Level &level) const
{
  level++;
}

bool
BfsFwdIterator::levelLessOrEqual(Level level1,
                                 Level level2) const
{
  return level1 <= level2;
}

bool
BfsFwdIterator::levelLess(Level level1,
                          Level level2) const
{
  return level1 < level2;
}

void
BfsFwdIterator::enqueueFanout(Vertex *vertex,
                              int worker_id)
{
  if (search_pred_->searchFrom(vertex)) {
    VertexOutEdgeIterator edge_iter(vertex, graph_);
    while (edge_iter.hasNext()) {
      Edge *edge = edge_iter.next();
      Vertex *to_vertex = edge->to(graph_);
      if (search_pred_->searchThru(edge)
          && search_pred_->searchTo(to_vertex))
        enqueue(to_vertex, worker_id);
    }
  }
}

void
BfsFwdIterator::enqueueFanout(Vertex *vertex,
                              const Mode *mode)
{
  if (search_pred_->searchFrom(vertex, mode)) {
    VertexOutEdgeIterator edge_iter(vertex, graph_);
    while (edge_iter.hasNext()) {
      Edge *edge = edge_iter.next();
      Vertex *to_vertex = edge->to(graph_);
      if (search_pred_->searchThru(edge, mode)
          && search_pred_->searchTo(to_vertex, mode))
        enqueue(to_vertex);
    }
  }
}

void
BfsFwdIterator::enqueueAdjacentVertices(Vertex *vertex)
{
  if (search_pred_->searchFrom(vertex)) {
    VertexOutEdgeIterator edge_iter(vertex, graph_);
    while (edge_iter.hasNext()) {
      Edge *edge = edge_iter.next();
      Vertex *to_vertex = edge->to(graph_);
      if (search_pred_->searchThru(edge)
          && search_pred_->searchTo(to_vertex))
        enqueue(to_vertex);
    }
  }
}

void
BfsFwdIterator::enqueueAdjacentVertices(Vertex *vertex,
                                        const Mode *mode)
{
  if (search_pred_->searchFrom(vertex, mode)) {
    VertexOutEdgeIterator edge_iter(vertex, graph_);
    while (edge_iter.hasNext()) {
      Edge *edge = edge_iter.next();
      Vertex *to_vertex = edge->to(graph_);
      if (search_pred_->searchThru(edge, mode)
          && search_pred_->searchTo(to_vertex, mode))
        enqueue(to_vertex);
    }
  }
}

////////////////////////////////////////////////////////////////

BfsBkwdIterator::BfsBkwdIterator(BfsIndex bfs_index,
                                 SearchPred *search_pred,
                                 StaState *sta) :
  BfsIterator(bfs_index, Graph::vertex_level_max, 0, search_pred, sta)
{
}

// clear() without saving lists to list_free_.
BfsBkwdIterator::~BfsBkwdIterator()
{
  for (Level level = first_level_; level >= last_level_; level--)
    deleteEntries(level);
}

void
BfsBkwdIterator::incrLevel(Level &level) const
{
  level--;
}

bool
BfsBkwdIterator::levelLessOrEqual(Level level1,
                                  Level level2) const
{
  return level1 >= level2;
}

bool
BfsBkwdIterator::levelLess(Level level1,
                           Level level2) const
{
  return level1 > level2;
}

void
BfsBkwdIterator::enqueueAdjacentVertices(Vertex *vertex)
{
  if (search_pred_->searchTo(vertex)) {
    VertexInEdgeIterator edge_iter(vertex, graph_);
    while (edge_iter.hasNext()) {
      Edge *edge = edge_iter.next();
      Vertex *from_vertex = edge->from(graph_);
      if (search_pred_->searchFrom(from_vertex)
          && search_pred_->searchThru(edge))
        enqueue(from_vertex);
    }
  }
}

void
BfsBkwdIterator::enqueueAdjacentVertices(Vertex *vertex,
                                         const Mode *mode)
{
  if (search_pred_->searchTo(vertex, mode)) {
    VertexInEdgeIterator edge_iter(vertex, graph_);
    while (edge_iter.hasNext()) {
      Edge *edge = edge_iter.next();
      Vertex *from_vertex = edge->from(graph_);
      if (search_pred_->searchFrom(from_vertex, mode)
          && search_pred_->searchThru(edge, mode))
        enqueue(from_vertex);
    }
  }
}

void
BfsBkwdIterator::enqueueFanin(Vertex *vertex,
                              int worker_id)
{
  if (search_pred_->searchTo(vertex)) {
    VertexInEdgeIterator edge_iter(vertex, graph_);
    while (edge_iter.hasNext()) {
      Edge *edge = edge_iter.next();
      Vertex *from_vertex = edge->from(graph_);
      if (search_pred_->searchFrom(from_vertex)
          && search_pred_->searchThru(edge))
        enqueue(from_vertex, worker_id);
    }
  }
}

void
BfsBkwdIterator::enqueueFanin(Vertex *vertex,
                              const Mode *mode)
{
  if (search_pred_->searchTo(vertex, mode)) {
    VertexInEdgeIterator edge_iter(vertex, graph_);
    while (edge_iter.hasNext()) {
      Edge *edge = edge_iter.next();
      Vertex *from_vertex = edge->from(graph_);
      if (search_pred_->searchFrom(from_vertex, mode)
          && search_pred_->searchThru(edge, mode))
        enqueue(from_vertex);
    }
  }
}

}  // namespace sta
