// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, The OpenROAD Authors

// OpenROAD fork: lazy deferred-erase invalid vertex queue.

#include "InvalidVertexQueue.hh"

#include <algorithm>
#include <cstddef>
#include <unordered_map>

#include "GraphClass.hh"
#include "Mutex.hh"

namespace sta {

void
InvalidVertexQueue::insert(Vertex *vertex)
{
  LockGuard lock(lock_);
  vertices_.push_back(vertex);
  ++count_;
}

void
InvalidVertexQueue::erase(const Vertex *vertex)
{
  if (erased_before_.empty()
      && (vertices_.size() <= linear_size_threshold_
          || erase_count_ < deferred_erase_threshold_)) {
    if (vertices_.size() > linear_size_threshold_)
      ++erase_count_;
    auto itr = std::ranges::find(vertices_, vertex);
    if (itr != vertices_.end()) {
      *itr = nullptr;
      --count_;
    }
    if (count_ == 0) {
      vertices_.clear();
      erase_count_ = 0;
    }
  }
  else {
    erased_before_.insert_or_assign(vertex, vertices_.size());
    --count_;
    if (count_ == 0) {
      vertices_.clear();
      resetErased();
    }
  }
}

void
InvalidVertexQueue::clear()
{
  vertices_.clear();
  resetErased();
  count_ = 0;
}

void
InvalidVertexQueue::resetErased()
{
  if (!erased_before_.empty())
    std::unordered_map<const Vertex *, size_t>().swap(erased_before_);
  erase_count_ = 0;
}

} // namespace sta
