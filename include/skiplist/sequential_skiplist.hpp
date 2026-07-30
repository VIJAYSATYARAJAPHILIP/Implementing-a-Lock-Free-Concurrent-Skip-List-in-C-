#pragma once

#include <functional>
#include <optional>
#include <vector>

#include "node.hpp"
#include "random_level.hpp"

namespace skiplist {

// Single thread skip list, no atomics or locks. I wrote this first to get
// the plain skip list logic right before dealing with concurrency. The
// coarse lock benchmark baseline also reuses it.
template <typename K, typename V, typename Compare = std::less<K>>
class SequentialSkipList {
public:
    SequentialSkipList() : top_level_(0), level_gen_(), size_(0) {
        head_ = new Node<K, V>(NodeType::HEAD, kMaxLevel - 1);
        tail_ = new Node<K, V>(NodeType::TAIL, kMaxLevel - 1);
        for (int level = 0; level < kMaxLevel; ++level) {
            head_->next[level] = tail_;
        }
    }

    ~SequentialSkipList() {
        Node<K, V>* current = head_->next[0];
        while (current != tail_) {
            Node<K, V>* next = current->next[0];
            delete current;
            current = next;
        }
        delete head_;
        delete tail_;
    }

    SequentialSkipList(const SequentialSkipList&) = delete;
    SequentialSkipList& operator=(const SequentialSkipList&) = delete;

    // true if the key is new, false if it was already there and only the
    // value changed.
    bool insert(K key, V value) {
        std::vector<Node<K, V>*> preds(kMaxLevel, head_);
        Node<K, V>* candidate = find_position(key, preds);

        if (!candidate->is_tail() && equal(candidate->key, key)) {
            candidate->value = std::move(value);
            return false;
        }

        int new_level = level_gen_.generate_level();
        if (new_level > top_level_) {
            for (int level = top_level_ + 1; level <= new_level; ++level) {
                preds[level] = head_;
            }
            top_level_ = new_level;
        }

        Node<K, V>* new_node = new Node<K, V>(key, std::move(value), new_level);
        for (int level = 0; level <= new_level; ++level) {
            new_node->next[level] = preds[level]->next[level];
            preds[level]->next[level] = new_node;
        }

        ++size_;
        return true;
    }

    std::optional<V> search(const K& key) const {
        Node<K, V>* current = head_;
        for (int level = top_level_; level >= 0; --level) {
            while (!current->next[level]->is_tail() &&
                   less(current->next[level]->key, key)) {
                current = current->next[level];
            }
        }
        current = current->next[0];
        if (!current->is_tail() && equal(current->key, key)) {
            return current->value;
        }
        return std::nullopt;
    }

    bool remove(const K& key) {
        std::vector<Node<K, V>*> preds(kMaxLevel, head_);
        Node<K, V>* candidate = find_position(key, preds);

        if (candidate->is_tail() || !equal(candidate->key, key)) {
            return false;
        }

        for (int level = 0; level <= candidate->top_level; ++level) {
            if (preds[level]->next[level] == candidate) {
                preds[level]->next[level] = candidate->next[level];
            }
        }

        while (top_level_ > 0 && head_->next[top_level_] == tail_) {
            --top_level_;
        }

        delete candidate;
        --size_;
        return true;
    }

    size_t size() const { return size_; }

private:
    // Fills preds with the last node before key at each level. Returns the
    // first level 0 node that is not before key, which may be the match,
    // a bigger key, or tail.
    Node<K, V>* find_position(const K& key, std::vector<Node<K, V>*>& preds) const {
        Node<K, V>* current = head_;
        for (int level = top_level_; level >= 0; --level) {
            while (!current->next[level]->is_tail() &&
                   less(current->next[level]->key, key)) {
                current = current->next[level];
            }
            preds[level] = current;
        }
        return current->next[0];
    }

    bool less(const K& a, const K& b) const { return comp_(a, b); }
    bool equal(const K& a, const K& b) const { return !comp_(a, b) && !comp_(b, a); }

    Node<K, V>* head_;
    Node<K, V>* tail_;
    int top_level_; // highest level currently in use, starts at 0
    RandomLevelGenerator level_gen_;
    Compare comp_;
    size_t size_;
};

} // namespace skiplist
