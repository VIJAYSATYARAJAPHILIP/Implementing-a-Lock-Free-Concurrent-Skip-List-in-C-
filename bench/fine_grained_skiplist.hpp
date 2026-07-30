#pragma once

#include <algorithm>
#include <atomic>
#include <functional>
#include <mutex>
#include <optional>
#include <vector>

#include "skiplist/node.hpp"
#include "skiplist/random_level.hpp"

namespace skiplist {

// Middle baseline, the lazy skip list pattern. One mutex per node, so
// threads working on far apart keys do not block each other. search takes
// no lock at all, insert and remove lock only the nodes they change.
//
// Deadlock avoidance: an operation needing several locks collects every
// node it will touch, sorts them by address, and locks in that order.
// Both insert and remove follow the same rule, so two operations can
// never each hold the lock the other one wants.
//
// Removed nodes are unlinked but never freed. This structure only exists
// as a benchmark comparison point, and writing a second reclamation
// scheme for it would just repeat work. It does not affect the throughput
// or latency numbers, which is all it is used for.
//
// Key and value never change after fully_linked is set, same as the lock
// free version, since search reads them without a lock.
template <typename K, typename V>
struct FineGrainedNode {
    NodeType type;
    K key;
    V value;
    int top_level;
    std::vector<std::atomic<FineGrainedNode*>> next;
    std::mutex node_lock;
    std::atomic<bool> marked{false};
    std::atomic<bool> fully_linked{false};

    FineGrainedNode(K k, V v, int level)
        : type(NodeType::NORMAL), key(std::move(k)), value(std::move(v)), top_level(level),
          next(static_cast<std::size_t>(level) + 1) {
        for (auto& n : next) {
            n.store(nullptr, std::memory_order_relaxed);
        }
    }

    FineGrainedNode(NodeType sentinel_type, int max_level)
        : type(sentinel_type), key(K{}), value(V{}), top_level(max_level),
          next(static_cast<std::size_t>(max_level) + 1) {
        for (auto& n : next) {
            n.store(nullptr, std::memory_order_relaxed);
        }
    }

    bool is_head() const { return type == NodeType::HEAD; }
    bool is_tail() const { return type == NodeType::TAIL; }

    FineGrainedNode(const FineGrainedNode&) = delete;
    FineGrainedNode& operator=(const FineGrainedNode&) = delete;
};

template <typename K, typename V, typename Compare = std::less<K>>
class FineGrainedSkipList {
private:
    using Node = FineGrainedNode<K, V>;

public:
    FineGrainedSkipList() : level_gen_(), approx_size_(0) {
        head_ = new Node(NodeType::HEAD, kMaxLevel - 1);
        tail_ = new Node(NodeType::TAIL, kMaxLevel - 1);
        for (int level = 0; level < kMaxLevel; ++level) {
            head_->next[static_cast<std::size_t>(level)].store(tail_, std::memory_order_relaxed);
        }
    }

    // Only safe once no other thread is still calling insert/search/remove.
    ~FineGrainedSkipList() {
        Node* current = head_->next[0].load(std::memory_order_relaxed);
        while (current != tail_) {
            Node* next = current->next[0].load(std::memory_order_relaxed);
            delete current;
            current = next;
        }
        delete head_;
        delete tail_;
    }

    FineGrainedSkipList(const FineGrainedSkipList&) = delete;
    FineGrainedSkipList& operator=(const FineGrainedSkipList&) = delete;

    bool insert(K key, V value) {
        int top_level = level_gen_.generate_level();
        bool is_update = false;

        while (true) {
            std::vector<Node*> preds(kMaxLevel, nullptr);
            std::vector<Node*> succs(kMaxLevel, nullptr);
            find(key, preds, succs);

            Node* existing = succs[0];
            if (!existing->is_tail() && equal(existing->key, key) &&
                !existing->marked.load(std::memory_order_acquire)) {
                if (!existing->fully_linked.load(std::memory_order_acquire)) {
                    continue; // someone else is still linking it in, try again shortly
                }
                is_update = true;
                remove(key); // best effort: fine if someone else already removed it first
                continue;
            }

            std::vector<Node*> to_lock;
            for (int level = 0; level <= top_level; ++level) {
                if (std::find(to_lock.begin(), to_lock.end(), preds[level]) == to_lock.end()) {
                    to_lock.push_back(preds[level]);
                }
            }
            std::sort(to_lock.begin(), to_lock.end());
            std::vector<std::unique_lock<std::mutex>> locks;
            locks.reserve(to_lock.size());
            for (Node* n : to_lock) {
                locks.emplace_back(n->node_lock);
            }

            bool valid = true;
            for (int level = 0; level <= top_level && valid; ++level) {
                valid = !preds[level]->marked.load(std::memory_order_acquire) &&
                        preds[level]->next[static_cast<std::size_t>(level)].load(std::memory_order_relaxed) == succs[level];
            }
            if (!valid) {
                continue;
            }

            Node* new_node = new Node(key, std::move(value), top_level);
            for (int level = 0; level <= top_level; ++level) {
                new_node->next[static_cast<std::size_t>(level)].store(succs[level], std::memory_order_relaxed);
            }
            for (int level = 0; level <= top_level; ++level) {
                preds[level]->next[static_cast<std::size_t>(level)].store(new_node, std::memory_order_relaxed);
            }
            new_node->fully_linked.store(true, std::memory_order_release);
            approx_size_.fetch_add(1, std::memory_order_relaxed);
            return !is_update;
        }
    }

