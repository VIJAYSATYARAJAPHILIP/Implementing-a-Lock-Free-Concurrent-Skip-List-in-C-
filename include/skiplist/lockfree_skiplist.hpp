#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>

#include "epoch_reclaimer.hpp"
#include "node.hpp"
#include "random_level.hpp"

namespace skiplist {

// Node for the lock free list. Next pointers are atomic and keep the
// delete flag in the pointer's lowest bit, which is always zero on a real
// heap address, so one CAS can change the pointer and the flag together.
//
// key and value are plain fields and never change after the node is
// built. Updating a key removes the old node and links a new one instead
// (see insert), so search can read value with no protection past the
// epoch check in.
//
// pending_unlinks starts at the number of levels this node lives on and
// drops by one each time find() or find_predecessor_at_level() splices it
// out of one level. Different
// threads can unlink different levels, so whoever takes it to zero is the
// one that retires the node. Without the counter the first thread to
// clean up one level would free a node still linked at another.
template <typename K, typename V>
struct LockFreeNode {
    NodeType type;
    K key;
    V value;
    std::atomic<int> pending_unlinks;
    int top_level;
    std::atomic<uintptr_t>* next;
    // Link for the reclaimer's retire stack. Only touched after the node is
    // fully unlinked, so it never overlaps with normal list use.
    LockFreeNode* retire_link;

    LockFreeNode(K k, V v, int level)
        : type(NodeType::NORMAL),
          key(std::move(k)),
          value(std::move(v)),
          pending_unlinks(level + 1),
          top_level(level),
          next(new std::atomic<uintptr_t>[static_cast<std::size_t>(level) + 1]),
          retire_link(nullptr) {
        for (int i = 0; i <= level; ++i) {
            next[i].store(0, std::memory_order_relaxed);
        }
    }

    LockFreeNode(NodeType sentinel_type, int max_level)
        : type(sentinel_type),
          key(K{}),
          value(V{}),
          pending_unlinks(max_level + 1),
          top_level(max_level),
          next(new std::atomic<uintptr_t>[static_cast<std::size_t>(max_level) + 1]),
          retire_link(nullptr) {
        for (int i = 0; i <= max_level; ++i) {
            next[i].store(0, std::memory_order_relaxed);
        }
    }

    ~LockFreeNode() {
        delete[] next;
    }

    bool is_head() const { return type == NodeType::HEAD; }
    bool is_tail() const { return type == NodeType::TAIL; }

    LockFreeNode(const LockFreeNode&) = delete;
    LockFreeNode& operator=(const LockFreeNode&) = delete;
};

// Lock free skip list, one value per key, no duplicates. insert, search
// and remove take no lock, and neither does the reclaimer they call into,
// so a stalled thread cannot block the others. The one thing outside that
// guarantee is new/delete, since the global allocator takes locks of its
// own.
//
// insert, search and remove each check in with the epoch reclaimer for
// their whole duration, which is what makes freeing an unlinked node safe.
// approx_size() does not, it only reads a counter and follows no pointers.
template <typename K, typename V, typename Compare = std::less<K>>
class LockFreeSkipList {
private:
    using Node = LockFreeNode<K, V>;
    using Reclaimer = EpochReclaimer<Node>;

public:
    LockFreeSkipList() : level_gen_(), approx_size_(0) {
        head_ = new Node(NodeType::HEAD, kMaxLevel - 1);
        tail_ = new Node(NodeType::TAIL, kMaxLevel - 1);
        for (int level = 0; level < kMaxLevel; ++level) {
            head_->next[level].store(pack(tail_, false), std::memory_order_relaxed);
        }
    }

    // Only safe once no other thread is calling insert/search/remove. Frees
    // the live list directly, skipping the reclaimer since there is nobody
    // left to race with. Retired nodes still queued are freed by epoch_'s
    // own destructor right after.
    ~LockFreeSkipList() {
        Node* current = unpack_ptr(head_->next[0].load(std::memory_order_relaxed));
        while (current != tail_) {
            Node* next = unpack_ptr(current->next[0].load(std::memory_order_relaxed));
            delete current;
            current = next;
        }
        delete head_;
        delete tail_;
    }

    LockFreeSkipList(const LockFreeSkipList&) = delete;
    LockFreeSkipList& operator=(const LockFreeSkipList&) = delete;

