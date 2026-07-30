#pragma once

#include <mutex>
#include <optional>

#include "skiplist/sequential_skiplist.hpp"

namespace skiplist {

// Worst baseline for the benchmark. One mutex held for the whole call, so
// only one thread touches the list at a time no matter how many are
// waiting. Here to have something obviously worse to compare against.
template <typename K, typename V, typename Compare = std::less<K>>
class CoarseLockSkipList {
public:
    bool insert(K key, V value) {
        std::lock_guard<std::mutex> lock(mutex_);
        return inner_.insert(std::move(key), std::move(value));
    }

    std::optional<V> search(const K& key) const {
        std::lock_guard<std::mutex> lock(mutex_);
        return inner_.search(key);
    }

    bool remove(const K& key) {
        std::lock_guard<std::mutex> lock(mutex_);
        return inner_.remove(key);
    }

    std::size_t approx_size() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return inner_.size();
    }

private:
    mutable std::mutex mutex_;
    SequentialSkipList<K, V, Compare> inner_;
};

} // namespace skiplist
