// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, The OpenROAD Authors

// OpenROAD fork: unit tests for parallel BFS enqueue buffering.

#include <gtest/gtest.h>
#include <tcl.h>

#include <atomic>
#include <cstddef>
#include <vector>

#include "Bfs.hh"
#include "Graph.hh"
#include "search/Levelize.hh"
#include "ReportTcl.hh"
#include "SearchPred.hh"
#include "Sta.hh"
#include "VertexVisitor.hh"

namespace sta {

namespace {

class CountingFwdVisitor : public VertexVisitor
{
public:
  CountingFwdVisitor(BfsFwdIterator *iter,
                     Graph *graph,
                     std::vector<std::atomic<int>> *counts,
                     bool mix_direct,
                     int override_worker_id = -2) :
    iter_(iter),
    graph_(graph),
    counts_(counts),
    mix_direct_(mix_direct),
    override_worker_id_(override_worker_id)
  {
  }

  VertexVisitor *copy() const override
  {
    return new CountingFwdVisitor(
        iter_, graph_, counts_, mix_direct_, override_worker_id_);
  }

  void visit(Vertex *vertex) override
  {
    (*counts_)[graph_->id(vertex)].fetch_add(1, std::memory_order_relaxed);
    if (override_worker_id_ != -2)
      iter_->enqueueFanout(vertex, override_worker_id_);
    else if (mix_direct_ && (workerId() & 1) != 0)
      iter_->enqueueFanout(vertex);
    else
      iter_->enqueueFanout(vertex, workerId());
  }

private:
  BfsFwdIterator *iter_;
  Graph *graph_;
  std::vector<std::atomic<int>> *counts_;
  bool mix_direct_;
  int override_worker_id_;
};

class CountingBkwdVisitor : public VertexVisitor
{
public:
  CountingBkwdVisitor(BfsBkwdIterator *iter,
                      Graph *graph,
                      std::vector<std::atomic<int>> *counts) :
    iter_(iter),
    graph_(graph),
    counts_(counts)
  {
  }

  VertexVisitor *copy() const override
  {
    return new CountingBkwdVisitor(iter_, graph_, counts_);
  }

  void visit(Vertex *vertex) override
  {
    (*counts_)[graph_->id(vertex)].fetch_add(1, std::memory_order_relaxed);
    iter_->enqueueFanin(vertex, workerId());
  }

private:
  BfsBkwdIterator *iter_;
  Graph *graph_;
  std::vector<std::atomic<int>> *counts_;
};

class BfsParallelEnqueueTest : public ::testing::Test
{
protected:
  void SetUp() override
  {
    interp_ = Tcl_CreateInterp();
    initSta();
    sta_ = new Sta;
    Sta::setSta(sta_);
    sta_->makeComponents();
    ReportTcl *report = dynamic_cast<ReportTcl *>(sta_->report());
    if (report)
      report->setTclInterp(interp_);

    ASSERT_NE(sta_->readLiberty("examples/sky130hd_tt.lib.gz", false), nullptr);
    ASSERT_TRUE(sta_->readVerilog("examples/gcd_sky130hd.v.gz"));
    ASSERT_TRUE(sta_->linkDesign("gcd", true));
    sta_->ensureGraph();
    sta_->ensureLevelized();
  }

  void TearDown() override
  {
    deleteAllMemory();
    sta_ = nullptr;
    if (interp_)
      Tcl_DeleteInterp(interp_);
  }

  std::vector<int> runFwd(BfsFwdIterator &bfs,
                          int threads,
                          bool mix_direct,
                          int &visit_count,
                          int override_worker_id = -2)
  {
    sta_->setThreadCount(threads);
    bfs.copyState(sta_);
    bfs.clear();
    for (Vertex *root : sta_->levelize()->roots())
      bfs.enqueue(root);

    Graph *graph = sta_->graph();
    size_t max_idx = 0;
    VertexIterator v_iter(graph);
    while (v_iter.hasNext()) {
      VertexId id = graph->id(v_iter.next());
      if (id >= max_idx)
        max_idx = id + 1;
    }

    std::vector<std::atomic<int>> counts(max_idx);
    for (std::atomic<int> &c : counts)
      c.store(0, std::memory_order_relaxed);

    CountingFwdVisitor visitor(
        &bfs, graph, &counts, mix_direct, override_worker_id);
    visit_count = bfs.visitParallel(Graph::vertex_level_max, &visitor);

    std::vector<int> result(max_idx, 0);
    for (size_t i = 0; i < max_idx; i++)
      result[i] = counts[i].load(std::memory_order_relaxed);
    return result;
  }

