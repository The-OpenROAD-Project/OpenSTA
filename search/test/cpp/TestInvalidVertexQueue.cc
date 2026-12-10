// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, The OpenROAD Authors

// OpenROAD fork: unit tests for InvalidVertexQueue.

#include <gtest/gtest.h>

#include <cstddef>
#include <thread>
#include <unordered_set>
#include <vector>

#include "Graph.hh"
#include "search/InvalidVertexQueue.hh"

namespace sta {

namespace {

std::unordered_set<const Vertex *>
collectLive(const InvalidVertexQueue &queue)
{
  std::unordered_set<const Vertex *> live;
  queue.forEach([&live](Vertex *vertex) { live.insert(vertex); });
  return live;
}

} // namespace

TEST(InvalidVertexQueueTest, LinearPathDrainToEmpty)
{
  std::vector<Vertex> vertices(16);
  InvalidVertexQueue queue;
  EXPECT_TRUE(queue.empty());

  for (Vertex &vertex : vertices)
    queue.insert(&vertex);
  EXPECT_FALSE(queue.empty());
  EXPECT_EQ(collectLive(queue).size(), 16u);

  for (Vertex &vertex : vertices)
    queue.erase(&vertex);
  EXPECT_TRUE(queue.empty());
  EXPECT_TRUE(collectLive(queue).empty());
}

TEST(InvalidVertexQueueTest, EraseThresholdAndIndexedDrain)
{
  std::vector<Vertex> vertices(64);
  InvalidVertexQueue queue;
  for (Vertex &vertex : vertices)
    queue.insert(&vertex);

  // First 7 erases stay on the linear path; subsequent erases build the index.
  for (size_t i = 0; i < 7; ++i)
    queue.erase(&vertices[i]);
  EXPECT_FALSE(queue.empty());
  EXPECT_EQ(collectLive(queue).size(), 57u);

  for (size_t i = 7; i < vertices.size(); ++i)
    queue.erase(&vertices[i]);
  EXPECT_TRUE(queue.empty());
  EXPECT_TRUE(collectLive(queue).empty());
}

TEST(InvalidVertexQueueTest, InsertAndEraseAfterIndexBuiltWithRecycledAddresses)
{
  // Build the lazy index (>32 entries, >=8 erases while queue stays non-empty),
  // insert both recycled freed addresses and brand-new addresses while the
  // index is live, then erase everything and verify the queue drains to empty.
  std::vector<Vertex> vertices(80);
  InvalidVertexQueue queue;
  for (size_t i = 0; i < 64; ++i)
    queue.insert(&vertices[i]);

  // Erase 10 entries to force lazy index build while 54 entries remain live.
  for (size_t i = 0; i < 10; ++i)
    queue.erase(&vertices[i]);
  EXPECT_FALSE(queue.empty());

  // Re-insert the 10 recycled addresses and 16 new addresses past indexed_size.
  for (size_t i = 0; i < 10; ++i)
    queue.insert(&vertices[i]);
  for (size_t i = 64; i < 80; ++i)
    queue.insert(&vertices[i]);
  EXPECT_EQ(collectLive(queue).size(), 80u);

  // Erase all 80 live entries (original, recycled, and newly appended).
  for (size_t i = 0; i < 80; ++i)
    queue.erase(&vertices[i]);
  EXPECT_TRUE(queue.empty());
  EXPECT_TRUE(collectLive(queue).empty());
}

TEST(InvalidVertexQueueTest, EraseIfCompactsTombstonesAndResetsIndex)
{
  std::vector<Vertex> vertices(64);
  InvalidVertexQueue queue;
  for (Vertex &vertex : vertices)
    queue.insert(&vertex);

  // Build the index with 10 tombstones.
  for (size_t i = 0; i < 10; ++i)
    queue.erase(&vertices[i]);

  // Remove even-indexed remaining vertices via eraseIf.
  std::unordered_set<const Vertex *> to_remove;
  for (size_t i = 10; i < 64; i += 2)
    to_remove.insert(&vertices[i]);
  queue.eraseIf([&to_remove](Vertex *vertex) {
    return to_remove.contains(vertex);
  });

  std::unordered_set<const Vertex *> live = collectLive(queue);
  EXPECT_EQ(live.size(), 27u);
  for (size_t i = 11; i < 64; i += 2)
    EXPECT_TRUE(live.contains(&vertices[i]));

  // Erase the rest and confirm clean drain to empty.
  for (size_t i = 11; i < 64; i += 2)
    queue.erase(&vertices[i]);
  EXPECT_TRUE(queue.empty());
  EXPECT_TRUE(collectLive(queue).empty());
}

TEST(InvalidVertexQueueTest, ClearAndReuseAcrossIndexedCycles)
{
  std::vector<Vertex> vertices(48);
  InvalidVertexQueue queue;
  for (int cycle = 0; cycle < 2; ++cycle) {
    for (Vertex &vertex : vertices)
      queue.insert(&vertex);
    for (size_t i = 0; i < 12; ++i)
      queue.erase(&vertices[i]);
    EXPECT_FALSE(queue.empty());
    queue.clear();
    EXPECT_TRUE(queue.empty());
    EXPECT_TRUE(collectLive(queue).empty());
  }
}

TEST(InvalidVertexQueueTest, ConcurrentInsert)
{
  constexpr size_t thread_count = 4;
  constexpr size_t per_thread = 50;
  std::vector<Vertex> vertices(thread_count * per_thread);
  InvalidVertexQueue queue;

  std::vector<std::thread> threads;
  threads.reserve(thread_count);
  for (size_t t = 0; t < thread_count; ++t) {
    threads.emplace_back([&queue, &vertices, t]() {
      for (size_t i = 0; i < per_thread; ++i)
        queue.insert(&vertices[t * per_thread + i]);
    });
  }
  for (std::thread &thread : threads)
    thread.join();

  EXPECT_EQ(collectLive(queue).size(), thread_count * per_thread);
  for (Vertex &vertex : vertices)
    queue.erase(&vertex);
  EXPECT_TRUE(queue.empty());
}

} // namespace sta
