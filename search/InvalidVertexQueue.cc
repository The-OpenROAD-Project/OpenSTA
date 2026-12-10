// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, The OpenROAD Authors

// OpenROAD fork: lazy-indexed invalid vertex queue.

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
  if (indexed_size_ == 0
      && (vertices_.size() <= lazy_index_threshold_
          || erase_count_ < lazy_index_erase_threshold_)) {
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
    if (indexed_size_ < vertices_.size()) {
      if (indexed_size_ == 0)
        index_.reserve(count_);
      for (; indexed_size_ < vertices_.size(); ++indexed_size_) {
        if (vertices_[indexed_size_] != nullptr)
          index_.emplace(vertices_[indexed_size_], indexed_size_);
      }
    }
    auto itr = index_.find(vertex);
    if (itr != index_.end()) {
      vertices_[itr->second] = nullptr;
      index_.erase(itr);
      --count_;
    }
    if (count_ == 0) {
      vertices_.clear();
      resetIndex();
    }
  }
}

void
InvalidVertexQueue::clear()
{
  vertices_.clear();
  resetIndex();
  count_ = 0;
}

void
InvalidVertexQueue::resetIndex()
{
  if (indexed_size_ != 0) {
    std::unordered_map<const Vertex *, size_t>().swap(index_);
    indexed_size_ = 0;
  }
  erase_count_ = 0;
}

} // namespace sta