    std::optional<V> search(const K& key) const {
        Node* pred = head_;
        Node* curr = nullptr;
        for (int level = kMaxLevel - 1; level >= 0; --level) {
            curr = pred->next[static_cast<std::size_t>(level)].load(std::memory_order_relaxed);
            while (!curr->is_tail() && less(curr->key, key)) {
                pred = curr;
                curr = pred->next[static_cast<std::size_t>(level)].load(std::memory_order_relaxed);
            }
        }
        if (!curr->is_tail() && equal(curr->key, key) &&
            curr->fully_linked.load(std::memory_order_acquire) &&
            !curr->marked.load(std::memory_order_acquire)) {
            return curr->value;
        }
        return std::nullopt;
    }

    bool remove(const K& key) {
        while (true) {
            std::vector<Node*> preds(kMaxLevel, nullptr);
            std::vector<Node*> succs(kMaxLevel, nullptr);
            find(key, preds, succs);

            Node* victim = succs[0];
            if (victim->is_tail() || !equal(victim->key, key) ||
                victim->marked.load(std::memory_order_acquire)) {
                return false;
            }
            if (!victim->fully_linked.load(std::memory_order_acquire)) {
                continue; // still being linked in by an insert, try again shortly
            }

            int top_level = victim->top_level;
            std::vector<Node*> to_lock;
            to_lock.push_back(victim);
            for (int level = 0; level <= top_level; ++level) {
                if (std::find(to_lock.begin(), to_lock.end(), preds[level]) == to_lock.end()) {
                    to_lock.push_back(preds[level]);
                }
            }
            std::sort(to_lock.begin(), to_lock.end());
            std::vector<std::unique_lock<std::mutex>> locks;
            locks.reserve(to_lock.size());
            for (Node* n : to_lock) {
                locks.emplace_back(n->node_lock);
            }

            if (victim->marked.load(std::memory_order_acquire)) {
                continue; // someone else marked it between our check and locking it
            }
            bool valid = true;
            for (int level = 0; level <= top_level && valid; ++level) {
                valid = !preds[level]->marked.load(std::memory_order_acquire) &&
                        preds[level]->next[static_cast<std::size_t>(level)].load(std::memory_order_relaxed) == victim;
            }
            if (!valid) {
                continue;
            }

            victim->marked.store(true, std::memory_order_release);
            for (int level = top_level; level >= 0; --level) {
                preds[level]->next[static_cast<std::size_t>(level)].store(
                    victim->next[static_cast<std::size_t>(level)].load(std::memory_order_relaxed),
                    std::memory_order_relaxed);
            }
            approx_size_.fetch_sub(1, std::memory_order_relaxed);
            return true;
            // victim leaked on purpose, see the note at the top
        }
    }

    // Not exact while threads are running, same caveat as the lock free one.
    std::size_t approx_size() const { return approx_size_.load(std::memory_order_relaxed); }

private:
    bool less(const K& a, const K& b) const { return comp_(a, b); }
    bool equal(const K& a, const K& b) const { return !comp_(a, b) && !comp_(b, a); }

    // Unlocked traversal. Every next[] write happens under that node's own
    // lock as an atomic store, so an unlocked load here is well defined and
    // at worst slightly stale. The caller re-validates under lock before
    // changing anything.
    void find(const K& key, std::vector<Node*>& preds, std::vector<Node*>& succs) const {
        Node* pred = head_;
        for (int level = kMaxLevel - 1; level >= 0; --level) {
            Node* curr = pred->next[static_cast<std::size_t>(level)].load(std::memory_order_relaxed);
            while (!curr->is_tail() && less(curr->key, key)) {
                pred = curr;
                curr = pred->next[static_cast<std::size_t>(level)].load(std::memory_order_relaxed);
            }
            preds[static_cast<std::size_t>(level)] = pred;
            succs[static_cast<std::size_t>(level)] = curr;
        }
    }

    Node* head_;
    Node* tail_;
    RandomLevelGenerator level_gen_;
    Compare comp_;
    std::atomic<std::size_t> approx_size_;
};

} // namespace skiplist