  std::vector<int> runBkwd(BfsBkwdIterator &bfs,
                           SearchPred &pred,
                           int threads,
                           int &visit_count)
  {
    sta_->setThreadCount(threads);
    bfs.copyState(sta_);
    bfs.clear();
    Graph *graph = sta_->graph();
    size_t max_idx = 0;
    VertexIterator v_iter(graph);
    while (v_iter.hasNext()) {
      Vertex *v = v_iter.next();
      VertexId id = graph->id(v);
      if (id >= max_idx)
        max_idx = id + 1;
      if (v->level() > 0) {
        bool has_fanout = false;
        VertexOutEdgeIterator edge_iter(v, graph);
        while (!has_fanout && edge_iter.hasNext()) {
          Edge *edge = edge_iter.next();
          if (pred.searchThru(edge) && pred.searchTo(edge->to(graph)))
            has_fanout = true;
        }
        if (!has_fanout)
          bfs.enqueue(v);
      }
    }

    std::vector<std::atomic<int>> counts(max_idx);
    for (std::atomic<int> &c : counts)
      c.store(0, std::memory_order_relaxed);

    CountingBkwdVisitor visitor(&bfs, graph, &counts);
    visit_count = bfs.visitParallel(0, &visitor);

    std::vector<int> result(max_idx, 0);
    for (size_t i = 0; i < max_idx; i++)
      result[i] = counts[i].load(std::memory_order_relaxed);
    return result;
  }

  Tcl_Interp *interp_{nullptr};
  Sta *sta_{nullptr};
};

TEST_F(BfsParallelEnqueueTest, ForwardAndBackwardVisitExactOnce)
{
  SearchPred1 pred(sta_);
  BfsFwdIterator fwd(BfsIndex::other, &pred, sta_);
  int ref_fwd_count = 0;
  std::vector<int> ref_fwd = runFwd(fwd, 1, false, ref_fwd_count);
  ASSERT_GT(ref_fwd_count, 500);

  for (int rep = 0; rep < 3; rep++) {
    for (int threads : {3, 5, 7, 8, 16}) {
      int count = 0;
      std::vector<int> got = runFwd(fwd, threads, false, count);
      EXPECT_EQ(count, ref_fwd_count);
      EXPECT_EQ(got, ref_fwd);
      for (int v : got)
        EXPECT_LE(v, 1);
    }
  }

  BfsBkwdIterator bkwd(BfsIndex::other, &pred, sta_);
  int ref_bkwd_count = 0;
  std::vector<int> ref_bkwd = runBkwd(bkwd, pred, 1, ref_bkwd_count);
  ASSERT_GT(ref_bkwd_count, 500);

  for (int rep = 0; rep < 3; rep++) {
    for (int threads : {3, 5, 7, 8, 16}) {
      int count = 0;
      std::vector<int> got = runBkwd(bkwd, pred, threads, count);
      EXPECT_EQ(count, ref_bkwd_count);
      EXPECT_EQ(got, ref_bkwd);
      for (int v : got)
        EXPECT_LE(v, 1);
    }
  }
}

TEST_F(BfsParallelEnqueueTest, MixedBufferedAndDirectEnqueue)
{
  SearchPred1 pred(sta_);
  BfsFwdIterator fwd(BfsIndex::other, &pred, sta_);
  int ref_count = 0;
  std::vector<int> ref = runFwd(fwd, 1, false, ref_count);

  for (int rep = 0; rep < 3; rep++) {
    int count = 0;
    std::vector<int> got = runFwd(fwd, 8, true, count);
    EXPECT_EQ(count, ref_count);
    EXPECT_EQ(got, ref);
  }
}

TEST_F(BfsParallelEnqueueTest, InactiveAndShrunkWorkerFallback)
{
  SearchPred1 pred(sta_);
  BfsFwdIterator fwd(BfsIndex::other, &pred, sta_);
  int ref_count = 0;
  std::vector<int> ref = runFwd(fwd, 1, false, ref_count);

  int wide_count = 0;
  runFwd(fwd, 8, false, wide_count);
  EXPECT_EQ(wide_count, ref_count);

  int shrunk_count = 0;
  std::vector<int> shrunk = runFwd(fwd, 4, false, shrunk_count, 5);
  EXPECT_EQ(shrunk_count, ref_count);
  EXPECT_EQ(shrunk, ref);

  std::vector<Vertex *> roots;
  for (Vertex *root : sta_->levelize()->roots()) {
    if (roots.size() < 3)
      roots.push_back(root);
  }
  ASSERT_EQ(roots.size(), 3u);

  fwd.clear();
  fwd.enqueue(roots[0], 0);
  fwd.enqueue(roots[1], -1);
  fwd.enqueue(roots[2], 999);
  int popped = 0;
  while (fwd.hasNext()) {
    EXPECT_NE(fwd.next(), nullptr);
    popped++;
  }
  EXPECT_EQ(popped, 3);
}

} // namespace
} // namespace sta
