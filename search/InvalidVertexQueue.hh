// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, The OpenROAD Authors

// OpenROAD fork: lazy deferred-erase invalid vertex queue.

#pragma once

#include <cstddef>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

#include "GraphClass.hh"

namespace sta {

// Queue of invalidated vertices with O(1) amortized erase via tombstones and
// deferred erase watermarks, preserving a VertexSet-like interface for Search.
//
// Precondition: callers insert each live vertex at most once and only erase
// vertices currently live in the queue (both enforced by BfsIndex flags in
// Search).
//
// Threading contract: insert() acquires lock_ because delay-calculation and BFS
// workers invalidate vertices concurrently. erase(), empty(), clear(),
// forEach(), and eraseIf() are main-thread-only with no BFS or delay
// calculation active and do not take lock_.
//
// Memory and cliff note: erases scan linearly while vertices_.size() <= 32 or
// fewer than deferred_erase_threshold_ (24) large-list erases have occurred
// since the last reset (so small lists and short delete bursts pay zero hash
// overhead). Beyond that threshold, erase() records only the deleted vertex's
// vector watermark in erased_before_ (O(1) time, O(D) space rather than O(N)),
// avoiding any O(N) index-build cliff and keeping extra memory proportional to
// deleted vertices until count_ reaches 0, clear(), or eraseIf() compacts the
// vector and releases buckets.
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
  [[nodiscard]] bool isErased(const Vertex *vertex,
                              size_t index) const;
  void resetErased();

  static constexpr size_t linear_size_threshold_ = 32;
  static constexpr size_t deferred_erase_threshold_ = 24;

  VertexSeq vertices_;
  std::unordered_map<const Vertex *, size_t> erased_before_;
  size_t count_{0};
  size_t erase_count_{0};
  std::mutex lock_;
};

inline bool
InvalidVertexQueue::isErased(const Vertex *vertex,
                             size_t index) const
{
  auto itr = erased_before_.find(vertex);
  return itr != erased_before_.end() && index < itr->second;
}

template <typename Fn>
void
InvalidVertexQueue::forEach(Fn &&fn) const
{
  if (erased_before_.empty()) {
    for (Vertex *vertex : vertices_) {
      if (vertex != nullptr)
        fn(vertex);
    }
  }
  else {
    for (size_t i = 0; i < vertices_.size(); ++i) {
      Vertex *vertex = vertices_[i];
      if (vertex != nullptr && !isErased(vertex, i))
        fn(vertex);
    }
  }
}

template <typename Pred>
void
InvalidVertexQueue::eraseIf(Pred &&pred)
{
  if (count_ == vertices_.size()) {
    std::erase_if(vertices_, std::forward<Pred>(pred));
    count_ = vertices_.size();
  }
  else if (erased_before_.empty()) {
    std::erase_if(vertices_, [&pred](Vertex *vertex) {
      return vertex == nullptr || pred(vertex);
    });
    count_ = vertices_.size();
  }
  else {
    size_t write = 0;
    for (size_t read = 0; read < vertices_.size(); ++read) {
      Vertex *vertex = vertices_[read];
      if (vertex != nullptr && !isErased(vertex, read)) {
        if (pred(vertex))
          --count_;
        else
          vertices_[write++] = vertex;
      }
    }
    vertices_.resize(write);
  }
  resetErased();
}

} // namespace sta
