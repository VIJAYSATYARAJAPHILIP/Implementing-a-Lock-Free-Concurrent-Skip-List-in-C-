#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace skiplist {

// Epoch based reclamation. T is the node type being freed.
//
// One shared epoch counter. A thread records the current epoch when it
// starts an operation and clears it when done. A retired node goes on the
// waiting list for the current epoch instead of being freed. The epoch
// only moves forward when no checked in thread is still on an older one,
// so after two advances nothing can still hold a pointer to what was
// retired back then, and it is safe to free.
//
// The trade off against hazard pointers: this holds back every node
// retired since a slow thread checked in, not just the ones that thread
// touches. Fine here because every operation is short.
//
// T must have a public "T* retire_link" member. The waiting lists are
// intrusive lock free stacks that link through it, so retiring a node
// needs no allocation and no lock. The field is only used once the node
// is fully unlinked, so it never clashes with normal use.
template <typename T>
class EpochReclaimer {
public:
    // Four buckets, not three. A retired node needs 2 epochs to pass before
    // it is safe to free, but with only 3 buckets the slot being freed for
    // an old epoch is the exact same slot a brand new retire() call would
    // land in right after the epoch just advanced, since 3 buckets means
    // every epoch 3 apart shares a slot. That let a freshly retired node
    // get swept up and freed by the same exchange that was only meant to
    // clear out 2-epoch-old garbage, a real use after free I found by
    // working through the bucket arithmetic, not from a test failing. Four
    // buckets with the same 2 epoch lag keeps the slot being freed at least
    // one apart from anything currently in use.
    static constexpr std::size_t kNumEpochs = 4;
    static constexpr std::uint64_t kFreeLag = 2;

    EpochReclaimer() : id_(next_id().fetch_add(1, std::memory_order_relaxed)) {
        for (auto& bucket : buckets_) {
            bucket.store(nullptr, std::memory_order_relaxed);
        }
    }

    // Only safe once no other thread is using this reclaimer. Frees every
    // bucket regardless of epoch, since nobody is left to read them.
    ~EpochReclaimer() {
        for (auto& bucket : buckets_) {
            free_list(bucket.exchange(nullptr, std::memory_order_relaxed));
        }
        ThreadState* st = head_.load(std::memory_order_relaxed);
        while (st != nullptr) {
            ThreadState* next = st->next;
            delete st;
            st = next;
        }
    }

    EpochReclaimer(const EpochReclaimer&) = delete;
    EpochReclaimer& operator=(const EpochReclaimer&) = delete;

    // RAII check in. Declare one at the top of insert/search/remove so the
    // check out still happens on an early return.
    class Guard {
    public:
        explicit Guard(EpochReclaimer& owner) : owner_(owner) { owner_.enter(); }
        ~Guard() { owner_.exit(); }
        Guard(const Guard&) = delete;
        Guard& operator=(const Guard&) = delete;

    private:
        EpochReclaimer& owner_;
    };

    // Queues a node on this epoch's waiting list, then tries to advance.
    // The push is a plain CAS loop, so no lock is taken. ptr itself is not
    // freed here, but try_advance() may free an older bucket.
    void retire(T* ptr) {
        std::size_t bucket = static_cast<std::size_t>(
            global_epoch_.load(std::memory_order_acquire) % kNumEpochs);
        T* head = buckets_[bucket].load(std::memory_order_relaxed);
        do {
            ptr->retire_link = head;
        } while (!buckets_[bucket].compare_exchange_weak(
            head, ptr, std::memory_order_release, std::memory_order_relaxed));
        try_advance();
    }

private:
    static constexpr std::uint64_t kInactive = ~static_cast<std::uint64_t>(0);

    struct ThreadState {
        std::atomic<std::uint64_t> local_epoch{kInactive};
        int depth = 0; // owned by one thread, no atomic needed
        ThreadState* next = nullptr;
    };

    // Guards nest because insert() calls remove() for its update path, so
    // the inner guard must not check the thread out early. Only the
    // outermost enter stamps the epoch and only the outermost exit clears it.
    void enter() {
        ThreadState* st = my_state();
        if (st->depth == 0) {
            // seq_cst, paired with the seq_cst load in try_advance(). With
            // only acquire/release this store and the "is everyone caught
            // up" check can each see a stale view of the other, and
            // reclamation advances past a thread still using the old epoch.
            st->local_epoch.store(
                global_epoch_.load(std::memory_order_seq_cst), std::memory_order_seq_cst);
        }
        ++st->depth;
    }

    void exit() {
        ThreadState* st = my_state();
        --st->depth;
        if (st->depth == 0) {
            st->local_epoch.store(kInactive, std::memory_order_release);
        }
    }

    // One ThreadState per (thread, reclaimer) pair. Keyed by id_ and not by
    // the "this" address, because a destroyed reclaimer's address can be
    // reused by a later unrelated one and the cache would hand back its
    // stale record. I hit exactly that bug, hence the id.
    ThreadState* my_state() {
        thread_local std::vector<std::pair<std::uint64_t, ThreadState*>> owned;
        for (auto& entry : owned) {
            if (entry.first == id_) {
                return entry.second;
            }
        }
        ThreadState* st = new ThreadState();
        ThreadState* old_head = head_.load(std::memory_order_relaxed);
        do {
            st->next = old_head;
        } while (!head_.compare_exchange_weak(
            old_head, st, std::memory_order_release, std::memory_order_relaxed));
        owned.emplace_back(id_, st);
        return st;
    }

    // Moves the epoch forward one step, but only if no checked in thread is
    // still on an older epoch. On success whatever was retired two epochs
    // back can be freed.
    void try_advance() {
        std::uint64_t g = global_epoch_.load(std::memory_order_relaxed);
        for (ThreadState* st = head_.load(std::memory_order_acquire); st != nullptr; st = st->next) {
            std::uint64_t le = st->local_epoch.load(std::memory_order_seq_cst);
            if (le != kInactive && le != g) {
                return; // somebody is still checked in at an older epoch
            }
        }
        if (!global_epoch_.compare_exchange_strong(g, g + 1, std::memory_order_acq_rel)) {
            return; // another thread already advanced it, nothing more to do
        }
        if (g < kFreeLag) {
            return; // not enough epochs have passed yet for anything to be safe
        }
        std::size_t safe_bucket = static_cast<std::size_t>((g - kFreeLag) % kNumEpochs);
        // Taking the whole list in one exchange means two threads can never
        // both get the same node to free.
        free_list(buckets_[safe_bucket].exchange(nullptr, std::memory_order_acq_rel));
    }

    static void free_list(T* head) {
        while (head != nullptr) {
            T* next = head->retire_link;
            delete head;
            head = next;
        }
    }

    static std::atomic<std::uint64_t>& next_id() {
        static std::atomic<std::uint64_t> counter{0};
        return counter;
    }

    std::atomic<std::uint64_t> global_epoch_{0};
    std::atomic<ThreadState*> head_{nullptr};
    std::atomic<T*> buckets_[kNumEpochs];
    const std::uint64_t id_;
};

} // namespace skiplist