    // true if the key is new, false if it already existed. An update is a
    // remove of the old node plus a fresh insert, not an in place edit.
    bool insert(K key, V value) {
        typename Reclaimer::Guard guard(epoch_);
        int top_level = level_gen_.generate_level();
        std::array<Node*, kMaxLevel> preds{};
        std::array<Node*, kMaxLevel> succs{};
        bool is_update = false;
        Node* new_node = nullptr;

        while (true) {
            bool found = find(key, preds, succs);

            if (found) {
                is_update = true;
                // Fine if another thread already removed it, the next
                // find() just reports found = false and we fall through.
                remove(key);
                continue;
            }

            // Build the node once. value is moved exactly once, so a retry
            // can never construct from a moved-from value. Reusing the node
            // is safe because a failed CAS below never published it.
            if (new_node == nullptr) {
                new_node = new Node(key, std::move(value), top_level);
            }
            for (int level = 0; level <= top_level; ++level) {
                new_node->next[level].store(pack(succs[level], false), std::memory_order_relaxed);
            }

            Node* pred0 = preds[0];
            uintptr_t expected0 = pack(succs[0], false);
            if (!pred0->next[0].compare_exchange_strong(
                    expected0, pack(new_node, false),
                    std::memory_order_acq_rel, std::memory_order_acquire)) {
                continue; // keep new_node, no other thread can see it yet
            }

            for (int level = 1; level <= top_level; ++level) {
                while (true) {
                    Node* pred = preds[level];
                    uintptr_t expected = pack(succs[level], false);
                    if (pred->next[level].compare_exchange_strong(
                            expected, pack(new_node, false),
                            std::memory_order_acq_rel, std::memory_order_acquire)) {
                        break;
                    }
                    // Not the general find(). That one searches by key, and
                    // new_node already carries this key at the lower levels
                    // it has linked, so it can walk into new_node and hand
                    // back a pred/succ pair tangled up with new_node's own
                    // half linked state. This helper does one level and
                    // skips new_node completely.
                    find_predecessor_at_level(key, level, new_node, preds[level], succs[level]);
                    // new_node->next[level] came from a search that is now
                    // stale, so it has to be refreshed to the new
                    // succs[level] or we splice a link to an already
                    // removed node into the live list.
                    //
                    // CAS and not a plain store: another thread can be
                    // removing this key right now and marking new_node's
                    // levels, and a store would wipe that mark and undo the
                    // delete. Keep whatever mark bit is already there.
                    uintptr_t stale = new_node->next[level].load(std::memory_order_relaxed);
                    uintptr_t refreshed;
                    do {
                        refreshed = pack(succs[level], unpack_mark(stale));
                    } while (!new_node->next[level].compare_exchange_weak(
                        stale, refreshed, std::memory_order_relaxed, std::memory_order_relaxed));
                }
            }

            approx_size_.fetch_add(1, std::memory_order_relaxed);
            return !is_update;
        }
    }

    std::optional<V> search(const K& key) const {
        typename Reclaimer::Guard guard(epoch_);
        Node* pred = head_;
        Node* curr = nullptr;

        for (int level = kMaxLevel - 1; level >= 0; --level) {
            curr = unpack_ptr(pred->next[level].load(std::memory_order_acquire));
            while (true) {
                uintptr_t curr_next = curr->next[level].load(std::memory_order_acquire);
                if (unpack_mark(curr_next)) {
                    // Deleted, step over it. search never unlinks, find() does.
                    curr = unpack_ptr(curr_next);
                    continue;
                }
                if (!curr->is_tail() && less(curr->key, key)) {
                    pred = curr;
                    curr = unpack_ptr(curr_next);
                    continue;
                }
                break;
            }
        }

        if (!curr->is_tail() && equal(curr->key, key)) {
            return curr->value;
        }
        return std::nullopt;
    }

    bool remove(const K& key) {
        typename Reclaimer::Guard guard(epoch_);
        std::array<Node*, kMaxLevel> preds{};
        std::array<Node*, kMaxLevel> succs{};

        if (!find(key, preds, succs)) {
            return false;
        }

        Node* node_to_remove = succs[0];

        // Mark top level down to 1 first. Level 0 goes last because that is
        // the one every other thread checks to decide whether the key is
        // really gone.
        for (int level = node_to_remove->top_level; level >= 1; --level) {
            uintptr_t current = node_to_remove->next[level].load(std::memory_order_acquire);
            while (!unpack_mark(current)) {
                node_to_remove->next[level].compare_exchange_weak(
                    current, pack(unpack_ptr(current), true),
                    std::memory_order_acq_rel, std::memory_order_acquire);
                // CAS refreshes current on failure, loop re-checks it
            }
        }

        uintptr_t current0 = node_to_remove->next[0].load(std::memory_order_acquire);
        while (true) {
            if (unpack_mark(current0)) {
                return false; // someone else deleted this key first
            }
            if (node_to_remove->next[0].compare_exchange_weak(
                    current0, pack(unpack_ptr(current0), true),
                    std::memory_order_acq_rel, std::memory_order_acquire)) {
                find(key, preds, succs); // unlinks node_to_remove now instead of later
                approx_size_.fetch_sub(1, std::memory_order_relaxed);
                return true;
            }
        }
    }

