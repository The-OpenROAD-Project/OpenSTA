// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, The OpenROAD Authors

// OpenROAD fork: lazy-indexed invalid vertex queue.

#pragma once

#include <cstddef>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "GraphClass.hh"

namespace sta {

// Queue of invalidated vertices with O(1) amortized erase via tombstones and a
// lazy Vertex* -> slot index, preserving a VertexSet-like interface for Search.
//
// Precondition: callers insert each live vertex at most once before it is
// erased or cleared (enforced by BfsIndex flags in Search).
//
// Threading contract: insert() acquires lock_ because delay-calculation and BFS
// workers invalidate vertices concurrently. erase(), empty(), clear(),
// forEach(), and eraseIf() are main-thread-only with no BFS or delay
// calculation active and do not take lock_.
//
// Memory note: the lazy index is built only after vertices_.size() exceeds
// lazy_index_threshold_ (32) and erase_count_ reaches
// lazy_index_erase_threshold_ (8) since the last reset. Once built, the index
// holds up to one map entry per live vertex (about 30 MB at 800k pending
// vertices) until count_ reaches 0, clear(), or eraseIf() releases its buckets.
class InvalidVertexQueue
{
public:
  InvalidVertexQueue() = default;
  void insert(Vertex *vertex);
  void erase(const Vertex *vertex);
  [[nodiscard]] bool empty() const { return count_ == 0; }
  void clear();

  template <typename Fn>
  void forEach(Fn &&fn) const;

  template <typename Pred>
  void eraseIf(Pred &&pred);

private:
  void resetIndex();

  static constexpr size_t lazy_index_threshold_ = 32;
  static constexpr size_t lazy_index_erase_threshold_ = 8;

  VertexSeq vertices_;
  std::unordered_map<const Vertex *, size_t> index_;
  size_t indexed_size_{0};
  size_t count_{0};
  size_t erase_count_{0};
  std::mutex lock_;
};

template <typename Fn>
void
InvalidVertexQueue::forEach(Fn &&fn) const
{
  for (Vertex *vertex : vertices_) {
    if (vertex != nullptr)
      fn(vertex);
  }
}

template <typename Pred>
void
InvalidVertexQueue::eraseIf(Pred &&pred)
{
  resetIndex();
  std::erase_if(vertices_, [this, &pred](Vertex *vertex) {
    bool remove = true;
    if (vertex != nullptr) {
      remove = pred(vertex);
      if (remove)
        --count_;
    }
    return remove;
  });
}

} // namespace sta
