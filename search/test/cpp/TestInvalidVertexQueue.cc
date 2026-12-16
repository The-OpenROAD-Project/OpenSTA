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

std::vector<const Vertex *>
collectLiveOrder(const InvalidVertexQueue &queue)
{
  std::vector<const Vertex *> live;
  queue.forEach([&live](Vertex *vertex) { live.push_back(vertex); });
  return live;
}

std::unordered_set<const Vertex *>
collectLive(const InvalidVertexQueue &queue)
{
  std::unordered_set<const Vertex *> live;
  queue.forEach([&live](Vertex *vertex) { live.insert(vertex); });
  return live;
}

void
enterDeferredMode(std::vector<Vertex> &vertices,
                  InvalidVertexQueue &queue)
{
  for (Vertex &vertex : vertices)
    queue.insert(&vertex);
  // 24 large-list linear erases exhaust deferred_erase_threshold_.
  for (size_t i = 0; i < 24; ++i)
    queue.erase(&vertices[i]);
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

TEST(InvalidVertexQueueTest, SmallErasesAndThresholdDrain)
{
  // Erases while size <= 32 must not count toward deferred_erase_threshold_.
  std::vector<Vertex> vertices(80);
  InvalidVertexQueue queue;
  for (size_t i = 0; i < 30; ++i)
    queue.insert(&vertices[i]);
  for (size_t i = 0; i < 29; ++i)
    queue.erase(&vertices[i]);
  EXPECT_EQ(collectLive(queue).size(), 1u);

  // Grow past 32 and exercise both linear (<24) and deferred (>=24) erases.
  for (size_t i = 30; i < 80; ++i)
    queue.insert(&vertices[i]);
  for (size_t i = 30; i < 50; ++i)
    queue.erase(&vertices[i]);
  EXPECT_EQ(collectLive(queue).size(), 31u);

  queue.erase(&vertices[29]);
  for (size_t i = 50; i < 80; ++i)
    queue.erase(&vertices[i]);
  EXPECT_TRUE(queue.empty());
  EXPECT_TRUE(collectLive(queue).empty());
}

TEST(InvalidVertexQueueTest, InsertAndEraseAfterDeferredActiveWithRecycledAddresses)
{
  // Enter deferred-erase mode (>32 entries, >24 erases while queue stays
  // non-empty), re-insert recycled freed addresses and brand-new addresses
  // while deferred erases are live, verify exact insertion order and watermark
  // updates on second erase of recycled addresses, and drain to empty.
  std::vector<Vertex> vertices(80);
  InvalidVertexQueue queue;
  for (size_t i = 0; i < 64; ++i)
    queue.insert(&vertices[i]);

  // Erase 30 entries (>24 threshold) so deferred mode is active with 34 live.
  for (size_t i = 0; i < 30; ++i)
    queue.erase(&vertices[i]);
  EXPECT_FALSE(queue.empty());

  // Re-insert the 30 recycled addresses and 16 new addresses while deferred
  // erases are active.
  for (size_t i = 0; i < 30; ++i)
    queue.insert(&vertices[i]);
  for (size_t i = 64; i < 80; ++i)
    queue.insert(&vertices[i]);

  std::vector<const Vertex *> order = collectLiveOrder(queue);
  ASSERT_EQ(order.size(), 80u);
  for (size_t i = 0; i < 34; ++i)
    EXPECT_EQ(order[i], &vertices[30 + i]);
  for (size_t i = 0; i < 30; ++i)
    EXPECT_EQ(order[34 + i], &vertices[i]);
  for (size_t i = 0; i < 16; ++i)
    EXPECT_EQ(order[64 + i], &vertices[64 + i]);

  // Re-erase vertices[24..29] (which already had deferred watermarks in
  // erased_before_) and verify their updated watermarks hide the recycled
  // copies from live iteration before draining the rest.
  for (size_t i = 24; i < 30; ++i)
    queue.erase(&vertices[i]);
  EXPECT_EQ(collectLive(queue).size(), 74u);

  for (size_t i = 0; i < 24; ++i)
    queue.erase(&vertices[i]);
  for (size_t i = 30; i < 80; ++i)
    queue.erase(&vertices[i]);
  EXPECT_TRUE(queue.empty());
  EXPECT_TRUE(collectLive(queue).empty());
}

TEST(InvalidVertexQueueTest, EraseIfCompactsDeferredErasesAndResetsState)
{
  std::vector<Vertex> vertices(64);
  InvalidVertexQueue queue;
  for (Vertex &vertex : vertices)
    queue.insert(&vertex);

  // Enter deferred-erase mode (30 erases > 24 threshold).
  for (size_t i = 0; i < 30; ++i)
    queue.erase(&vertices[i]);

  // Re-insert one recycled address before eraseIf so both dead and live copies
  // exist when eraseIf compacts.
  queue.insert(&vertices[0]);

  // Remove even-indexed remaining vertices (plus recycled vertices[0]) via eraseIf.
  std::unordered_set<const Vertex *> to_remove;
  to_remove.insert(&vertices[0]);
  for (size_t i = 30; i < 64; i += 2)
    to_remove.insert(&vertices[i]);
  queue.eraseIf([&to_remove](Vertex *vertex) {
    return to_remove.contains(vertex);
  });

  std::unordered_set<const Vertex *> live = collectLive(queue);
  EXPECT_EQ(live.size(), 17u);
  for (size_t i = 31; i < 64; i += 2)
    EXPECT_TRUE(live.contains(&vertices[i]));

  // Erase the rest and confirm clean drain to empty.
  for (size_t i = 31; i < 64; i += 2)
    queue.erase(&vertices[i]);
  EXPECT_TRUE(queue.empty());
  EXPECT_TRUE(collectLive(queue).empty());
}

TEST(InvalidVertexQueueTest, EraseIfWithoutDeferredErases)
{
  std::vector<Vertex> vertices(40);
  InvalidVertexQueue queue;
  for (Vertex &vertex : vertices)
    queue.insert(&vertex);

  // Zero-erase fast path (count_ == vertices_.size()).
  std::unordered_set<const Vertex *> even;
  for (size_t i = 0; i < 40; i += 2)
    even.insert(&vertices[i]);
  queue.eraseIf([&even](Vertex *vertex) { return even.contains(vertex); });
  std::vector<const Vertex *> live = collectLiveOrder(queue);
  ASSERT_EQ(live.size(), 20u);
  for (size_t i = 0; i < 20; ++i)
    EXPECT_EQ(live[i], &vertices[2 * i + 1]);

  // Linear-tombstone path (erased_before_.empty() with tombstones).
  queue.erase(&vertices[1]);
  queue.erase(&vertices[3]);
  queue.eraseIf([&vertices](Vertex *vertex) {
    return vertex == &vertices[5] || vertex == &vertices[7];
  });
  live = collectLiveOrder(queue);
  ASSERT_EQ(live.size(), 16u);
  for (size_t i = 0; i < 16; ++i)
    EXPECT_EQ(live[i], &vertices[2 * (i + 4) + 1]);

  queue.eraseIf([](Vertex *) { return true; });
  EXPECT_TRUE(queue.empty());
  EXPECT_TRUE(collectLive(queue).empty());
}

TEST(InvalidVertexQueueTest, DeferredEraseOfLastInsertedVertex)
{
  std::vector<Vertex> vertices(100);
  InvalidVertexQueue queue;
  enterDeferredMode(vertices, queue);
  queue.erase(&vertices[99]);
  std::vector<const Vertex *> live = collectLiveOrder(queue);
  EXPECT_EQ(live.size(), 75u);
  for (const Vertex *vertex : live)
    EXPECT_NE(vertex, &vertices[99]);
}

TEST(InvalidVertexQueueTest, RecycledAddressInsertedRightAfterDeferredErase)
{
  std::vector<Vertex> vertices(100);
  InvalidVertexQueue queue;
  enterDeferredMode(vertices, queue);
  queue.erase(&vertices[50]);   // watermark = 100
  queue.insert(&vertices[50]);  // recycled address lands in slot 100
  std::vector<const Vertex *> live = collectLiveOrder(queue);
  ASSERT_EQ(live.size(), 76u);
  EXPECT_EQ(live.back(), &vertices[50]);
  queue.eraseIf([](Vertex *) { return true; });
  EXPECT_TRUE(queue.empty());
}

TEST(InvalidVertexQueueTest, ClearAndReuseAcrossDeferredCycles)
{
  std::vector<Vertex> vertices(64);
  InvalidVertexQueue queue;
  for (int cycle = 0; cycle < 2; ++cycle) {
    for (Vertex &vertex : vertices)
      queue.insert(&vertex);
    for (size_t i = 0; i < 30; ++i)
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