    // Not linearizable, just a counter bumped after insert/remove succeed.
    // Fine for tests and benchmarks, not exact while threads are running.
    std::size_t approx_size() const { return approx_size_.load(std::memory_order_relaxed); }

private:
    static uintptr_t pack(Node* ptr, bool marked) {
        return reinterpret_cast<uintptr_t>(ptr) | (marked ? 1u : 0u);
    }
    static Node* unpack_ptr(uintptr_t value) {
        return reinterpret_cast<Node*>(value & ~static_cast<uintptr_t>(1));
    }
    static bool unpack_mark(uintptr_t value) {
        return (value & 1u) != 0;
    }

    bool less(const K& a, const K& b) const { return comp_(a, b); }
    bool equal(const K& a, const K& b) const { return !comp_(a, b) && !comp_(b, a); }

    // Pred and succ for key at one level only, used by insert()'s retry.
    // linking_node is the node being linked in, which is half built right
    // now, so this walk skips over it wherever it appears. That keeps
    // linking at one level independent of the node's state at other
    // levels. Cleans up marked nodes it passes, same as find().
    void find_predecessor_at_level(const K& key, int level, Node* linking_node,
                                    Node*& out_pred, Node*& out_succ) const {
        while (true) {
            Node* pred = head_;
            Node* curr = unpack_ptr(pred->next[level].load(std::memory_order_acquire));
            while (curr == linking_node) {
                curr = unpack_ptr(curr->next[level].load(std::memory_order_acquire));
            }
            bool retry = false;

            while (true) {
                uintptr_t curr_next = curr->next[level].load(std::memory_order_acquire);
                Node* succ = unpack_ptr(curr_next);
                bool marked = unpack_mark(curr_next);

                while (marked) {
                    uintptr_t expected = pack(curr, false);
                    if (!pred->next[level].compare_exchange_weak(
                            expected, pack(succ, false),
                            std::memory_order_acq_rel, std::memory_order_acquire)) {
                        retry = true;
                        break;
                    }
                    if (curr->pending_unlinks.fetch_sub(1, std::memory_order_acq_rel) == 1) {
                        epoch_.retire(curr);
                    }
                    curr = unpack_ptr(pred->next[level].load(std::memory_order_acquire));
                    while (curr == linking_node) {
                        curr = unpack_ptr(curr->next[level].load(std::memory_order_acquire));
                    }
                    curr_next = curr->next[level].load(std::memory_order_acquire);
                    succ = unpack_ptr(curr_next);
                    marked = unpack_mark(curr_next);
                }
                if (retry) break;

                if (!curr->is_tail() && less(curr->key, key)) {
                    pred = curr;
                    curr = succ;
                    while (curr == linking_node) {
                        curr = unpack_ptr(curr->next[level].load(std::memory_order_acquire));
                    }
                } else {
                    break;
                }
            }
            if (retry) continue;

            out_pred = pred;
            out_succ = curr;
            return;
        }
    }

    // Walks top level down to 0, fills preds and succs, and unlinks any
    // marked node it passes. Returns true if the key is reachable and not
    // marked. No extra protection needed on these reads, the caller is
    // already checked in with the reclaimer.
    bool find(const K& key, std::array<Node*, kMaxLevel>& preds, std::array<Node*, kMaxLevel>& succs) const {
        while (true) {
            Node* pred = head_;
            Node* curr = nullptr;
            bool retry = false;

            for (int level = kMaxLevel - 1; level >= 0 && !retry; --level) {
                curr = unpack_ptr(pred->next[level].load(std::memory_order_acquire));

                while (true) {
                    uintptr_t curr_next = curr->next[level].load(std::memory_order_acquire);
                    Node* succ = unpack_ptr(curr_next);
                    bool marked = unpack_mark(curr_next);

                    while (marked) {
                        uintptr_t expected = pack(curr, false);
                        if (!pred->next[level].compare_exchange_weak(
                                expected, pack(succ, false),
                                std::memory_order_acq_rel, std::memory_order_acquire)) {
                            retry = true;
                            break;
                        }
                        // Unlinked from this level. Whoever takes the
                        // counter to zero retires the node.
                        if (curr->pending_unlinks.fetch_sub(1, std::memory_order_acq_rel) == 1) {
                            epoch_.retire(curr);
                        }
                        curr = unpack_ptr(pred->next[level].load(std::memory_order_acquire));
                        curr_next = curr->next[level].load(std::memory_order_acquire);
                        succ = unpack_ptr(curr_next);
                        marked = unpack_mark(curr_next);
                    }
                    if (retry) break;

                    if (!curr->is_tail() && less(curr->key, key)) {
                        pred = curr;
                        curr = succ;
                    } else {
                        break;
                    }
                }
                if (retry) break;

                preds[level] = pred;
                succs[level] = curr;
            }

            if (retry) continue;
            return !curr->is_tail() && equal(curr->key, key);
        }
    }

    Node* head_;
    Node* tail_;
    RandomLevelGenerator level_gen_;
    Compare comp_;
    std::atomic<std::size_t> approx_size_;
    mutable Reclaimer epoch_;
};

} // namespace skiplist
